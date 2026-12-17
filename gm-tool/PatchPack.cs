using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace NageGmTool;

internal sealed record PatchFile(string Path, long Bytes, string Sha256, string? BaseSha256, string Status);
internal sealed record PatchIgnored(string Path, string Reason);
internal sealed record PatchScan(string BaseRoot, string UpdatedRoot, IReadOnlyList<PatchFile> Changed,
    IReadOnlyList<string> Removed, IReadOnlyList<PatchIgnored> Ignored, int Unchanged);
internal sealed record PatchResult(string ZipPath, string Sha256, int Files, long Bytes);

// Creates a client overlay only. It never writes to either input tree or executes a game/updater.
internal static class PatchPack
{
    static readonly HashSet<string> AssetExtensions = new(StringComparer.OrdinalIgnoreCase)
    { ".mes", ".ntb", ".bin", ".bmp", ".eif", ".ntt", ".amb", ".wav", ".tga", ".mao", ".phy", ".sqb", ".hel",
      ".tbl", ".ini", ".seq", ".ifl", ".fif", ".map", ".bif", ".imp", ".cub", ".mp3", ".msg", ".dob", ".efb",
      ".b", ".urs", ".dbs", ".dat", ".med", ".lst", ".ico", ".dll" };
    static readonly HashSet<string> PrivateFolders = new(StringComparer.OrdinalIgnoreCase)
    { "logs", "log", "config-backups", "backups", "secrets", "source", "reports", "regdll", "server-template", "server-setup",
      "system_server", "login_server", "agent_server", "agent_server_board", "board_server", ".git", ".vs", "obj" };
    static readonly HashSet<string> LocalFiles = new(StringComparer.OrdinalIgnoreCase)
    { "nage.ini", "NAge.opt", "DeviceInfo.txt", "verification.txt", "update.txt", "GMToolConfig.json", "settings.json" };

