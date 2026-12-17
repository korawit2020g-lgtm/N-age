using System.Security.Cryptography;
using System.Text;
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
    internal const long MaxManifestBytes = 2 * 1024 * 1024;          // 2 MB
    internal const long MaxPatchFileBytes = 256L * 1024 * 1024;      // 256 MB

    private static readonly Regex Hex64 = new("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);

    private static readonly HashSet<string> ReservedDeviceNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
    };

    public static string ComputeFileSha256(string filePath)
    {
        using var stream = File.OpenRead(filePath);
        return Convert.ToHexString(SHA256.HashData(stream)).ToLowerInvariant();
    }

    internal static bool IsReservedWindowsDeviceName(string segment)
    {
        var dotIdx = segment.IndexOf('.');
        var stem = dotIdx >= 0 ? segment[..dotIdx] : segment;
        return ReservedDeviceNames.Contains(stem);
    }

    internal static bool IsSameOrigin(Uri a, Uri b) =>
        string.Equals(a.Scheme, b.Scheme, StringComparison.OrdinalIgnoreCase) &&
        string.Equals(a.IdnHost, b.IdnHost, StringComparison.OrdinalIgnoreCase) &&
        a.Port == b.Port;

    internal static Uri ResolveAndValidatePatchFileUri(Uri manifestUri, string rawEntryUrl, string entryPath)
    {
        if (string.IsNullOrWhiteSpace(rawEntryUrl))
        {
            throw new InvalidOperationException($"ลิงก์ไฟล์แพตช์ว่างเปล่า ({entryPath})");
        }

        Uri fileUri;
        if (Uri.TryCreate(rawEntryUrl, UriKind.Absolute, out var absUri))
        {
            fileUri = absUri;
        }
        else if (Uri.TryCreate(manifestUri, rawEntryUrl, out var relUri))
        {
            fileUri = relUri;
        }
        else
        {
            throw new InvalidOperationException($"ลิงก์ไฟล์แพตช์ไม่ถูกต้อง ({entryPath})");
        }

        if (!string.Equals(fileUri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"ลิงก์ดาวน์โหลดไม่ปลอดภัย ({entryPath})");
        }

        if (!IsSameOrigin(manifestUri, fileUri))
        {
            throw new InvalidOperationException($"ไม่อนุญาตให้ดาวน์โหลดแพตช์จากโดเมนอื่น ({entryPath})");
        }

        return fileUri;
    }

    private static void EnsureNotReparsePoint(string path, string originalLabel)
    {
        if (File.Exists(path) || Directory.Exists(path))
        {
            var attrs = File.GetAttributes(path);
            if ((attrs & FileAttributes.ReparsePoint) != 0)
            {
                throw new InvalidOperationException($"ไม่อนุญาตให้เขียนทับ symlink หรือ junction: {originalLabel}");
            }
        }
    }

    public static string SafeResolveRelativePath(string baseDir, string relativePath)
    {
        if (string.IsNullOrWhiteSpace(relativePath))
        {
            throw new InvalidOperationException("เส้นทางไฟล์แพตช์ห้ามว่าง");
        }

        if (relativePath.Contains(':') || relativePath.Any(c => char.IsControl(c)))
        {
            throw new InvalidOperationException($"พบอักขระต้องห้ามในเส้นทางไฟล์: {relativePath}");
        }

        var cleaned = relativePath.Trim().Replace('/', Path.DirectorySeparatorChar);
        if (Path.IsPathRooted(cleaned) ||
            cleaned.StartsWith(Path.DirectorySeparatorChar) ||
            cleaned.EndsWith(Path.DirectorySeparatorChar))
        {
            throw new InvalidOperationException($"ไม่อนุญาตให้ใช้เส้นทางแบบ absolute หรือปลายทางว่าง: {relativePath}");
        }

        var segments = cleaned.Split(Path.DirectorySeparatorChar);
        if (segments.Length == 0)
        {
            throw new InvalidOperationException($"เส้นทางไฟล์ไม่ถูกต้อง: {relativePath}");
        }

        foreach (var seg in segments)
        {
            if (string.IsNullOrEmpty(seg) || seg == "." || seg == "..")
            {
                throw new InvalidOperationException($"ตรวจพบ path traversal ที่ไม่อนุญาต: {relativePath}");
            }
            if (seg.EndsWith('.') || seg.EndsWith(' '))
            {
                throw new InvalidOperationException($"ชื่อไฟล์ลงท้ายด้วยจุดหรือช่องว่างไม่ได้: {relativePath}");
            }
            if (IsReservedWindowsDeviceName(seg))
            {
                throw new InvalidOperationException($"ชื่อไฟล์ตรงกับอุปกรณ์สงวนของ Windows: {relativePath}");
            }
        }

        var fullBaseNoSep = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar);
        var fullBase = fullBaseNoSep + Path.DirectorySeparatorChar;
        var fullTarget = Path.GetFullPath(Path.Combine(fullBase, cleaned));
        if (string.Equals(fullTarget.TrimEnd(Path.DirectorySeparatorChar), fullBaseNoSep, StringComparison.OrdinalIgnoreCase) ||
            !fullTarget.StartsWith(fullBase, StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"ตรวจพบ path traversal ที่ไม่อนุญาต: {relativePath}");
        }

        // Reject symlink / junction on baseDir, any existing intermediate directory, or the target itself
        EnsureNotReparsePoint(fullBaseNoSep, relativePath);
        var walk = fullBaseNoSep;
        foreach (var seg in segments)
        {
            walk = Path.Combine(walk, seg);
            EnsureNotReparsePoint(walk, relativePath);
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

    internal static async Task<string> ReadManifestBoundedAsync(HttpClient http, Uri manifestUri, CancellationToken ct)
    {
        using var resp = await http.GetAsync(manifestUri, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false);
        resp.EnsureSuccessStatusCode();

        if (resp.Content.Headers.ContentLength is long contentLen && contentLen > MaxManifestBytes)
        {
            throw new InvalidOperationException("ขนาดไฟล์รายการแพตช์เกินขีดจำกัดที่กำหนด (2 MB)");
        }

        await using var src = await resp.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
        using var ms = new MemoryStream();
        var buffer = new byte[8192];
        int read;
        while ((read = await src.ReadAsync(buffer, ct).ConfigureAwait(false)) > 0)
        {
            if (ms.Length + read > MaxManifestBytes)
            {
                throw new InvalidOperationException("ขนาดไฟล์รายการแพตช์เกินขีดจำกัดที่กำหนด (2 MB)");
            }
            ms.Write(buffer, 0, read);
        }

        return Encoding.UTF8.GetString(ms.ToArray());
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

        var manifestUri = new Uri(config.PatchManifestUrl);
        using var http = ServerProbe.CreatePinnedHttpClient(
            config.CertificateSha256,
            TimeSpan.FromMinutes(5),
            checkRevocation: !manifestUri.IsLoopback);

        progress?.Report(new PatchProgress("กำลังตรวจสอบอัปเดตแพตช์...", 15));
        var manifestJson = await ReadManifestBoundedAsync(http, manifestUri, ct).ConfigureAwait(false);
        var manifest = JsonSerializer.Deserialize<PatchManifest>(manifestJson, new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true,
            MaxDepth = 16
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

            var fileUri = ResolveAndValidatePatchFileUri(manifestUri, entry.Url, entry.Path);
            var targetPath = SafeResolveRelativePath(baseDir, entry.Path);
            var basePct = 20 + (int)((idx / (double)files.Count) * 75.0);
            if (File.Exists(targetPath) && string.Equals(ComputeFileSha256(targetPath), expectedSha, StringComparison.OrdinalIgnoreCase))
            {
                progress?.Report(new PatchProgress($"กำลังตรวจไฟล์เกม ({idx + 1}/{files.Count})...", basePct));
                continue;
            }

            var expectedSize = entry.Size > 0 ? entry.Size : (entry.Bytes > 0 ? entry.Bytes : 0);
            if (expectedSize > MaxPatchFileBytes)
            {
                throw new InvalidOperationException($"ขนาดไฟล์แพตช์เกินขีดจำกัด 256 MB ({entry.Path})");
            }
            var maxAllowedBytes = expectedSize > 0 ? Math.Min(expectedSize, MaxPatchFileBytes) : MaxPatchFileBytes;

            var fileNameOnly = Path.GetFileName(entry.Path);
            progress?.Report(new PatchProgress($"กำลังอัปเดตไฟล์ ({idx + 1}/{files.Count}): {fileNameOnly}...", basePct));
            var parent = Path.GetDirectoryName(targetPath);
            if (!string.IsNullOrEmpty(parent))
            {
                Directory.CreateDirectory(parent);
                EnsureNotReparsePoint(parent, entry.Path);
            }

            var tempPath = targetPath + ".patch.tmp";
            EnsureNotReparsePoint(tempPath, entry.Path);
            try
            {
                string actualSha;
                long copied = 0;

                using (var resp = await http.GetAsync(fileUri, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false))
                {
                    resp.EnsureSuccessStatusCode();
                    if (resp.Content.Headers.ContentLength is long contentLen && contentLen > maxAllowedBytes)
                    {
                        throw new InvalidOperationException($"ขนาดไฟล์ดาวน์โหลดเกินกำหนด ({fileNameOnly})");
                    }

                    var totalLen = resp.Content.Headers.ContentLength ?? expectedSize;
                    await using var src = await resp.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
                    using var hasher = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);

                    await using (var dst = new FileStream(
                        tempPath,
                        FileMode.Create,
                        FileAccess.Write,
                        FileShare.None,
                        bufferSize: 65536,
                        useAsync: true))
                    {
                        var buffer = new byte[65536];
                        int read;
                        while ((read = await src.ReadAsync(buffer, ct).ConfigureAwait(false)) > 0)
                        {
                            copied += read;
                            if (copied > maxAllowedBytes)
                            {
                                throw new InvalidOperationException($"ขนาดไฟล์ที่ดาวน์โหลดเกินกำหนด ({fileNameOnly})");
                            }
                            hasher.AppendData(buffer, 0, read);
                            await dst.WriteAsync(buffer.AsMemory(0, read), ct).ConfigureAwait(false);
                            if (totalLen > 0)
                            {
                                var fileFrac = Math.Min(1.0, copied / (double)totalLen);
                                var curPct = 20 + (int)(((idx + fileFrac) / files.Count) * 75.0);
                                progress?.Report(new PatchProgress($"กำลังอัปเดต {fileNameOnly} ({(int)(fileFrac * 100)}%)...", curPct));
                            }
                        }
                        await dst.FlushAsync(ct).ConfigureAwait(false);
                    }

                    actualSha = Convert.ToHexString(hasher.GetHashAndReset()).ToLowerInvariant();
                }

                if (expectedSize > 0 && copied != expectedSize)
                {
                    throw new InvalidOperationException($"ขนาดไฟล์ที่ดาวน์โหลดไม่ตรงตามรายการ ({fileNameOnly})");
                }

                if (!string.Equals(actualSha, expectedSha, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException($"ไฟล์ที่ดาวน์โหลดไม่สมบูรณ์ ({fileNameOnly}) ยกเลิกการอัปเดต");
                }

                EnsureNotReparsePoint(targetPath, entry.Path);
                EnsureNotReparsePoint(tempPath, entry.Path);

                if (!string.IsNullOrEmpty(currentExeFull) &&
                    string.Equals(Path.GetFullPath(targetPath), currentExeFull, StringComparison.OrdinalIgnoreCase))
                {
                    var oldPath = targetPath + ".old";
                    EnsureNotReparsePoint(oldPath, entry.Path);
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
