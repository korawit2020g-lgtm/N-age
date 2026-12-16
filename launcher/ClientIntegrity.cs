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
    public long Bytes { get; set; }
}

internal sealed record PatchRunResult(bool Succeeded, int UpdatedFiles, string Summary);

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

    public static async Task<PatchRunResult> ApplyPatchFromManifestAsync(
        string baseDir,
        LauncherConfig config,
        IProgress<string>? progress = null,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(config.PatchManifestUrl))
        {
            return new PatchRunResult(true, 0, "โหมดโลคอล: ไม่ได้กำหนด PatchManifestUrl (ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว)");
        }

        using var http = ServerProbe.CreatePinnedHttpClient(config.CertificateSha256, TimeSpan.FromSeconds(60));
        progress?.Report("กำลังตรวจสอบรายการแพตช์จากเซิร์ฟเวอร์...");
        var manifestJson = await http.GetStringAsync(config.PatchManifestUrl, ct).ConfigureAwait(false);
        var manifest = JsonSerializer.Deserialize<PatchManifest>(manifestJson, new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true
        }) ?? throw new InvalidOperationException("ไฟล์ Patch Manifest ว่างหรือไม่ถูกต้อง");

        var updated = 0;
        foreach (var entry in manifest.Files)
        {
            var expectedSha = LauncherConfig.NormalizeHex(entry.Sha256);
            if (!Hex64.IsMatch(expectedSha))
            {
                throw new InvalidOperationException($"SHA-256 ในแพตช์ไม่ถูกต้อง: {entry.Path}");
            }
            if (!Uri.TryCreate(entry.Url, UriKind.Absolute, out var fileUri) ||
                !string.Equals(fileUri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException($"ลิงก์ดาวน์โหลดต้องเป็น HTTPS เท่านั้น: {entry.Path}");
            }

            var targetPath = SafeResolveRelativePath(baseDir, entry.Path);
            if (File.Exists(targetPath) && string.Equals(ComputeFileSha256(targetPath), expectedSha, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }

            progress?.Report($"กำลังดาวน์โหลด {entry.Path}...");
            var parent = Path.GetDirectoryName(targetPath);
            if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);

            var tempPath = targetPath + ".patch.tmp";
            try
            {
                using (var resp = await http.GetAsync(fileUri, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false))
                {
                    resp.EnsureSuccessStatusCode();
                    await using var src = await resp.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
                    await using var dst = File.Create(tempPath);
                    await src.CopyToAsync(dst, ct).ConfigureAwait(false);
                }

                var actualSha = ComputeFileSha256(tempPath);
                if (!string.Equals(actualSha, expectedSha, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException($"ไฟล์ที่ดาวน์โหลดแฮชไม่ตรง ({entry.Path}) ยกเลิกการทับไฟล์");
                }

                File.Move(tempPath, targetPath, overwrite: true);
                updated++;
            }
            finally
            {
                if (File.Exists(tempPath)) File.Delete(tempPath);
            }
        }

        var summary = updated == 0
            ? $"ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว ({manifest.Version})"
            : $"อัปเดตแพตช์ {manifest.Version} สำเร็จ ({updated} ไฟล์)";
        return new PatchRunResult(true, updated, summary);
    }
}