    static string Root(string path)
    {
        if (string.IsNullOrWhiteSpace(path)) throw new ArgumentException("กรุณาเลือกโฟลเดอร์ให้ครบ");
        var full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(path));
        if (!Directory.Exists(full)) throw new DirectoryNotFoundException("ไม่พบโฟลเดอร์: " + full);
        NoLinks(full, full);
        return full;
    }
    static bool Within(string path, string root) => string.Equals(path, root, StringComparison.OrdinalIgnoreCase) ||
        path.StartsWith(Path.EndsInDirectorySeparator(root) ? root : root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);
    // Rejects reparse points from path up to and including the selected root. Ancestors of the
    // root (e.g. a redirected Documents folder) are outside the selection and not inspected.
    static void NoLinks(string path, string root)
    {
        string top = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
        for (string? part = Path.GetFullPath(path); part != null && Within(part, top); part = Directory.GetParent(part)?.FullName)
            if ((File.GetAttributes(part) & FileAttributes.ReparsePoint) != 0)
                throw new IOException("ไม่รองรับ symbolic link หรือ junction: " + part);
    }
    static readonly System.Text.RegularExpressions.Regex ReservedName = new(@"^(CON|PRN|AUX|NUL|COM[0-9¹²³]|LPT[0-9¹²³])(\..*)?$", System.Text.RegularExpressions.RegexOptions.IgnoreCase | System.Text.RegularExpressions.RegexOptions.CultureInvariant);
    internal static bool IsReservedDeviceName(string name) => ReservedName.IsMatch(name.TrimEnd(' ', '.'));
    internal static string Relative(string root, string path)
    {
        var rel = Path.GetRelativePath(root, path).Replace('\\', '/');
        if (Path.IsPathRooted(rel) || rel.Split('/').Any(p => p is "" or "." or ".." || p.Contains(':') || IsReservedDeviceName(p)))
            throw new IOException("ตำแหน่งไฟล์ไม่อยู่ในโฟลเดอร์ที่เลือก");
        return rel;
    }
    static void ClientRoot(string root)
    {
        if (!File.Exists(Path.Combine(root, "N-Age-Play.exe")) && !File.Exists(Path.Combine(root, "Nage.exe")))
            throw new ArgumentException("เลือกโฟลเดอร์ Client เต็มที่มี N-Age-Play.exe หรือ Nage.exe อยู่ด้านใน");
    }
    static string? Excluded(string relative)
    {
        var segments = relative.Split('/'); string name = segments[^1], ext = Path.GetExtension(name);
        if (segments.Take(segments.Length - 1).Any(p => PrivateFolders.Contains(p))) return "โฟลเดอร์ผู้ดูแล / รายงาน / Server";
        if (LocalFiles.Contains(name) || name.Contains("password", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("credential", StringComparison.OrdinalIgnoreCase) || name.Contains("secret", StringComparison.OrdinalIgnoreCase)) return "ข้อมูลส่วนตัว / ค่าประจำเครื่อง";
        if (ext.Equals(".ini", StringComparison.OrdinalIgnoreCase))
            return relative.StartsWith("effect/", StringComparison.OrdinalIgnoreCase) &&
                System.Text.RegularExpressions.Regex.IsMatch(name, @"^[0-9]+\.ini$", System.Text.RegularExpressions.RegexOptions.IgnoreCase) ? null : "INI นอกข้อมูล effect ของ Client";
        if (ext.Equals(".exe", StringComparison.OrdinalIgnoreCase))
            return name.Equals("N-Age-Play.exe", StringComparison.OrdinalIgnoreCase) || name.Equals("Nage.exe", StringComparison.OrdinalIgnoreCase) ? null : "โปรแกรมที่ไม่ใช่ตัวเกม / ชุดติดตั้ง";
        if (ext.Equals(".cmd", StringComparison.OrdinalIgnoreCase))
            return name.Equals("PLAY.cmd", StringComparison.OrdinalIgnoreCase) || name.Equals("เข้าเกม.cmd", StringComparison.OrdinalIgnoreCase) ? null : "สคริปต์ที่ไม่ใช่ตัวเข้าเกม";
        if (ext.Equals(".txt", StringComparison.OrdinalIgnoreCase))
            return name.Equals("Wrongword.txt", StringComparison.OrdinalIgnoreCase) ||
                System.Text.RegularExpressions.Regex.IsMatch(name, @"^efp[0-9]+\.txt$", System.Text.RegularExpressions.RegexOptions.IgnoreCase) ? null : "ไฟล์ข้อความนอกชุดข้อมูลเกมที่รองรับ";
        return AssetExtensions.Contains(ext) ? null : "ชนิดไฟล์นอกชุด Client ที่รองรับ";
    }
    static (string Hash, long Bytes) Fingerprint(string path, string root, CancellationToken cancel)
    {
        NoLinks(path, root);
        using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer = new byte[128 * 1024]; int count; long bytes = 0;
        while ((count = file.Read(buffer)) > 0) { cancel.ThrowIfCancellationRequested(); hash.AppendData(buffer, 0, count); bytes += count; }
        return (Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant(), bytes);
    }
    static Dictionary<string, (string Hash, long Bytes)> Inventory(string root, List<PatchIgnored> ignored, CancellationToken cancel, IProgress<string>? progress)
    {
        var result = new Dictionary<string, (string, long)>(StringComparer.OrdinalIgnoreCase);
        var pending = new Stack<string>(); pending.Push(root); int done = 0;
        while (pending.TryPop(out var dir))
        {
            cancel.ThrowIfCancellationRequested(); NoLinks(dir, root);
            foreach (var entry in Directory.EnumerateFileSystemEntries(dir))
            {
                cancel.ThrowIfCancellationRequested(); string rel = Relative(root, entry);
                var attr = File.GetAttributes(entry);
                if ((attr & FileAttributes.ReparsePoint) != 0) { ignored.Add(new(rel, "ไม่ติดตาม link / junction")); continue; }
                if ((attr & FileAttributes.Directory) != 0)
                { if (PrivateFolders.Contains(Path.GetFileName(entry))) ignored.Add(new(rel + "/", "โฟลเดอร์ผู้ดูแล / Server")); else pending.Push(entry); continue; }
                string? reason = Excluded(rel);
                if (reason != null) { ignored.Add(new(rel, reason)); continue; }
                if (!result.TryAdd(rel, Fingerprint(entry, root, cancel))) throw new IOException("ชื่อไฟล์ซ้ำต่างตัวพิมพ์: " + rel);
                if (++done % 40 == 0) progress?.Report("ตรวจแล้ว " + done.ToString("N0") + " ไฟล์: " + rel);
            }
        }
        return result;
    }
    public static PatchScan Analyze(string baseFolder, string updatedFolder, CancellationToken cancel = default, IProgress<string>? progress = null)
    {
        string original = Root(baseFolder), updated = Root(updatedFolder);
        if (Within(original, updated) || Within(updated, original)) throw new ArgumentException("โฟลเดอร์เก่าและชุดแก้ไขต้องเป็นคนละโฟลเดอร์ และไม่ซ้อนกัน");
        ClientRoot(original); ClientRoot(updated);
        var ignored = new List<PatchIgnored>();
        var before = Inventory(original, new(), cancel, progress); var after = Inventory(updated, ignored, cancel, progress);
        var changed = new List<PatchFile>(); int unchanged = 0;
        foreach (var (path, value) in after.OrderBy(p => p.Key, StringComparer.OrdinalIgnoreCase))
        {
            bool existed = before.TryGetValue(path, out var old);
            if (existed && value.Hash == old.Hash) { unchanged++; continue; }
            changed.Add(new(path, value.Bytes, value.Hash, existed ? old.Hash : null, existed ? "changed" : "new"));
        }
        return new(original, updated, changed, before.Keys.Where(p => !after.ContainsKey(p)).Order(StringComparer.OrdinalIgnoreCase).ToArray(), ignored, unchanged);
    }
    public static PatchResult Build(PatchScan scan, IEnumerable<string> selectedPaths, string outputFolder, string name, CancellationToken cancel = default)
    {
        string original = Root(scan.BaseRoot), updated = Root(scan.UpdatedRoot), output = Root(outputFolder);
        ClientRoot(original); ClientRoot(updated);
        if (Within(output, original) || Within(output, updated))
            throw new ArgumentException("เลือกโฟลเดอร์ผลลัพธ์แยกจากทั้งสองโฟลเดอร์ Client");
        if (!System.Text.RegularExpressions.Regex.IsMatch(name, @"^[A-Za-z0-9][A-Za-z0-9._-]{0,79}$") || name.EndsWith('.') || IsReservedDeviceName(name))
            throw new ArgumentException("ชื่อแพตช์ใช้ A-Z a-z 0-9 จุด ขีดกลาง หรือ _ ความยาว1-80ตัว ไม่ลงท้ายด้วยจุด และไม่ใช่ชื่ออุปกรณ์ของ Windows (CON, PRN, AUX, NUL, COM1-9, LPT1-9)");
        string[] paths = selectedPaths.ToArray();
        if (paths.Length == 0 || paths.Length > 50000 || paths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != paths.Length)
            throw new ArgumentException("เลือกรายการไฟล์ที่ไม่ซ้ำอย่างน้อย1ไฟล์ (ไม่เกิน50,000ไฟล์)");
        var index = scan.Changed.ToDictionary(f => f.Path, StringComparer.Ordinal);
        var selected = paths.Select(p => index.TryGetValue(p, out var item) && Excluded(p) == null ? item : throw new ArgumentException("ไฟล์ไม่ได้อยู่ในผลตรวจ: " + p)).ToArray();
        string zipPath = Path.Combine(output, name + ".zip"), checksumPath = zipPath + ".sha256";
        if (File.Exists(zipPath) || File.Exists(checksumPath)) throw new IOException("ชื่อแพตช์นี้มีอยู่แล้ว กรุณาตั้งชื่อใหม่");
        string temporary = Path.Combine(output, ".nagepatch-" + Guid.NewGuid().ToString("N") + ".tmp");
        string checksumTemp = temporary + ".sha256";
        try
        {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Create))
            {
                foreach (var item in selected)
                {
                    cancel.ThrowIfCancellationRequested();
                    string source = Path.GetFullPath(Path.Combine(updated, item.Path.Replace('/', Path.DirectorySeparatorChar)));
                    if (!Within(source, updated) || Relative(updated, source) != item.Path) throw new IOException("ตำแหน่งไฟล์ไม่ถูกต้อง");
                    string oldPath = Path.Combine(original, item.Path.Replace('/', Path.DirectorySeparatorChar));
                    if (item.BaseSha256 != null)
                    { if (Fingerprint(oldPath, original, cancel).Hash != item.BaseSha256) throw new IOException("ชุดเก่าเปลี่ยนหลังตรวจ กรุณาเทียบใหม่: " + item.Path); }
                    else if (File.Exists(oldPath) || Directory.Exists(oldPath)) throw new IOException("ชุดเก่าเปลี่ยนหลังตรวจ กรุณาเทียบใหม่: " + item.Path);
                    NoLinks(source, updated);
                    using var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read);
                    using var target = zip.CreateEntry("GameRoot/" + item.Path, CompressionLevel.Optimal).Open();
                    using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                    byte[] buffer = new byte[128 * 1024]; int n; long bytes = 0;
                    while ((n = input.Read(buffer)) > 0) { cancel.ThrowIfCancellationRequested(); target.Write(buffer, 0, n); hash.AppendData(buffer, 0, n); bytes += n; }
                    if (bytes != item.Bytes || Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant() != item.Sha256)
                        throw new IOException("ชุดแก้ไขเปลี่ยนหลังตรวจ กรุณาเทียบใหม่: " + item.Path);
                }
                var manifest = new { format = "Nage9.ClientPatch.v1", createdUtc = DateTime.UtcNow, patchName = name,
                    layout = "GameRoot", files = selected, deletionApplied = false, removedFilesForReviewOnly = scan.Removed,
                    skippedFiles = scan.Ignored, unchangedFiles = scan.Unchanged };
                using (var writer = new StreamWriter(zip.CreateEntry("Patch-Manifest.json").Open(), new UTF8Encoding(false)))
                    writer.Write(JsonSerializer.Serialize(manifest, new JsonSerializerOptions { WriteIndented = true, PropertyNamingPolicy = JsonNamingPolicy.CamelCase }));
                using (var writer = new StreamWriter(zip.CreateEntry("อ่านก่อน.txt").Open(), new UTF8Encoding(true)))
                    writer.Write("ปิดเกมก่อนติดตั้ง และสำรอง Client เดิม\r\nนำเนื้อหาทั้งหมดใน GameRoot ไปวางทับโฟลเดอร์ที่มี N-Age-Play.exe\r\nmanifest ระบุ SHA256 เดิม/ใหม่ของไฟล์ แพตช์นี้ไม่ลบไฟล์เดิมและไม่ทำงานเอง\r\nไฟล์ที่หายจากชุดใหม่มีไว้ตรวจสอบเท่านั้น\r\nทดสอบแพตช์กับ Client สำเนาก่อนส่งให้ผู้เล่น\r\n");
            }
            // Read each selected payload back before publishing the finished archive.
            using (var zip = ZipFile.OpenRead(temporary))
                foreach (var item in selected)
                { cancel.ThrowIfCancellationRequested(); using var input = zip.GetEntry("GameRoot/" + item.Path)!.Open(); if (Convert.ToHexString(SHA256.HashData(input)).ToLowerInvariant() != item.Sha256) throw new IOException("ตรวจ ZIP ไม่ผ่าน: " + item.Path); }
            string sum = Fingerprint(temporary, output, cancel).Hash;
            File.WriteAllText(checksumTemp, sum + "  " + name + ".zip\r\n", new UTF8Encoding(false));
            cancel.ThrowIfCancellationRequested(); File.Move(temporary, zipPath);
            try { File.Move(checksumTemp, checksumPath); } catch { File.Delete(zipPath); throw; }
            return new(zipPath, sum, selected.Length, new FileInfo(zipPath).Length);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
            if (File.Exists(checksumTemp)) File.Delete(checksumTemp);
        }
    }
}
