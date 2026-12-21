using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Nage9Launcher;

internal sealed record IntegrityCheckResult(bool Passed, IReadOnlyList<string> Messages);

internal sealed class PatchManifest
{
    public string Version { get; set; } = "";
    public string Signature { get; set; } = "";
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

internal sealed record PatchRunResult(
    bool Succeeded,
    int UpdatedFiles,
    string Summary,
    bool LauncherRestartRequired = false,
    IReadOnlyDictionary<string, string>? VerifiedFileHashes = null);

internal sealed record ValidatedPatchEntry(
    PatchFileEntry Entry,
    string ExpectedSha,
    Uri FileUri,
    string TargetPath,
    string RelativePath,
    long ExpectedSize);

internal sealed class PreLaunchLocks(string gameExePath, FileStream gameExeLock, FileStream? ijl11Lock) : IDisposable
{
    public string GameExePath { get; } = gameExePath;
    public FileStream GameExeLock { get; } = gameExeLock;
    public FileStream? Ijl11Lock { get; } = ijl11Lock;

    public void Dispose()
    {
        Ijl11Lock?.Dispose();
        GameExeLock.Dispose();
    }
}

internal static class ClientIntegrity
{
    internal const long MaxManifestBytes = 2 * 1024 * 1024;          // 2 MB
    internal const long MaxSignatureBytes = 4096;                     // 4 KB
    internal const long MaxPatchFileBytes = 256L * 1024 * 1024;      // 256 MB
    internal const int MaxManifestFiles = 2000;

    private static readonly Regex Hex64 = new("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);

    private static readonly HashSet<string> ProtectedConfigFileNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "Nage9-Launcher.json",
        "Nage9-Offline-Shop.json",
        "Nage9-Register.json"
    };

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

    internal static bool TryGetAttributes(string path, out FileAttributes attrs)
    {
        try
        {
            attrs = File.GetAttributes(path);
            return true;
        }
        catch (Exception ex) when (ex is FileNotFoundException or DirectoryNotFoundException)
        {
            attrs = default;
            return false;
        }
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

    internal static Uri GetManifestSignatureUri(Uri manifestUri)
    {
        var path = manifestUri.AbsolutePath;
        var sigPath = path.EndsWith(".json", StringComparison.OrdinalIgnoreCase)
            ? path[..^5] + ".sig"
            : path + ".sig";
        var builder = new UriBuilder(manifestUri) { Path = sigPath, Query = "", Fragment = "" };
        var sigUri = builder.Uri;
        if (!IsSameOrigin(manifestUri, sigUri))
        {
            throw new InvalidOperationException("ลิงก์ไฟล์ลายเซ็นแพตช์ไม่ตรงกับโดเมนต้นทาง");
        }
        return sigUri;
    }

    internal static byte[] BuildCanonicalManifestPayload(PatchManifest manifest)
    {
        var sb = new StringBuilder();
        sb.Append("nage9-manifest-v1\n");
        sb.Append(manifest.Version ?? "").Append('\n');
        foreach (var f in manifest.Files ?? [])
        {
            sb.Append(f.Path ?? "").Append('\t')
              .Append(f.Url ?? "").Append('\t')
              .Append(LauncherConfig.NormalizeHex(f.Sha256)).Append('\t')
              .Append(f.Size).Append('\t')
              .Append(f.Bytes).Append('\n');
        }
        return Encoding.UTF8.GetBytes(sb.ToString());
    }

    internal static bool VerifyEcdsaP256Signature(
        ReadOnlySpan<byte> payload,
        ReadOnlySpan<byte> signatureBytes,
        string publicKeyBase64)
    {
        if (signatureBytes.IsEmpty) return false;
        byte[] spki;
        try
        {
            spki = LauncherConfig.DecodeSigningPublicKeySpki(publicKeyBase64);
        }
        catch (InvalidOperationException)
        {
            return false;
        }

        using var ecdsa = ECDsa.Create();
        try
        {
            ecdsa.ImportSubjectPublicKeyInfo(spki, out _);
            if (signatureBytes.Length == 64 &&
                ecdsa.VerifyData(payload, signatureBytes, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation))
            {
                return true;
            }
            return ecdsa.VerifyData(payload, signatureBytes, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence);
        }
        catch (CryptographicException)
        {
            return false;
        }
    }

    internal static bool VerifyManifestSignatureBytesOrBase64(
        ReadOnlySpan<byte> manifestBytes,
        byte[] rawSignatureFileBytes,
        string publicKeyBase64)
    {
        if (rawSignatureFileBytes.Length == 0 || rawSignatureFileBytes.Length > MaxSignatureBytes)
        {
            return false;
        }

        // First try UTF-8 Base64 text (the standard manifest.sig format).
        var text = Encoding.UTF8.GetString(rawSignatureFileBytes).Trim();
        if (!string.IsNullOrEmpty(text) && text.All(c => !char.IsControl(c) || char.IsWhiteSpace(c)))
        {
            var compact = string.Concat(text.Where(c => !char.IsWhiteSpace(c)));
            try
            {
                var decoded = Convert.FromBase64String(compact);
                if (VerifyEcdsaP256Signature(manifestBytes, decoded, publicKeyBase64))
                {
                    return true;
                }
            }
            catch (FormatException)
            {
                // Fall through to raw binary signature check below.
            }
        }

        return VerifyEcdsaP256Signature(manifestBytes, rawSignatureFileBytes, publicKeyBase64);
    }

    internal static bool IsProtectedConfigTarget(string baseDir, string resolvedTargetPath)
    {
        var fullBase = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar);
        var fullTarget = Path.GetFullPath(resolvedTargetPath);
        var relative = Path.GetRelativePath(fullBase, fullTarget);
        return ProtectedConfigFileNames.Contains(relative);
    }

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

