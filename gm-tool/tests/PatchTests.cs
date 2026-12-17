using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using NageGmTool;

internal static partial class Program
{
    static object RunPatchTools(string root)
    {
        var checks = new List<string>();
        void Assert(bool value, string name) { if (!value) throw new Exception("FAIL: " + name); checks.Add(name); }
        void Reject(Action action, string name)
        { bool rejected = false; try { action(); } catch (Exception e) when (e is ArgumentException or IOException or OperationCanceledException or UnauthorizedAccessException) { rejected = true; } Assert(rejected, name); }
        string work = Path.GetFullPath(Path.Combine(root, ".staging", "gm-patch-tests-" + Guid.NewGuid().ToString("N")));
        string old = Path.Combine(work, "old"), next = Path.Combine(work, "updated"), output = Path.Combine(work, "output");
        foreach (var dir in new[] { old, next, output }) Directory.CreateDirectory(dir);
        void Put(string folder, string path, string value)
        { string file = Path.Combine(folder, path.Replace('/', Path.DirectorySeparatorChar)); Directory.CreateDirectory(Path.GetDirectoryName(file)!); File.WriteAllText(file, value, new UTF8Encoding(false)); }
        string Hash(string file) { using var stream = File.OpenRead(file); return Convert.ToHexString(SHA256.HashData(stream)).ToLowerInvariant(); }
        try
        {
            Put(old, "UI/button.ntt", "original image"); Put(next, "UI/button.ntt", "new Thai image");
            Put(old, "data.bin", "same data"); Put(next, "data.bin", "same data");
            Put(old, "old.msg", "removed data"); Put(next, "map/new.MAP", "new scene");
            Put(old, "N-Age-Play.exe", "old inert exe fixture"); Put(next, "N-Age-Play.exe", "new inert exe fixture");
            Put(next, "PLAY.cmd", "inert text fixture"); Put(next, "efp1.txt", "effect data"); Put(next, "effect/004.ini", "[effect]\ncolor=1");
            Put(next, "ijl11.dll", "inert dll fixture");
            foreach (var path in new[] { "GMToolConfig.json", "settings.json", "secret.ini", "nage.ini", "NAge.opt", "Nage9-TH.exe", "update.EXE", "bundle.rar", "bundle.zip", "db.bak", "account.pfx", "unknown.ps1", "notes.txt", "source/model.bin", "logs/message.msg", "server-template/map/fake.bin" }) Put(next, path, "SENSITIVE SYNTHETIC FIXTURE");
            var scan = PatchPack.Analyze(old, next);
            Assert(scan.Changed.Count == 7, "Only supported changed/new client files included");
            Assert(scan.Unchanged == 1 && scan.Removed.SequenceEqual(new[] { "old.msg" }), "Unchanged and removed file reporting accurate");
            Assert(scan.Ignored.Count == 16, "Known config, credentials, archives, local preferences and admin trees excluded");
            Assert(scan.Changed.All(f => !f.Path.Contains('\\') && f.Sha256.Length == 64), "Portable relative paths and SHA256 generated");
            var changed = scan.Changed.Single(f => f.Path == "UI/button.ntt");
            Assert(changed.Status == "changed" && changed.BaseSha256 == Hash(Path.Combine(old, "UI/button.ntt")), "Base fingerprint captured");
            Assert(scan.Changed.Single(f => f.Path == "map/new.MAP").BaseSha256 == null, "New files have no false base fingerprint");
            Reject(() => PatchPack.Analyze(old, old), "Same input folder rejected");
            Directory.CreateDirectory(Path.Combine(old, "nested"));
            Reject(() => PatchPack.Analyze(old, Path.Combine(old, "nested")), "Nested input folders rejected");
            Reject(() => PatchPack.Analyze("", next), "Empty folder rejected");
            Reject(() => PatchPack.Analyze(output, next), "Folder without client executable rejected");
            var cancel = new CancellationTokenSource(); cancel.Cancel();
            Reject(() => PatchPack.Analyze(old, next, cancel.Token), "Canceled scan aborts");
            Reject(() => PatchPack.Build(scan, [], output, "empty"), "Empty selection rejected");
            Reject(() => PatchPack.Build(scan, ["UI/button.ntt", "UI/button.ntt"], output, "duplicates"), "Duplicate selection rejected");
            Reject(() => PatchPack.Build(scan, ["../outside.bin"], output, "traversal"), "Traversal selection rejected");
            Reject(() => PatchPack.Build(scan, ["settings.json"], output, "settings"), "Excluded private file cannot be manually selected");
            Reject(() => PatchPack.Build(scan, [changed.Path], next, "nested"), "Output inside updated client rejected");
            Reject(() => PatchPack.Build(scan, [changed.Path], old, "nested"), "Output inside base client rejected");
            var sharedParent = PatchPack.Build(scan, [changed.Path], work, "parent");
            Assert(File.Exists(sharedParent.ZipPath) && sharedParent.Sha256 == Hash(sharedParent.ZipPath), "Common parent outside client trees is a valid output folder");
            foreach (var name in new[] { "../escape", "bad/name", "bad:name", "x.", "", "name with space", new string('x', 81), "CON", "con", "PRN", "AUX", "NUL", "nul.txt", "COM1", "com9.zip", "LPT1", "Lpt9.patch" })
                Reject(() => PatchPack.Build(scan, [changed.Path], output, name), "Unsafe package name rejected: " + (name.Length > 30 ? "overlong" : name));
            Assert(!PatchPack.IsReservedDeviceName("CONSOLE") && !PatchPack.IsReservedDeviceName("COM10") && !PatchPack.IsReservedDeviceName("Client-1.0") && PatchPack.IsReservedDeviceName("aux.tar.gz"), "Only exact Windows device names are reserved");
            foreach (var reservedRel in new[] { "CON", "NUL.txt", "ui/PRN.ntt", "COM1/file.bin", "LPT9/sub/x.msg" })
                Reject(() => PatchPack.Relative(next, Path.Combine(next, reservedRel.Replace('/', Path.DirectorySeparatorChar))), "Reserved device path segment rejected in Relative(): " + reservedRel);
            // Security regression checks: GMToolConfig.example.json ProfileId, remote SQL TLS policy, and cert-pin validation.
            var exampleCfg = JsonSerializer.Deserialize<ConnectionProfile>(File.ReadAllText(Path.Combine(root, "gm-tool", "GMToolConfig.example.json")))!;
            exampleCfg.SqlUser = "gm_example"; exampleCfg.Validate();
            Assert(Guid.TryParseExact(exampleCfg.ProfileId, "N", out _), "GMToolConfig.example.json has valid 32-char hex ProfileId");
            Assert(ConnectionProfile.IsPrivateOrLoopbackHost("192.168.1.13") && ConnectionProfile.IsPrivateOrLoopbackHost("10.0.0.5") && ConnectionProfile.IsPrivateOrLoopbackHost("172.16.0.1") && !ConnectionProfile.IsPrivateOrLoopbackHost("140.99.98.145"), "RFC1918 private vs public host classification accurate");
            (new ConnectionProfile { Host = "192.168.1.13", SqlUser = "gm", Encrypt = true, TrustServerCertificate = true }).Validate();
            Reject(() => (new ConnectionProfile { Host = "140.99.98.145", SqlUser = "gm", Encrypt = true, TrustServerCertificate = true }).Validate(), "TrustServerCertificate=true rejected on public internet host by default");
            (new ConnectionProfile { Host = "140.99.98.145", SqlUser = "gm", Encrypt = true, TrustServerCertificate = true, AllowPublicTrustServerCertificate = true }).Validate();
            Reject(() => new ApiClient("https://140.99.98.145:8443", new byte[16]), "ApiClient rejects invalid-length raw SHA-256 pin");
            Reject(() => new ApiClient("https://140.99.98.145:8443", null, "not-a-valid-sha256"), "ApiClient rejects malformed expectedSha256");
            using (var pinnedByHex = new ApiClient("https://140.99.98.145:8443", null, new string('A', 64))) { Assert(pinnedByHex.Server.Host == "140.99.98.145", "ApiClient accepts valid 64-hex SHA-256 pin"); }
            // Skills grid: numeric (not string) change detection; unchanged legacy values never validated.
            Assert(SkillEdits.Same("0100", "100") && SkillEdits.Same(" 7 ", "7") && !SkillEdits.Same("101", "100") && !SkillEdits.Same("", "0"), "Skill values compare numerically");
            Assert(!SkillEdits.Changed("0100", "100", 0, 50, "x", out _), "Leading zeros on an over-cap legacy value are not a change");
            Assert(!SkillEdits.Changed("900", "900", 0, 50, "x", out _), "Unchanged over-cap legacy row does not block saving");
            Assert(SkillEdits.Changed("012", "10", 0, 50, "x", out long skillValue) && skillValue == 12, "Changed value is parsed and normalized");
            Reject(() => SkillEdits.Changed("51", "10", 0, 50, "x", out _), "Changed value above cap rejected");
            Reject(() => SkillEdits.Changed("-1", "10", 0, 50, "x", out _), "Changed negative value rejected");
            Reject(() => SkillEdits.Changed("abc", "10", 0, 50, "x", out _), "Changed non-numeric value rejected");
            // Only edit-token conflicts force a reload in editors.
            Assert(Ui.StaleToken(new ApiException(409, "ข้อมูลแม่แบบเปลี่ยนแล้ว กรุณาโหลดใหม่ก่อนบันทึก")) && !Ui.StaleToken(new ApiException(409, "ชนิดหรือค่าตัวเลขสำรองไม่ตรงกับ SQL schema")) && !Ui.StaleToken(new ApiException(400, "ข้อมูลเปลี่ยนแล้ว")), "Stale-token 409 distinguished from validation 409");
            // Process guard: addresses bound to this machine are local; foreign addresses are not.
            var localIp = ConnectionProfile.LocalAddresses().FirstOrDefault(a => a.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork && !System.Net.IPAddress.IsLoopback(a));
            Assert((localIp == null || ConnectionProfile.LocalMachine(localIp.ToString())) && ConnectionProfile.LocalMachine("127.0.0.1") && ConnectionProfile.LocalMachine(Environment.MachineName.ToLowerInvariant()) && !ConnectionProfile.LocalMachine("203.0.113.77"), "Local NIC address recognised as this machine");
            // Damaged DPAPI secret file is ignored (and quarantined) instead of breaking the login window.
            var secretProfile = new ConnectionProfile { SqlUser = "qa_corrupt", RememberSqlPassword = true };
            string secretFile = ConfigStore.SecretFile(secretProfile);
            Directory.CreateDirectory(Path.GetDirectoryName(secretFile)!);
            try
            {
                File.WriteAllText(secretFile, "{ not json");
                var secrets = ConfigStore.Secrets(secretProfile);
                Assert(secrets.SqlPassword == "" && File.Exists(secretFile + ".corrupt") && !File.Exists(secretFile), "Corrupt secret file treated as no secrets and quarantined");
                File.WriteAllText(secretFile, "null");
                Assert(ConfigStore.Secrets(secretProfile).SqlPassword == "", "Null secret file treated as no secrets");
            }
            finally { foreach (var f in new[] { secretFile, secretFile + ".corrupt" }) if (File.Exists(f)) File.Delete(f); }
            string[] selected = ["UI/button.ntt", "map/new.MAP"];
            var result = PatchPack.Build(scan, selected, output, "Client-test_1.0");
            Assert(result.Files == 2 && result.Sha256 == Hash(result.ZipPath), "Published ZIP SHA256 matches bytes");
            Assert(File.ReadAllText(result.ZipPath + ".sha256").StartsWith(result.Sha256 + "  Client-test_1.0.zip"), "Checksum sidecar names the finished archive");
            using (var zip = ZipFile.OpenRead(result.ZipPath))
            {
                Assert(zip.Entries.Count == 4 && zip.GetEntry("GameRoot/UI/button.ntt") != null && zip.GetEntry("GameRoot/map/new.MAP") != null, "ZIP contains only selected overlay plus manifest and guide");
                Assert(zip.Entries.All(e => !e.FullName.Contains("settings", StringComparison.OrdinalIgnoreCase) && !e.FullName.Contains("..")), "No private config or unsafe ZIP entries");
                using var input = zip.GetEntry("GameRoot/UI/button.ntt")!.Open();
                Assert(Convert.ToHexString(SHA256.HashData(input)).ToLowerInvariant() == changed.Sha256, "Archived payload verified by actual decompression");
                using var reader = new StreamReader(zip.GetEntry("Patch-Manifest.json")!.Open()); string text = reader.ReadToEnd();
                using var json = JsonDocument.Parse(text); var doc = json.RootElement;
                Assert(doc.GetProperty("format").GetString() == "Nage9.ClientPatch.v1" && !doc.GetProperty("deletionApplied").GetBoolean(), "Versioned manifest explicitly reports no automatic deletion");
                Assert(doc.GetProperty("files").GetArrayLength() == 2 && !text.Contains(work.Replace("\\", "\\\\"), StringComparison.OrdinalIgnoreCase), "Manifest has selected files and no machine-specific absolute paths");
                Assert(zip.GetEntry("GameRoot/old.msg") == null && File.Exists(Path.Combine(old, "old.msg")), "Missing updated files reported without deleting base data");
            }
            string publishedHash = Hash(result.ZipPath);
            Reject(() => PatchPack.Build(scan, selected, output, "Client-test_1.0"), "Existing package never overwritten");
            Assert(Hash(result.ZipPath) == publishedHash, "Rejected overwrite preserves original package");
            Put(next, "UI/button.ntt", "changed after scan");
            Reject(() => PatchPack.Build(scan, [changed.Path], output, "stale-new"), "Updated file drift after preview rejected");
            Assert(!File.Exists(Path.Combine(output, "stale-new.zip")) && !Directory.EnumerateFiles(output, ".nagepatch-*").Any(), "Failed build leaves no published or temporary archive");
            Put(next, "UI/button.ntt", "new Thai image"); Put(old, "UI/button.ntt", "base changed after scan");
            Reject(() => PatchPack.Build(scan, [changed.Path], output, "stale-base"), "Base file drift after preview rejected");
            Put(old, "UI/button.ntt", "original image"); Put(old, "map/new.MAP", "newly appeared base");
            Reject(() => PatchPack.Build(scan, ["map/new.MAP"], output, "base-added"), "Formerly new target appearing in base rejected");
            Reject(() => PatchPack.Build(scan, [changed.Path], output, "cancelled", cancel.Token), "Canceled build aborts before publication");
            Assert(!File.Exists(Path.Combine(output, "cancelled.zip")), "Canceled build publishes no package");
            // Link support depends on Windows privilege; exercise if the host permits creation.
            string link = Path.Combine(next, "linked-assets"); bool linkCreated = false;
            try { Directory.CreateSymbolicLink(link, old); linkCreated = true; } catch (Exception e) when (e is UnauthorizedAccessException or IOException) { }
            if (!linkCreated) linkCreated = MakeJunction(link, old);
            static bool MakeJunction(string link, string target)
            {
                // Junctions do not need the Windows symbolic-link privilege.
                var start = new System.Diagnostics.ProcessStartInfo("powershell.exe") { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
                foreach (string arg in new[] { "-NoProfile", "-NonInteractive", "-Command", "New-Item -ItemType Junction -Path '" + link.Replace("'", "''") + "' -Target '" + target.Replace("'", "''") + "' -ErrorAction Stop | Out-Null" }) start.ArgumentList.Add(arg);
                using var process = System.Diagnostics.Process.Start(start)!;
                if (!process.WaitForExit(10000)) { process.Kill(true); throw new Exception("Junction fixture timed out"); }
                return process.ExitCode == 0 && Directory.Exists(link) && (File.GetAttributes(link) & FileAttributes.ReparsePoint) != 0;
            }
            if (linkCreated)
            {
                try
                {
                    var linkScan = PatchPack.Analyze(old, next);
                    Assert(linkScan.Ignored.Any(f => f.Path == "linked-assets" && f.Reason.Contains("link")), "Directory symlink is recorded and never traversed");
                    Reject(() => PatchPack.Analyze(link, next), "Symlink input root rejected");
                }
                finally { Directory.Delete(link); }
                // A link ABOVE the selected folders (e.g. redirected profile folders) is outside the selection and allowed.
                string realParent = Path.Combine(work, "real-parent"), aliasParent = Path.Combine(work, "alias-parent");
                Directory.CreateDirectory(realParent);
                foreach (var (from, to) in new[] { (old, "old"), (next, "updated") })
                    foreach (var file in Directory.EnumerateFiles(from, "*", SearchOption.AllDirectories))
                    { string dest = Path.Combine(realParent, to, Path.GetRelativePath(from, file)); Directory.CreateDirectory(Path.GetDirectoryName(dest)!); File.Copy(file, dest); }
                if (MakeJunction(aliasParent, realParent))
                {
                    try
                    {
                        var aliased = PatchPack.Analyze(Path.Combine(aliasParent, "old"), Path.Combine(aliasParent, "updated"));
                        Assert(aliased.Changed.Count > 0, "Junction in an ancestor of the selected folders is accepted");
                    }
                    finally { Directory.Delete(aliasParent); }
                }
            }
            return new { status = "PASS", total = checks.Count, checks, linkTestPerformed = linkCreated,
                productionGameFilesModified = false, sqlConnectionsMade = false };
        }
        finally
        {
            string staging = Path.GetFullPath(Path.Combine(root, ".staging")) + Path.DirectorySeparatorChar;
            if (!work.StartsWith(staging, StringComparison.OrdinalIgnoreCase) || !Path.GetFileName(work).StartsWith("gm-patch-tests-")) throw new Exception("Invalid QA cleanup target");
            Directory.Delete(work, true);
        }
    }
}
