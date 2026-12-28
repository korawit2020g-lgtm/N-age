using System.Diagnostics;
using System.Net;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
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
    File.WriteAllText(Path.Combine(tempDir, "ijl11.dll"), "dll");
    File.WriteAllText(Path.Combine(tempDir, "Nage9-Offline-Shop.json"),
        JsonSerializer.Serialize(new { GatewayUrl = "https://192.168.1.13:8444", CertificateSha256 = fakePin, LocalPort = 17001, GameSha256 = gameSha }));

    var resPass = ClientIntegrity.VerifyLocalClient(tempDir, loaded);
    Check("VerifyLocalClient passes when all files & GameSha256 match", resPass.Passed);

    // 5b. Embedded config & zero-.json verification
    var emb = LauncherConfig.LoadEmbedded();
    emb.Validate();
    Check("LoadEmbedded validates with ServerHost and CertificateSha256",
        !string.IsNullOrWhiteSpace(emb.ServerHost) && emb.CertificateSha256.Length == 64 && emb.WebUrl.StartsWith("https://"));
    var zeroJsonDir = Path.Combine(tempDir, "zero-json");
    Directory.CreateDirectory(zeroJsonDir);
    File.WriteAllBytes(Path.Combine(zeroJsonDir, emb.OfflineGameExe), gameBytes);
    File.WriteAllText(Path.Combine(zeroJsonDir, emb.NormalGameExe), "normal");
    File.WriteAllText(Path.Combine(zeroJsonDir, emb.OfflineShopExe), "shop");
    File.WriteAllText(Path.Combine(zeroJsonDir, emb.RegisterExe), "reg");
    File.WriteAllText(Path.Combine(zeroJsonDir, "ijl11.dll"), "dll");
    var embWithHash = new LauncherConfig
    {
        ServerHost = emb.ServerHost,
        CertificateSha256 = emb.CertificateSha256,
        OfflineGameSha256 = gameSha
    };
    var resZeroJson = ClientIntegrity.VerifyLocalClient(zeroJsonDir, embWithHash);
    Check("VerifyLocalClient passes with zero .json files and matching embedded OfflineGameSha256", resZeroJson.Passed);
    File.WriteAllText(Path.Combine(zeroJsonDir, emb.OfflineGameExe), "tampered-zero-json");
    var resZeroJsonTampered = ClientIntegrity.VerifyLocalClient(zeroJsonDir, embWithHash);
    Check("VerifyLocalClient fails with zero .json files when OfflineGameExe tampered", !resZeroJsonTampered.Passed);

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

    // 12. ECDSA P-256 PatchSigningPublicKey validation & manifest signature verification (companion .sig & inline)
    using (var p256 = ECDsa.Create(ECCurve.NamedCurves.nistP256))
    using (var p256Other = ECDsa.Create(ECCurve.NamedCurves.nistP256))
    using (var p384 = ECDsa.Create(ECCurve.NamedCurves.nistP384))
    using (var rsaKey = RSA.Create(2048))
    {
        var pubSpkiB64 = Convert.ToBase64String(p256.ExportSubjectPublicKeyInfo());
        var otherPubSpkiB64 = Convert.ToBase64String(p256Other.ExportSubjectPublicKeyInfo());
        var pubPem = "-----BEGIN PUBLIC KEY-----\n" + pubSpkiB64 + "\n-----END PUBLIC KEY-----";

        new LauncherConfig { PatchSigningPublicKey = pubSpkiB64 }.Validate();
        Check("LauncherConfig accepts valid ECDSA P-256 SPKI Base64", true);
        new LauncherConfig { PatchSigningPublicKey = pubPem }.Validate();
        Check("LauncherConfig accepts valid ECDSA P-256 SPKI PEM", true);

        CheckThrows<InvalidOperationException>("LauncherConfig rejects invalid Base64 PatchSigningPublicKey", () =>
            new LauncherConfig { PatchSigningPublicKey = "not-base64!!!" }.Validate());
        CheckThrows<InvalidOperationException>("LauncherConfig rejects P-384 key as PatchSigningPublicKey", () =>
            new LauncherConfig { PatchSigningPublicKey = Convert.ToBase64String(p384.ExportSubjectPublicKeyInfo()) }.Validate());
        CheckThrows<InvalidOperationException>("LauncherConfig rejects RSA key as PatchSigningPublicKey", () =>
            new LauncherConfig { PatchSigningPublicKey = Convert.ToBase64String(rsaKey.ExportSubjectPublicKeyInfo()) }.Validate());

        // Companion .sig URL derivation
        var sigUri = ClientIntegrity.GetManifestSignatureUri(new Uri("https://192.168.1.13:8443/patch/manifest.json"));
        Check("GetManifestSignatureUri derives manifest.sig on same origin",
            sigUri.AbsoluteUri == "https://192.168.1.13:8443/patch/manifest.sig");

        // Verify DER & IEEE P1363 signatures over raw manifest bytes
        var rawManifestBytes = Encoding.UTF8.GetBytes("{\"version\":\"2.5.0\",\"files\":[]}");
        var derSig = p256.SignData(rawManifestBytes, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence);
        var p1363Sig = p256.SignData(rawManifestBytes, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
        Check("VerifyManifestSignature accepts Base64 DER signature",
            ClientIntegrity.VerifyManifestSignatureBytesOrBase64(rawManifestBytes, Encoding.UTF8.GetBytes(Convert.ToBase64String(derSig)), pubSpkiB64));
        Check("VerifyManifestSignature accepts Base64 IEEE P1363 signature",
            ClientIntegrity.VerifyManifestSignatureBytesOrBase64(rawManifestBytes, Encoding.UTF8.GetBytes(Convert.ToBase64String(p1363Sig)), pubSpkiB64));
        Check("VerifyManifestSignature accepts raw binary DER signature",
            ClientIntegrity.VerifyManifestSignatureBytesOrBase64(rawManifestBytes, derSig, pubSpkiB64));

        var tamperedManifestBytes = Encoding.UTF8.GetBytes("{\"version\":\"2.5.1\",\"files\":[]}");
        Check("VerifyManifestSignature rejects tampered manifest bytes",
            !ClientIntegrity.VerifyManifestSignatureBytesOrBase64(tamperedManifestBytes, Encoding.UTF8.GetBytes(Convert.ToBase64String(derSig)), pubSpkiB64));
        Check("VerifyManifestSignature rejects signature from wrong P-256 key",
            !ClientIntegrity.VerifyManifestSignatureBytesOrBase64(rawManifestBytes, Encoding.UTF8.GetBytes(Convert.ToBase64String(derSig)), otherPubSpkiB64));

        // End-to-end ApplyPatchWithHttpClientAsync signed manifest flow
        var patchDir = Path.Combine(tempDir, "patch-e2e");
        Directory.CreateDirectory(patchDir);
        var payloadBytes = "verified-normal-game-binary-v250"u8.ToArray();
        var payloadSha = Convert.ToHexString(SHA256.HashData(payloadBytes)).ToLowerInvariant();
        var ijlPayloadBytes = "verified-ijl11-dll-v250"u8.ToArray();
        var ijlPayloadSha = Convert.ToHexString(SHA256.HashData(ijlPayloadBytes)).ToLowerInvariant();

        var manifestObj = new PatchManifest
        {
            Version = "2.5.0",
            Files =
            [
                new PatchFileEntry { Path = "N-Age-Play.normal-192.exe", Url = "/patch/N-Age-Play.normal-192.exe", Sha256 = payloadSha, Size = payloadBytes.Length },
                new PatchFileEntry { Path = "ijl11.dll", Url = "/patch/ijl11.dll", Sha256 = ijlPayloadSha, Size = ijlPayloadBytes.Length }
            ]
        };
        var manifestJsonBytes = JsonSerializer.SerializeToUtf8Bytes(manifestObj);
        var validSigB64 = Encoding.UTF8.GetBytes(Convert.ToBase64String(
            p256.SignData(manifestJsonBytes, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence)));

        var e2eManifestUri = new Uri("https://192.168.1.13:8443/patch/manifest.json");
        var signedCfg = new LauncherConfig
        {
            PatchManifestUrl = e2eManifestUri.AbsoluteUri,
            PatchSigningPublicKey = pubSpkiB64
        };
        signedCfg.Validate();

        // Fail-closed when manifest.sig is missing (404) and no inline signature exists
        using (var httpNoSig = new HttpClient(new MockPatchHandler(new Dictionary<string, (HttpStatusCode, byte[])>
        {
            ["/patch/manifest.json"] = (HttpStatusCode.OK, manifestJsonBytes),
            ["/patch/manifest.sig"] = (HttpStatusCode.NotFound, [])
        })))
        {
            bool rejectedMissing = false;
            try { await ClientIntegrity.ApplyPatchWithHttpClientAsync(patchDir, signedCfg, httpNoSig, e2eManifestUri); }
            catch (InvalidOperationException) { rejectedMissing = true; }
            Check("Signed manifest fails closed when manifest.sig is missing", rejectedMissing);
        }

        // Fail-closed when manifest.sig is invalid
        using (var httpBadSig = new HttpClient(new MockPatchHandler(new Dictionary<string, (HttpStatusCode, byte[])>
        {
            ["/patch/manifest.json"] = (HttpStatusCode.OK, manifestJsonBytes),
            ["/patch/manifest.sig"] = (HttpStatusCode.OK, Encoding.UTF8.GetBytes(Convert.ToBase64String(new byte[64])))
        })))
        {
            bool rejectedInvalid = false;
            try { await ClientIntegrity.ApplyPatchWithHttpClientAsync(patchDir, signedCfg, httpBadSig, e2eManifestUri); }
            catch (InvalidOperationException) { rejectedInvalid = true; }
            Check("Signed manifest fails closed when manifest.sig is invalid", rejectedInvalid);
        }

        // Succeeds with valid manifest.sig, downloads files, and returns VerifiedFileHashes
        PatchRunResult signedResult;
        using (var httpValid = new HttpClient(new MockPatchHandler(new Dictionary<string, (HttpStatusCode, byte[])>
        {
            ["/patch/manifest.json"] = (HttpStatusCode.OK, manifestJsonBytes),
            ["/patch/manifest.sig"] = (HttpStatusCode.OK, validSigB64),
            ["/patch/N-Age-Play.normal-192.exe"] = (HttpStatusCode.OK, payloadBytes),
            ["/patch/ijl11.dll"] = (HttpStatusCode.OK, ijlPayloadBytes)
        })))
        {
            signedResult = await ClientIntegrity.ApplyPatchWithHttpClientAsync(patchDir, signedCfg, httpValid, e2eManifestUri);
        }
        Check("Valid signed manifest applies updates and returns VerifiedFileHashes",
            signedResult.Succeeded && signedResult.UpdatedFiles == 2 &&
            signedResult.VerifiedFileHashes is not null &&
            signedResult.VerifiedFileHashes["N-Age-Play.normal-192.exe"] == payloadSha &&
            signedResult.VerifiedFileHashes["ijl11.dll"] == ijlPayloadSha);

        // Inline signature succeeds when manifest.sig returns 404
        var inlineManifest = new PatchManifest
        {
            Version = "2.5.0-inline",
            Files = manifestObj.Files
        };
        inlineManifest.Signature = Convert.ToBase64String(
            p256.SignData(ClientIntegrity.BuildCanonicalManifestPayload(inlineManifest), HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation));
        var inlineBytes = JsonSerializer.SerializeToUtf8Bytes(inlineManifest);
        using (var httpInline = new HttpClient(new MockPatchHandler(new Dictionary<string, (HttpStatusCode, byte[])>
        {
            ["/patch/manifest.json"] = (HttpStatusCode.OK, inlineBytes),
            ["/patch/manifest.sig"] = (HttpStatusCode.NotFound, [])
        })))
        {
            var inlineRes = await ClientIntegrity.ApplyPatchWithHttpClientAsync(patchDir, signedCfg, httpInline, e2eManifestUri);
            Check("Valid inline signature succeeds when manifest.sig is absent", inlineRes.Succeeded && inlineRes.UpdatedFiles == 0);
        }

        // 13. Config tampering & download DoS guards (protected JSON configs, >2000 files, duplicate normalized paths)
        foreach (var protectedFile in new[] { "Nage9-Launcher.json", "NAGE9-LAUNCHER.JSON", "Nage9-Offline-Shop.json", "Nage9-Register.json" })
        {
            var badCfgManifest = new PatchManifest
            {
                Files = [new PatchFileEntry { Path = protectedFile, Url = "/patch/x", Sha256 = payloadSha }]
            };
            CheckThrows<InvalidOperationException>($"Reject patch overwriting protected config {protectedFile}", () =>
                ClientIntegrity.ValidateManifestEntries(patchDir, e2eManifestUri, badCfgManifest));
        }

        var tooManyManifest = new PatchManifest();
        for (int i = 0; i <= ClientIntegrity.MaxManifestFiles; i++)
        {
            tooManyManifest.Files.Add(new PatchFileEntry { Path = $"f{i}.bin", Url = $"/patch/f{i}.bin", Sha256 = payloadSha });
        }
        CheckThrows<InvalidOperationException>("Reject manifest exceeding 2000 files cap", () =>
            ClientIntegrity.ValidateManifestEntries(patchDir, e2eManifestUri, tooManyManifest));

        var dupManifest = new PatchManifest
        {
            Files =
            [
                new PatchFileEntry { Path = "sub/asset.dat", Url = "/patch/a", Sha256 = payloadSha },
                new PatchFileEntry { Path = "sub\\ASSET.DAT", Url = "/patch/b", Sha256 = payloadSha }
            ]
        };
        CheckThrows<InvalidOperationException>("Reject duplicate normalized paths in manifest", () =>
            ClientIntegrity.ValidateManifestEntries(patchDir, e2eManifestUri, dupManifest));

        // 14. Pre-launch fail-closed integrity verification & FileShare.Read locks & reparse-point guards
        using (var locks = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(patchDir, signedCfg, signedResult.VerifiedFileHashes, lastPatchFailed: false))
        {
            Check("OpenAndVerifyNormalGameForLaunch passes and holds locks on NormalGameExe and ijl11.dll",
                locks.Ijl11Lock is not null);
            bool gameWriteBlocked = false;
            try { using var w = new FileStream(Path.Combine(patchDir, "N-Age-Play.normal-192.exe"), FileMode.Open, FileAccess.Write, FileShare.ReadWrite); }
            catch (IOException) { gameWriteBlocked = true; }
            bool dllWriteBlocked = false;
            try { using var w = new FileStream(Path.Combine(patchDir, "ijl11.dll"), FileMode.Open, FileAccess.Write, FileShare.ReadWrite); }
            catch (IOException) { dllWriteBlocked = true; }
            Check("Pre-launch FileShare.Read locks prevent TOCTOU swaps on game EXE and ijl11.dll", gameWriteBlocked && dllWriteBlocked);
        }

        // Fail closed when last patch attempt failed while PatchManifestUrl is configured
        CheckThrows<InvalidOperationException>("Pre-launch blocks normal game when last patch failed", () =>
        {
            using var _ = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(patchDir, signedCfg, signedResult.VerifiedFileHashes, lastPatchFailed: true);
        });

        // Tampered ijl11.dll blocks launch with Thai re-patch error
        File.WriteAllText(Path.Combine(patchDir, "ijl11.dll"), "tampered-dll-bytes");
        CheckThrows<InvalidOperationException>("Pre-launch blocks tampered ijl11.dll against verified manifest", () =>
        {
            using var _ = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(patchDir, signedCfg, signedResult.VerifiedFileHashes, lastPatchFailed: false);
        });
        File.WriteAllBytes(Path.Combine(patchDir, "ijl11.dll"), ijlPayloadBytes);

        // Tampered NormalGameExe blocks launch with Thai re-patch error
        File.WriteAllText(Path.Combine(patchDir, "N-Age-Play.normal-192.exe"), "tampered-exe-bytes");
        CheckThrows<InvalidOperationException>("Pre-launch blocks tampered NormalGameExe against verified manifest", () =>
        {
            using var _ = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(patchDir, signedCfg, signedResult.VerifiedFileHashes, lastPatchFailed: false);
        });
        File.WriteAllBytes(Path.Combine(patchDir, "N-Age-Play.normal-192.exe"), payloadBytes);

        // Missing ijl11.dll listed in verified manifest blocks launch
        File.Delete(Path.Combine(patchDir, "ijl11.dll"));
        CheckThrows<InvalidOperationException>("Pre-launch blocks missing ijl11.dll listed in verified manifest", () =>
        {
            using var _ = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(patchDir, signedCfg, signedResult.VerifiedFileHashes, lastPatchFailed: false);
        });
        File.WriteAllBytes(Path.Combine(patchDir, "ijl11.dll"), ijlPayloadBytes);

        // Reparse point (directory junction) on launch baseDir or launched EXEs is rejected
        var junctionDir = Path.Combine(tempDir, "junc-launch");
        var mk = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{junctionDir}\" \"{patchDir}\"")
        { CreateNoWindow = true, UseShellExecute = false });
        mk!.WaitForExit();
        Check("Test launch directory junction created", mk.ExitCode == 0 && (File.GetAttributes(junctionDir) & FileAttributes.ReparsePoint) != 0);
        try
        {
            CheckThrows<InvalidOperationException>("ResolveSafeLaunchExecutable rejects reparse point on NormalGameExe", () =>
                ClientIntegrity.ResolveSafeLaunchExecutable(junctionDir, signedCfg.NormalGameExe, nameof(signedCfg.NormalGameExe)));
            CheckThrows<InvalidOperationException>("ResolveSafeLaunchExecutable rejects reparse point on OfflineShopExe", () =>
                ClientIntegrity.ResolveSafeLaunchExecutable(junctionDir, signedCfg.OfflineShopExe, nameof(signedCfg.OfflineShopExe)));
            CheckThrows<InvalidOperationException>("ResolveSafeLaunchExecutable rejects reparse point on RegisterExe", () =>
                ClientIntegrity.ResolveSafeLaunchExecutable(junctionDir, signedCfg.RegisterExe, nameof(signedCfg.RegisterExe)));
        }
        finally
        {
            if (Directory.Exists(junctionDir)) Directory.Delete(junctionDir);
        }
    }

    // 15. M3 NDSettings (GameSettingsIni): round-trip, clamping, reparse-point rejection, zero-.json, CLI args
    var embProd = LauncherConfig.LoadEmbedded();
    Check("LoadEmbedded preserves production host and certificate SHA-256 pin",
        embProd.ServerHost == "140.99.98.179" &&
        embProd.CertificateSha256 == "7a62befb7096f8145a5fe279f0ec3cfabcb8271e55c867beeb750cb51e476f29");
    Check("LoadEmbedded clears browser WebsiteUrl and points notice to in-game SHOP (F10)",
        string.IsNullOrEmpty(embProd.WebsiteUrl) &&
        !embProd.Announcement.Contains("เว็บมอลล์") &&
        embProd.Announcement.Contains("SHOP (F10)"));

    var iniDir = Path.Combine(tempDir, "ini-settings");
    Directory.CreateDirectory(iniDir);

    // Defaults when nage.ini does not exist
    var iniDefaults = GameSettingsIni.Load(iniDir);
    Check("GameSettingsIni.Load returns sane defaults when nage.ini absent",
        iniDefaults.Resolution == "1280x720" &&
        iniDefaults.WindowMode == GameSettings.ModeWindowed &&
        iniDefaults.Sound && iniDefaults.Music && iniDefaults.Vsync &&
        Directory.GetFiles(iniDir, "*.json", SearchOption.AllDirectories).Length == 0);

    // Round-trip all allowed resolutions & window modes & audio/vsync flags
    foreach (var res in GameSettingsIni.AllowedResolutions)
    {
        var saved = new GameSettings
        {
            Resolution = res,
            WindowMode = GameSettings.ModeBorderless,
            Sound = false,
            Music = false,
            Vsync = false
        };
        GameSettingsIni.Save(iniDir, saved);
        var reloaded = GameSettingsIni.Load(iniDir);
        Check($"GameSettingsIni round-trip succeeds for {res}",
            reloaded.Resolution == res &&
            reloaded.WindowMode == GameSettings.ModeBorderless &&
            !reloaded.Sound && !reloaded.Music && !reloaded.Vsync);
    }

    // Zero-.json assertion and no UTF-8 BOM in nage.ini
    var iniPath = Path.Combine(iniDir, GameSettingsIni.IniFileName);
    var iniRawBytes = File.ReadAllBytes(iniPath);
    var hasBom = iniRawBytes.Length >= 3 && iniRawBytes[0] == 0xEF && iniRawBytes[1] == 0xBB && iniRawBytes[2] == 0xBF;
    Check("GameSettingsIni writes nage.ini without BOM and creates zero .json files",
        File.Exists(iniPath) && !hasBom &&
        Directory.GetFiles(iniDir, "*.json", SearchOption.AllDirectories).Length == 0);

    // Preserves unrelated INI sections
    File.WriteAllText(iniPath, "[other]\nfoo=bar\n\n[nage]\nresolution=1920x1080\nwindow_mode=0\nsound=1\nmusic=0\nvsync=1\n");
    var loadedPreserved = GameSettingsIni.Load(iniDir);
    loadedPreserved.WindowMode = GameSettings.ModeWindowed;
    GameSettingsIni.Save(iniDir, loadedPreserved);
    var iniTextAfterSave = File.ReadAllText(iniPath);
    Check("GameSettingsIni preserves unrelated INI sections across Save",
        iniTextAfterSave.Contains("[other]") && iniTextAfterSave.Contains("foo=bar") &&
        GameSettingsIni.Load(iniDir).WindowMode == GameSettings.ModeWindowed);

    // Clamping invalid resolution and invalid window_mode
    File.WriteAllText(iniPath, "[nage]\nresolution=800x600\nwindow_mode=99\nsound=invalid\nmusic=0\nvsync=0\n");
    var clamped = GameSettingsIni.Load(iniDir);
    Check("GameSettingsIni clamps invalid resolution and window_mode",
        clamped.Resolution == "1280x720" &&
        clamped.WindowMode == GameSettings.ModeWindowed &&
        clamped.Sound && !clamped.Music && !clamped.Vsync);

    var savedInvalid = new GameSettings { Resolution = "3840x2160", WindowMode = -5 };
    GameSettingsIni.Save(iniDir, savedInvalid);
    var clampedAfterSave = GameSettingsIni.Load(iniDir);
    Check("GameSettingsIni.Save clamps invalid resolution and negative window_mode",
        clampedAfterSave.Resolution == "1280x720" &&
        clampedAfterSave.WindowMode == GameSettings.ModeWindowed);

    // CLI args selection ("1 0" for Fullscreen, Windowed, and Borderless so ijl11.dll stretches cleanly)
    GameSettingsIni.Save(iniDir, new GameSettings { Resolution = "1920x1080", WindowMode = GameSettings.ModeFullscreen });
    var argsFullscreen = GameSettingsIni.ResolveNormalGameArgs(iniDir);
    GameSettingsIni.Save(iniDir, new GameSettings { Resolution = "1600x900", WindowMode = GameSettings.ModeWindowed });
    var argsWindowed = GameSettingsIni.ResolveNormalGameArgs(iniDir);
    GameSettingsIni.Save(iniDir, new GameSettings { Resolution = "1366x768", WindowMode = GameSettings.ModeBorderless });
    var argsBorderless = GameSettingsIni.ResolveNormalGameArgs(iniDir);
    Check("CLI args selection returns '1 0' for Fullscreen, Windowed, and Borderless",
        argsFullscreen == "1 0" &&
        argsWindowed == "1 0" &&
        argsBorderless == "1 0" &&
        LauncherConfig.NormalGameArgsPattern.IsMatch(argsFullscreen) &&
        LauncherConfig.NormalGameArgsPattern.IsMatch(argsWindowed) &&
        LauncherConfig.NormalGameArgsPattern.IsMatch(argsBorderless));

    // Reparse-point rejection for GameSettingsIni.Load and Save
    var iniJunctionDir = Path.Combine(tempDir, "junc-ini");
    var mkIniJunc = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{iniJunctionDir}\" \"{iniDir}\"")
    { CreateNoWindow = true, UseShellExecute = false });
    mkIniJunc!.WaitForExit();
    Check("Test INI directory junction created", mkIniJunc.ExitCode == 0 && (File.GetAttributes(iniJunctionDir) & FileAttributes.ReparsePoint) != 0);
    try
    {
        CheckThrows<InvalidOperationException>("GameSettingsIni.Load rejects reparse point directory", () =>
            GameSettingsIni.Load(iniJunctionDir));
        CheckThrows<InvalidOperationException>("GameSettingsIni.Save rejects reparse point directory", () =>
            GameSettingsIni.Save(iniJunctionDir, new GameSettings()));
    }
    finally
    {
        if (Directory.Exists(iniJunctionDir)) Directory.Delete(iniJunctionDir);
    }

    // Language round-trip & normalization tests
    Check("GameSettingsIni.Load default language is 'th'", iniDefaults.Language == "th");
    foreach (var lang in new[] { "th", "en", "zh" })
    {
        var sLang = new GameSettings { Language = lang };
        GameSettingsIni.Save(iniDir, sLang);
        Check($"GameSettingsIni round-trip succeeds for language={lang}",
            GameSettingsIni.Load(iniDir).Language == lang);
    }
    File.WriteAllText(iniPath, "[nage]\nresolution=1280x720\nwindow_mode=1\nsound=1\nmusic=1\nvsync=1\nlanguage=CN\n");
    Check("GameSettingsIni maps language=CN to 'zh'", GameSettingsIni.Load(iniDir).Language == "zh");
    File.WriteAllText(iniPath, "[nage]\nresolution=1280x720\nwindow_mode=1\nsound=1\nmusic=1\nvsync=1\nlanguage=jp\n");
    Check("GameSettingsIni clamps unknown language to 'th'", GameSettingsIni.Load(iniDir).Language == "th");

    // Final zero-.json check on iniDir
    Check("Zero .json files created in iniDir after all GameSettingsIni operations",
        Directory.GetFiles(iniDir, "*.json", SearchOption.AllDirectories).Length == 0);
}
finally
{
    if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true);
}

Console.WriteLine($"=== Launcher Unit Tests SUMMARY: {passed}/{total} PASS ===");

sealed class MockPatchHandler(Dictionary<string, (HttpStatusCode Status, byte[] Body)> routes) : HttpMessageHandler
{
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        var path = request.RequestUri!.AbsolutePath;
        if (!routes.TryGetValue(path, out var entry))
        {
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound));
        }
        var resp = new HttpResponseMessage(entry.Status)
        {
            Content = new ByteArrayContent(entry.Body)
        };
        return Task.FromResult(resp);
    }
}
