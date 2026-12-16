using System.Security.Cryptography;
using System.Text.Json;
using Nage9Launcher;

int passed = 0;
int total = 0;

void Check(string name, bool condition, string detail = "")
{
    total++;
    if (condition)
    {
        passed++;
        Console.WriteLine($"PASS  {name}");
    }
    else
    {
        throw new Exception($"FAIL  {name}: {detail}");
    }
}

void CheckThrows<T>(string name, Action action) where T : Exception
{
    total++;
    try
    {
        action();
        throw new Exception($"FAIL  {name}: expected {typeof(T).Name} was not thrown");
    }
    catch (T)
    {
        passed++;
        Console.WriteLine($"PASS  {name}");
    }
}

var tempDir = Path.Combine(Path.GetTempPath(), "Nage9LauncherTests_" + Guid.NewGuid().ToString("N"));
Directory.CreateDirectory(tempDir);
try
{
    // 1. Default config validates cleanly
    var def = new LauncherConfig();
    def.Validate();
    Check("Default LauncherConfig validates", def.GameLoginPort == 300 && def.GameAgentPort == 100);

    // 2. Load from directory falls back to sibling Nage9-Register.json pin
    var fakePin = new string('a', 64);
    File.WriteAllText(Path.Combine(tempDir, "Nage9-Register.json"),
        JsonSerializer.Serialize(new { Endpoint = "https://192.168.1.13:8443", CertificateSha256 = fakePin }));
    var loaded = LauncherConfig.LoadFromDirectory(tempDir);
    Check("Fallback reads CertificateSha256 from sibling Nage9-Register.json", loaded.CertificateSha256 == fakePin);

    // 3. Reject HTTP WebUrl, bad cert pin, bad port, path traversal EXE names
    CheckThrows<InvalidOperationException>("Reject HTTP WebUrl", () =>
        new LauncherConfig { WebUrl = "http://192.168.1.13:8443" }.Validate());
    CheckThrows<InvalidOperationException>("Reject HTTP PatchManifestUrl", () =>
        new LauncherConfig { PatchManifestUrl = "http://192.168.1.13/manifest.json" }.Validate());
    CheckThrows<InvalidOperationException>("Reject short CertificateSha256", () =>
        new LauncherConfig { CertificateSha256 = "abcd1234" }.Validate());
    CheckThrows<InvalidOperationException>("Reject path traversal in NormalGameExe", () =>
        new LauncherConfig { NormalGameExe = "..\\evil.exe" }.Validate());
    CheckThrows<InvalidOperationException>("Reject rooted path in RegisterExe", () =>
        new LauncherConfig { RegisterExe = "C:\\Windows\\notepad.exe" }.Validate());
    CheckThrows<InvalidOperationException>("Reject out-of-range port", () =>
        new LauncherConfig { GameLoginPort = 70000 }.Validate());

    // 4. SafeResolveRelativePath blocks traversal and rooted paths
    var safe = ClientIntegrity.SafeResolveRelativePath(tempDir, "interface/ui.ntt");
    Check("SafeResolveRelativePath accepts clean nested path",
        safe.StartsWith(Path.GetFullPath(tempDir), StringComparison.OrdinalIgnoreCase));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks .. traversal", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "..\\..\\outside.txt"));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks absolute path", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "C:\\Windows\\win.ini"));

    // 5. VerifyLocalClient detects missing files, then passes when complete & SHA matches, then fails on SHA mismatch
    var resMissing = ClientIntegrity.VerifyLocalClient(tempDir, loaded);
    Check("VerifyLocalClient fails when required files missing", !resMissing.Passed);

    var gameBytes = "fake-offline-game-binary"u8.ToArray();
    var gameSha = Convert.ToHexString(SHA256.HashData(gameBytes)).ToLowerInvariant();
    File.WriteAllBytes(Path.Combine(tempDir, loaded.OfflineGameExe), gameBytes);
    File.WriteAllText(Path.Combine(tempDir, loaded.NormalGameExe), "normal");
    File.WriteAllText(Path.Combine(tempDir, loaded.OfflineShopExe), "shop");
    File.WriteAllText(Path.Combine(tempDir, loaded.RegisterExe), "reg");
    File.WriteAllText(Path.Combine(tempDir, "Nage9-Offline-Shop.json"),
        JsonSerializer.Serialize(new { GatewayUrl = "https://192.168.1.13:8444", CertificateSha256 = fakePin, LocalPort = 17001, GameSha256 = gameSha }));

    var resPass = ClientIntegrity.VerifyLocalClient(tempDir, loaded);
    Check("VerifyLocalClient passes when all files & GameSha256 match", resPass.Passed);

    File.WriteAllText(Path.Combine(tempDir, loaded.OfflineGameExe), "tampered-binary");
    var resTampered = ClientIntegrity.VerifyLocalClient(tempDir, loaded);
    Check("VerifyLocalClient detects tampered OfflineGameExe SHA-256",
        !resTampered.Passed && resTampered.Messages.Any(m => m.Contains("SHA-256 ไม่ตรง")));

    // 6. ServerStatusSnapshot GameOnline requires both Login & Agent
    var snapBoth = new ServerStatusSnapshot(true, true, true, true, 12, DateTime.Now);
    var snapHalf = new ServerStatusSnapshot(true, false, true, true, 12, DateTime.Now);
    Check("ServerStatusSnapshot GameOnline requires both login and agent", snapBoth.GameOnline && !snapHalf.GameOnline);

    // 7. ApplyPatchFromManifestAsync returns clean local no-op when PatchManifestUrl empty
    var noOp = await ClientIntegrity.ApplyPatchFromManifestAsync(tempDir, new LauncherConfig { PatchManifestUrl = "" });
    Check("Empty PatchManifestUrl returns succeeded no-op", noOp.Succeeded && noOp.UpdatedFiles == 0);
}
finally
{
    if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true);
}

Console.WriteLine($"=== Launcher Unit Tests SUMMARY: {passed}/{total} PASS ===");