    internal static void EnsureNotReparsePoint(string path, string originalLabel)
    {
        if (TryGetAttributes(path, out var attrs) && (attrs & FileAttributes.ReparsePoint) != 0)
        {
            throw new InvalidOperationException($"ไม่อนุญาตให้ใช้งานหรือเขียนทับ symlink หรือ junction: {originalLabel}");
        }
    }

    internal static string ResolveSafeLaunchExecutable(string baseDir, string exeFileName, string fieldName)
    {
        LauncherConfig.ValidateLocalFileName(exeFileName, fieldName, [".exe"]);
        var fullPath = SafeResolveRelativePath(baseDir, exeFileName);
        EnsureNotReparsePoint(fullPath, exeFileName);
        return fullPath;
    }

    internal static PreLaunchLocks OpenAndVerifyNormalGameForLaunch(
        string baseDir,
        LauncherConfig config,
        IReadOnlyDictionary<string, string>? verifiedManifestHashes,
        bool lastPatchFailed)
    {
        if (!string.IsNullOrWhiteSpace(config.PatchManifestUrl) && lastPatchFailed)
        {
            throw new InvalidOperationException(
                "ไม่สามารถตรวจสอบความถูกต้องของไฟล์เกมได้ เนื่องจากการอัปเดตแพตช์ล่าสุดไม่สำเร็จ\nกรุณากดปุ่ม \"อัปเดตแพตช์\" เพื่อตรวจสอบและซ่อมแซมไฟล์เกมก่อนเข้าเล่น");
        }

        var exePath = ResolveSafeLaunchExecutable(baseDir, config.NormalGameExe, nameof(config.NormalGameExe));
        if (!File.Exists(exePath))
        {
            throw new InvalidOperationException(
                $"ไม่พบไฟล์ตัวเกมโหมดปกติ: {config.NormalGameExe}\nกรุณาแตกไฟล์แพ็กเกจเกมให้ครบหรือกดอัปเดตแพตช์ก่อนเข้าเล่น");
        }

        FileStream? exeLock = null;
        FileStream? ijlLock = null;
        try
        {
            EnsureNotReparsePoint(exePath, config.NormalGameExe);
            exeLock = new FileStream(exePath, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (verifiedManifestHashes is not null &&
                verifiedManifestHashes.TryGetValue(config.NormalGameExe, out var expectedGameSha))
            {
                var actualGameSha = Convert.ToHexString(SHA256.HashData(exeLock)).ToLowerInvariant();
                if (!string.Equals(actualGameSha, expectedGameSha, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException(
                        $"ตรวจพบไฟล์ {config.NormalGameExe} ไม่ตรงกับรายการแพตช์ที่ตรวจสอบแล้ว (อาจถูกแก้ไขหรือไม่สมบูรณ์)\nกรุณากดปุ่ม \"อัปเดตแพตช์\" เพื่อดาวน์โหลดไฟล์ที่ถูกต้องใหม่ก่อนเข้าเล่น");
                }
            }

            var ijlPath = SafeResolveRelativePath(baseDir, "ijl11.dll");
            if (TryGetAttributes(ijlPath, out var ijlAttrs))
            {
                if ((ijlAttrs & FileAttributes.ReparsePoint) != 0)
                {
                    throw new InvalidOperationException("ไม่อนุญาตให้ใช้งาน symlink หรือ junction: ijl11.dll");
                }
                if ((ijlAttrs & FileAttributes.Directory) != 0)
                {
                    throw new InvalidOperationException("ไฟล์ ijl11.dll ไม่ถูกต้อง");
                }
                ijlLock = new FileStream(ijlPath, FileMode.Open, FileAccess.Read, FileShare.Read);
                if (verifiedManifestHashes is not null &&
                    verifiedManifestHashes.TryGetValue("ijl11.dll", out var expectedIjlSha))
                {
                    var actualIjlSha = Convert.ToHexString(SHA256.HashData(ijlLock)).ToLowerInvariant();
                    if (!string.Equals(actualIjlSha, expectedIjlSha, StringComparison.OrdinalIgnoreCase))
                    {
                        throw new InvalidOperationException(
                            "ตรวจพบไฟล์ ijl11.dll ไม่ตรงกับรายการแพตช์ที่ตรวจสอบแล้ว (อาจถูกแก้ไขหรือไม่สมบูรณ์)\nกรุณากดปุ่ม \"อัปเดตแพตช์\" เพื่อดาวน์โหลดไฟล์ที่ถูกต้องใหม่ก่อนเข้าเล่น");
                    }
                }
            }
            else if (verifiedManifestHashes is not null && verifiedManifestHashes.ContainsKey("ijl11.dll"))
            {
                throw new InvalidOperationException(
                    "ไม่พบไฟล์ ijl11.dll ตามรายการแพตช์ที่ตรวจสอบแล้ว\nกรุณากดปุ่ม \"อัปเดตแพตช์\" เพื่อดาวน์โหลดไฟล์ให้ครบก่อนเข้าเล่น");
            }

            var result = new PreLaunchLocks(exePath, exeLock, ijlLock);
            exeLock = ijlLock = null;
            return result;
        }
        catch
        {
            ijlLock?.Dispose();
            exeLock?.Dispose();
            throw;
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

    internal static (List<ValidatedPatchEntry> Entries, Dictionary<string, string> HashMap) ValidateManifestEntries(
        string baseDir,
        Uri manifestUri,
        PatchManifest manifest)
    {
        var files = manifest.Files ?? new List<PatchFileEntry>();
        if (files.Count > MaxManifestFiles)
        {
            throw new InvalidOperationException($"จำนวนไฟล์ในรายการแพตช์เกินขีดจำกัด ({MaxManifestFiles} ไฟล์)");
        }

        var fullBase = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar);
        var seenPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var validated = new List<ValidatedPatchEntry>(files.Count);
        var hashMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        foreach (var entry in files)
        {
            if (entry is null)
            {
                throw new InvalidOperationException("พบรายการไฟล์ว่างในรายการแพตช์");
            }
            var expectedSha = LauncherConfig.NormalizeHex(entry.Sha256);
            if (!Hex64.IsMatch(expectedSha))
            {
                throw new InvalidOperationException($"ข้อมูลตรวจสอบไฟล์ไม่ถูกต้อง ({entry.Path})");
            }
            if (entry.Size < 0 || entry.Bytes < 0)
            {
                throw new InvalidOperationException($"ขนาดไฟล์ในรายการแพตช์ไม่ถูกต้อง ({entry.Path})");
            }
            var expectedSize = entry.Size > 0 ? entry.Size : (entry.Bytes > 0 ? entry.Bytes : 0);
            if (expectedSize > MaxPatchFileBytes)
            {
                throw new InvalidOperationException($"ขนาดไฟล์แพตช์เกินขีดจำกัด 256 MB ({entry.Path})");
            }

            var fileUri = ResolveAndValidatePatchFileUri(manifestUri, entry.Url, entry.Path);
            var targetPath = SafeResolveRelativePath(baseDir, entry.Path);
            var normalizedTarget = Path.GetFullPath(targetPath);

            if (IsProtectedConfigTarget(baseDir, normalizedTarget))
            {
                throw new InvalidOperationException($"ไม่อนุญาตให้แพตช์เขียนทับไฟล์ตั้งค่าความปลอดภัย: {entry.Path}");
            }
            if (!seenPaths.Add(normalizedTarget))
            {
                throw new InvalidOperationException($"พบเส้นทางไฟล์ซ้ำในรายการแพตช์: {entry.Path}");
            }

            var relPath = Path.GetRelativePath(fullBase, normalizedTarget);
            validated.Add(new ValidatedPatchEntry(entry, expectedSha, fileUri, normalizedTarget, relPath, expectedSize));
            hashMap[relPath] = expectedSha;
        }

        return (validated, hashMap);
    }

    public static IntegrityCheckResult VerifyLocalClient(
        string baseDir,
        LauncherConfig config,
        IReadOnlyDictionary<string, string>? verifiedManifestHashes = null)
    {
        var messages = new List<string>();
        var ok = true;

        void CheckExists(string fileName, string label)
        {
            var full = Path.Combine(baseDir, fileName);
            if (TryGetAttributes(full, out var attrs) && (attrs & FileAttributes.ReparsePoint) != 0)
            {
                ok = false;
                messages.Add($"[ไม่อนุญาต symlink/junction] {label}: {fileName}");
                return;
            }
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
        CheckExists("ijl11.dll", "ระบบเสริมและร้านค้าในเกม");

        if (verifiedManifestHashes is not null)
        {
            foreach (var key in new[] { config.NormalGameExe, "ijl11.dll" })
            {
                if (!verifiedManifestHashes.TryGetValue(key, out var expectedSha)) continue;
                var full = Path.Combine(baseDir, key);
                if (!File.Exists(full))
                {
                    ok = false;
                    messages.Add($"[ขาดไฟล์ตามแพตช์] {key}");
                }
                else
                {
                    var actualSha = ComputeFileSha256(full);
                    if (!string.Equals(actualSha, expectedSha, StringComparison.OrdinalIgnoreCase))
                    {
                        ok = false;
                        messages.Add($"[SHA-256 ไม่ตรงกับแพตช์] {key}");
                    }
                    else
                    {
                        messages.Add($"[SHA-256 ตรงกับแพตช์] {key}");
                    }
                }
            }
        }

        var shopCfgPath = Path.Combine(baseDir, "Nage9-Offline-Shop.json");
        var offlineExePath = Path.Combine(baseDir, config.OfflineGameExe);
        if (File.Exists(shopCfgPath) && File.Exists(offlineExePath))
        {
            try
            {
                EnsureNotReparsePoint(shopCfgPath, "Nage9-Offline-Shop.json");
                EnsureNotReparsePoint(offlineExePath, config.OfflineGameExe);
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
        else if (!string.IsNullOrWhiteSpace(config.OfflineGameSha256) && File.Exists(offlineExePath))
        {
            try
            {
                EnsureNotReparsePoint(offlineExePath, config.OfflineGameExe);
                var expected = LauncherConfig.NormalizeHex(config.OfflineGameSha256);
                var actual = ComputeFileSha256(offlineExePath);
                if (!string.Equals(expected, actual, StringComparison.OrdinalIgnoreCase))
                {
                    ok = false;
                    messages.Add($"[SHA-256 ไม่ตรง] {config.OfflineGameExe} ไม่ตรงกับค่าที่ฝังไว้ในตัวเข้าเกม");
                }
                else
                {
                    messages.Add($"[SHA-256 ตรงกัน] {config.OfflineGameExe} พร้อมใช้งานร้านออฟไลน์");
                }
            }
            catch (Exception ex)
            {
                ok = false;
                messages.Add($"[ตรวจสอบผิดพลาด] ตรวจสอบ {config.OfflineGameExe} ไม่ได้: {ex.Message}");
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

    internal static async Task<byte[]> ReadManifestBytesBoundedAsync(HttpClient http, Uri manifestUri, CancellationToken ct)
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

        return ms.ToArray();
    }

    internal static async Task<string> ReadManifestBoundedAsync(HttpClient http, Uri manifestUri, CancellationToken ct) =>
        Encoding.UTF8.GetString(await ReadManifestBytesBoundedAsync(http, manifestUri, ct).ConfigureAwait(false));

    internal static async Task<byte[]?> TryReadSignatureBoundedAsync(HttpClient http, Uri sigUri, CancellationToken ct)
    {
        using var resp = await http.GetAsync(sigUri, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false);
        if (resp.StatusCode == HttpStatusCode.NotFound)
        {
            return null;
        }
        resp.EnsureSuccessStatusCode();

        if (resp.Content.Headers.ContentLength is long contentLen && contentLen > MaxSignatureBytes)
        {
            throw new InvalidOperationException("ขนาดไฟล์ลายเซ็นแพตช์เกินขีดจำกัดที่กำหนด");
        }

        await using var src = await resp.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
        using var ms = new MemoryStream();
        var buffer = new byte[1024];
        int read;
        while ((read = await src.ReadAsync(buffer, ct).ConfigureAwait(false)) > 0)
        {
            if (ms.Length + read > MaxSignatureBytes)
            {
                throw new InvalidOperationException("ขนาดไฟล์ลายเซ็นแพตช์เกินขีดจำกัดที่กำหนด");
            }
            ms.Write(buffer, 0, read);
        }

        return ms.ToArray();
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
        return await ApplyPatchWithHttpClientAsync(baseDir, config, http, manifestUri, progress, ct).ConfigureAwait(false);
    }

    internal static async Task<PatchRunResult> ApplyPatchWithHttpClientAsync(
        string baseDir,
        LauncherConfig config,
        HttpClient http,
        Uri manifestUri,
        IProgress<PatchProgress>? progress = null,
        CancellationToken ct = default)
    {
        progress?.Report(new PatchProgress("กำลังตรวจสอบอัปเดตแพตช์...", 15));
        var manifestBytes = await ReadManifestBytesBoundedAsync(http, manifestUri, ct).ConfigureAwait(false);
        var manifest = JsonSerializer.Deserialize<PatchManifest>(manifestBytes, new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true,
            MaxDepth = 16
        }) ?? throw new InvalidOperationException("ไม่สามารถอ่านรายการแพตช์จากเซิร์ฟเวอร์ได้");

        // Fail-closed ECDSA P-256 signature verification whenever PatchSigningPublicKey is configured.
        var signingKey = config.EffectivePatchSigningPublicKey;
        if (!string.IsNullOrWhiteSpace(signingKey))
        {
            var sigUri = GetManifestSignatureUri(manifestUri);
            var companionSig = await TryReadSignatureBoundedAsync(http, sigUri, ct).ConfigureAwait(false);
            if (companionSig is not null)
            {
                if (!VerifyManifestSignatureBytesOrBase64(manifestBytes, companionSig, signingKey))
                {
                    throw new InvalidOperationException("ลายเซ็นดิจิทัลของรายการแพตช์ (manifest.sig) ไม่ถูกต้อง ยกเลิกการอัปเดต");
                }
            }
            else if (!string.IsNullOrWhiteSpace(manifest.Signature))
            {
                byte[] inlineSigBytes;
                try
                {
                    inlineSigBytes = Convert.FromBase64String(manifest.Signature.Trim());
                }
                catch (FormatException)
                {
                    throw new InvalidOperationException("รูปแบบลายเซ็นดิจิทัลในรายการแพตช์ไม่ถูกต้อง ยกเลิกการอัปเดต");
                }
                var canonicalPayload = BuildCanonicalManifestPayload(manifest);
                if (!VerifyEcdsaP256Signature(canonicalPayload, inlineSigBytes, signingKey))
                {
                    throw new InvalidOperationException("ลายเซ็นดิจิทัลในรายการแพตช์ไม่ถูกต้อง ยกเลิกการอัปเดต");
                }
            }
            else
            {
                throw new InvalidOperationException("ไม่พบลายเซ็นดิจิทัลของรายการแพตช์ (manifest.sig) ยกเลิกการอัปเดต");
            }
        }

        // Validate ALL manifest entries up front (bounds, protected configs, duplicate paths, same-origin URIs, reparse points)
        // before downloading or writing any file to disk.
        var (validatedEntries, hashMap) = ValidateManifestEntries(baseDir, manifestUri, manifest);
        if (validatedEntries.Count == 0)
        {
            progress?.Report(new PatchProgress("ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น", 100));
            return new PatchRunResult(true, 0, "ตัวเกมเป็นเวอร์ชันล่าสุดแล้ว พร้อมเข้าเล่น", VerifiedFileHashes: hashMap);
        }

        var currentExeFull = string.IsNullOrWhiteSpace(Environment.ProcessPath)
            ? ""
            : Path.GetFullPath(Environment.ProcessPath);
        var updated = 0;
        var restartNeeded = false;

        for (int idx = 0; idx < validatedEntries.Count; idx++)
        {
            var item = validatedEntries[idx];
            var entry = item.Entry;
            var expectedSha = item.ExpectedSha;
            var fileUri = item.FileUri;
            var targetPath = item.TargetPath;
            var expectedSize = item.ExpectedSize;

            var basePct = 20 + (int)((idx / (double)validatedEntries.Count) * 75.0);
            if (File.Exists(targetPath) && string.Equals(ComputeFileSha256(targetPath), expectedSha, StringComparison.OrdinalIgnoreCase))
            {
                progress?.Report(new PatchProgress($"กำลังตรวจไฟล์เกม ({idx + 1}/{validatedEntries.Count})...", basePct));
                continue;
            }

            var maxAllowedBytes = expectedSize > 0 ? Math.Min(expectedSize, MaxPatchFileBytes) : MaxPatchFileBytes;

            var fileNameOnly = Path.GetFileName(entry.Path);
            progress?.Report(new PatchProgress($"กำลังอัปเดตไฟล์ ({idx + 1}/{validatedEntries.Count}): {fileNameOnly}...", basePct));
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
                                var curPct = 20 + (int)(((idx + fileFrac) / validatedEntries.Count) * 75.0);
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
        return new PatchRunResult(true, updated, summary, restartNeeded, hashMap);
    }
}
