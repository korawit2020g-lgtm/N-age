using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Nage9Launcher;

internal sealed record IntegrityCheckResult(bool Passed, IReadOnlyList<string> Messages);

internal sealed class PatchManifest
{
    public string Version { get; set; } = "";
    public List<PatchFileEntry> Files { get; set; } = new();
}

internal sealed class PatchFileEntry
{
    public string Path { get; set; } = "";
    public string Url { get; set; } = "";
    public string Sha256 { get; set; } = "";
    public long Size { get; set; }
    public long Bytes { get; set; }
}

internal sealed record PatchProgress(string Message, int Percent);

internal sealed record PatchRunResult(bool Succeeded, int UpdatedFiles, string Summary, bool LauncherRestartRequired = false);

internal static class ClientIntegrity
{
    private static readonly Regex Hex64 = new("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);

    public static string ComputeFileSha256(string filePath)
    {
        using var stream = File.OpenRead(filePath);
        return Convert.ToHexString(SHA256.HashData(stream)).ToLowerInvariant();
    }

    public static string SafeResolveRelativePath(string baseDir, string relativePath)
    {
        if (string.IsNullOrWhiteSpace(relativePath))
        {
            throw new InvalidOperationException("เส้นทางไฟล์แพตช์ห้ามว่าง");
        }
        var cleaned = relativePath.Trim().Replace('/', Path.DirectorySeparatorChar);
        if (Path.IsPathRooted(cleaned) || cleaned.StartsWith(Path.DirectorySeparatorChar))
        {
            throw new InvalidOperationException($"ไม่อนุญาตให้ใช้เส้นทางแบบ absolute: {relativePath}");
        }
        var fullBase = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        var fullTarget = Path.GetFullPath(Path.Combine(fullBase, cleaned));
        if (!fullTarget.StartsWith(fullBase, StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"ตรวจพบ path traversal ที่ไม่อนุญาต: {relativePath}");
        }
        return fullTarget;
    }

    public static IntegrityCheckResult VerifyLocalClient(string baseDir, LauncherConfig config)
    {
        var messages = new List<string>();
        var ok = true;

        void CheckExists(string fileName, string label)
        {
            var full = Path.Combine(baseDir, fileName);
            if (!File.Exists(full))
            {
                ok = false;
                messages.Add($"[ขาดไฟล์] {label}: {fileName}");
            }
            else
            {
                messages.Add($"[พร้อม] {label}: {fileName}");
            }
        }

        CheckExists(config.NormalGameExe, "ตัวเกมโหมดปกติ");
        CheckExists(config.OfflineGameExe, "ตัวเกมโหมดร้านออฟไลน์");
        CheckExists(config.OfflineShopExe, "ตัวช่วยร้านออฟไลน์");
        CheckExists(config.RegisterExe, "โปรแกรมสมัครสมาชิก");
        CheckExists("Nage9-Register.json", "ตั้งค่าสมัครสมาชิก");
        CheckExists("Nage9-Offline-Shop.json", "ตั้งค่าร้านออฟไลน์");

        var shopCfgPath = Path.Combine(baseDir, "Nage9-Offline-Shop.json");
        var offlineExePath = Path.Combine(baseDir, config.OfflineGameExe);
        if (File.Exists(shopCfgPath) && File.Exists(offlineExePath))
        {
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(shopCfgPath));
                if (doc.RootElement.TryGetProperty("GameSha256", out var expectedEl) &&
                    expectedEl.ValueKind == JsonValueKind.String &&
                    !string.IsNullOrWhiteSpace(expectedEl.GetString()))
                {
                    var expected = LauncherConfig.NormalizeHex(expectedEl.GetString());
                    var actual = ComputeFileSha256(offlineExePath);
                    if (!string.Equals(expected, actual, StringComparison.OrdinalIgnoreCase))
                    {
                        ok = false;
                        messages.Add($"[SHA-256 ไม่ตรง] {config.OfflineGameExe} ไม่ตรงกับค่าใน Nage9-Offline-Shop.json");
                    }
                    else
                    {
                        messages.Add($"[SHA-256 ตรงกัน] {config.OfflineGameExe} พร้อมใช้งานร้านออฟไลน์");
                    }
                }
            }
            catch (Exception ex)
            {
                ok = false;
                messages.Add($"[ตั้งค่าผิดพลาด] อ่าน Nage9-Offline-Shop.json ไม่ได้: {ex.Message}");
            }
        }

