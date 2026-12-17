using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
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

    // 8. Hardened LauncherConfig validation (extensions, args, HTTPS WebsiteUrl)
    CheckThrows<InvalidOperationException>("Reject non-.exe NormalGameExe", () =>
        new LauncherConfig { NormalGameExe = "evil.bat" }.Validate());
    CheckThrows<InvalidOperationException>("Reject non-.exe RegisterExe", () =>
        new LauncherConfig { RegisterExe = "evil.cmd" }.Validate());
    CheckThrows<InvalidOperationException>("Reject non-.txt/.md GuideFile", () =>
        new LauncherConfig { GuideFile = "guide.bat" }.Validate());
    new LauncherConfig { GuideFile = "README.md" }.Validate();
    Check("Accept .md GuideFile", true);
    CheckThrows<InvalidOperationException>("Reject shell chars in NormalGameArgs", () =>
        new LauncherConfig { NormalGameArgs = "1 0 & calc.exe" }.Validate());
    CheckThrows<InvalidOperationException>("Reject remote HTTP WebsiteUrl", () =>
        new LauncherConfig { WebsiteUrl = "http://example.com/member" }.Validate());
    new LauncherConfig { WebsiteUrl = "http://127.0.0.1:8080/member" }.Validate();
    Check("Accept loopback HTTP WebsiteUrl", true);

    // 9. Hardened SafeResolveRelativePath checks (ADS, device names, trailing dot/space, root, control chars)
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks NTFS ADS colon", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "file.txt:evil"));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks Windows reserved device CON", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "sub/CON.txt"));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks Windows reserved device NUL", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "NUL"));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks trailing dot", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "evil.exe."));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks trailing space", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "sub /file.txt"));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks root match '.'", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "."));
    CheckThrows<InvalidOperationException>("SafeResolveRelativePath blocks control char", () =>
        ClientIntegrity.SafeResolveRelativePath(tempDir, "bad\nname.txt"));

    // 10. Same-origin patch file URI enforcement
    var manifestUri = new Uri("https://192.168.1.13:8443/patch/manifest.json");
    var sameRel = ClientIntegrity.ResolveAndValidatePatchFileUri(manifestUri, "/patch/file.bin", "file.bin");
    Check("ResolveAndValidatePatchFileUri accepts same-origin relative URL",
        sameRel.AbsoluteUri == "https://192.168.1.13:8443/patch/file.bin");
    CheckThrows<InvalidOperationException>("ResolveAndValidatePatchFileUri blocks cross-origin HTTPS host", () =>
        ClientIntegrity.ResolveAndValidatePatchFileUri(manifestUri, "https://evil.example/file.bin", "file.bin"));
    CheckThrows<InvalidOperationException>("ResolveAndValidatePatchFileUri blocks different port", () =>
        ClientIntegrity.ResolveAndValidatePatchFileUri(manifestUri, "https://192.168.1.13:9443/file.bin", "file.bin"));

    // 11. Hardened TLS certificate pinning checks
    using (var rsa = RSA.Create(2048))
    {
        var req = new CertificateRequest("CN=localhost", rsa, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        var now = DateTimeOffset.UtcNow;
        using var cert = req.CreateSelfSigned(now.AddHours(-1), now.AddHours(2));
        var pin = Convert.ToHexString(cert.GetCertHash(HashAlgorithmName.SHA256)).ToLowerInvariant();
        Check("TLS pin accepts valid cert with chain-only error",
            ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.RemoteCertificateChainErrors, pin, now));
        Check("TLS pin rejects RemoteCertificateNameMismatch",
            !ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.RemoteCertificateNameMismatch, pin, now));
        Check("TLS pin rejects RemoteCertificateNotAvailable",
            !ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.RemoteCertificateNotAvailable, pin, now));
        Check("TLS pin rejects expired certificate",
            !ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.None, pin, now.AddDays(1)));
        Check("TLS pin rejects not-yet-valid certificate",
            !ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.None, pin, now.AddDays(-1)));
        Check("TLS rejects untrusted chain when unpinned",
            !ServerProbe.ValidateServerCertificate(cert, null, SslPolicyErrors.RemoteCertificateChainErrors, "", now));
    }
}
finally
{
    if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true);
}

Console.WriteLine($"=== Launcher Unit Tests SUMMARY: {passed}/{total} PASS ===");