        return new IntegrityCheckResult(ok, messages);
    }

    public static void CleanupOldLauncherBackup(string baseDir)
    {
        try
        {
            var oldExe = Path.Combine(baseDir, "Nage9-Launcher.exe.old");
            if (File.Exists(oldExe)) File.Delete(oldExe);
        }
        catch
        {
            // Best-effort cleanup; ignore if still releasing handle.
        }
    }

    public static Task<PatchRunResult> ApplyPatchFromManifestAsync(
        string baseDir,
        LauncherConfig config,
        IProgress<string>? progress = null,
        CancellationToken ct = default)
    {
        var adapter = progress is null ? null : new Progress<PatchProgress>(p => progress.Report(p.Message));
        return ApplyPatchWithProgressAsync(baseDir, config, adapter, ct);
    }

    public static async Task<PatchRunResult> ApplyPatchWithProgressAsync(
        string baseDir,
        LauncherConfig config,
        IProgress<PatchProgress>? progress = null,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(config.PatchManifestUrl))
        {
            return new PatchRunResult(true, 0, "ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น");
        }

        using var http = ServerProbe.CreatePinnedHttpClient(config.CertificateSha256, TimeSpan.FromMinutes(5));
        progress?.Report(new PatchProgress("กำลังตรวจสอบอัปเดตแพตช์...", 15));
        var manifestUri = new Uri(config.PatchManifestUrl);
        var manifestJson = await http.GetStringAsync(manifestUri, ct).ConfigureAwait(false);
        var manifest = JsonSerializer.Deserialize<PatchManifest>(manifestJson, new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true
        }) ?? throw new InvalidOperationException("ไม่สามารถอ่านรายการแพตช์จากเซิร์ฟเวอร์ได้");

        var files = manifest.Files ?? new List<PatchFileEntry>();
        if (files.Count == 0)
        {
            progress?.Report(new PatchProgress("ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น", 100));
            return new PatchRunResult(true, 0, "ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น");
        }

        var currentExeFull = string.IsNullOrWhiteSpace(Environment.ProcessPath)
            ? ""
            : Path.GetFullPath(Environment.ProcessPath);
        var updated = 0;
        var restartNeeded = false;

        for (int idx = 0; idx < files.Count; idx++)
        {
            var entry = files[idx];
            var expectedSha = LauncherConfig.NormalizeHex(entry.Sha256);
            if (!Hex64.IsMatch(expectedSha))
            {
                throw new InvalidOperationException($"ข้อมูลตรวจสอบไฟล์ไม่ถูกต้อง ({entry.Path})");
            }

            Uri fileUri;
            if (Uri.TryCreate(entry.Url, UriKind.Absolute, out var absUri))
            {
                fileUri = absUri;
            }
            else if (Uri.TryCreate(manifestUri, entry.Url, out var relUri))
            {
                fileUri = relUri;
            }
            else
            {
                throw new InvalidOperationException($"ลิงก์ไฟล์แพตช์ไม่ถูกต้อง ({entry.Path})");
            }

            if (!string.Equals(fileUri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException($"ลิงก์ดาวน์โหลดไม่ปลอดภัย ({entry.Path})");
            }

            var targetPath = SafeResolveRelativePath(baseDir, entry.Path);
            var basePct = 20 + (int)((idx / (double)files.Count) * 75.0);
            if (File.Exists(targetPath) && string.Equals(ComputeFileSha256(targetPath), expectedSha, StringComparison.OrdinalIgnoreCase))
            {
                progress?.Report(new PatchProgress($"กำลังตรวจไฟล์เกม ({idx + 1}/{files.Count})...", basePct));
                continue;
            }

            var fileNameOnly = Path.GetFileName(entry.Path);
            progress?.Report(new PatchProgress($"กำลังอัปเดตไฟล์ ({idx + 1}/{files.Count}): {fileNameOnly}...", basePct));
            var parent = Path.GetDirectoryName(targetPath);
            if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);

            var tempPath = targetPath + ".patch.tmp";
            try
            {
                using (var resp = await http.GetAsync(fileUri, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false))
                {
                    resp.EnsureSuccessStatusCode();
                    var totalLen = resp.Content.Headers.ContentLength ?? (entry.Size > 0 ? entry.Size : entry.Bytes);
                    await using var src = await resp.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
                    await using var dst = File.Create(tempPath);
                    var buffer = new byte[65536];
                    long copied = 0;
                    int read;
                    while ((read = await src.ReadAsync(buffer, ct).ConfigureAwait(false)) > 0)
                    {
                        await dst.WriteAsync(buffer.AsMemory(0, read), ct).ConfigureAwait(false);
                        copied += read;
                        if (totalLen > 0)
                        {
                            var fileFrac = Math.Min(1.0, copied / (double)totalLen);
                            var curPct = 20 + (int)(((idx + fileFrac) / files.Count) * 75.0);
                            progress?.Report(new PatchProgress($"กำลังอัปเดต {fileNameOnly} ({(int)(fileFrac * 100)}%)...", curPct));
                        }
                    }
                }

                var actualSha = ComputeFileSha256(tempPath);
                if (!string.Equals(actualSha, expectedSha, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException($"ไฟล์ที่ดาวน์โหลดไม่สมบูรณ์ ({fileNameOnly}) ยกเลิกการอัปเดต");
                }

                if (!string.IsNullOrEmpty(currentExeFull) &&
                    string.Equals(Path.GetFullPath(targetPath), currentExeFull, StringComparison.OrdinalIgnoreCase))
                {
                    var oldPath = targetPath + ".old";
                    if (File.Exists(oldPath)) File.Delete(oldPath);
                    File.Move(targetPath, oldPath, overwrite: true);
                    File.Move(tempPath, targetPath, overwrite: true);
                    restartNeeded = true;
                }
                else
                {
                    File.Move(tempPath, targetPath, overwrite: true);
                }

                updated++;
            }
            finally
            {
                if (File.Exists(tempPath)) File.Delete(tempPath);
            }
        }

        progress?.Report(new PatchProgress("อัปเดตแพตช์เสร็จสมบูรณ์ พร้อมเข้าเล่น", 100));
        var summary = updated == 0
            ? "ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น"
            : $"อัปเดตแพตช์เรียบร้อยแล้ว ({updated} ไฟล์) พร้อมเข้าเล่น";
        return new PatchRunResult(true, updated, summary, restartNeeded);
    }
}
