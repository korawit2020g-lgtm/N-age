using System.Diagnostics;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;

internal static partial class Program
{
    static readonly List<string> Checks = [];
    static Process? server;
    static ApiClient? api;
    static NageWeb.WebSettings? directSettings;
    [STAThread]
    static int Main(string[] args)
    {
        try
        {
            var root = Path.GetFullPath(args[0]);
            if(args.Contains("--signup-integration"))
            {
                WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
                var signupReport=RunSignupIntegration(root).GetAwaiter().GetResult();
                File.WriteAllText(Path.Combine(root,".staging/nage-register-https-qa.json"),JsonSerializer.Serialize(signupReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("Player signup HTTPS/SQL: PASS");return 0;
            }
            if(args.Contains("--world-ui"))
            {
                RunWorldUi(root);Console.WriteLine("World editor UI: PASS");return 0;
            }
            if(args.Contains("--world"))
            {
                WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
                var worldReport=RunWorld(root).GetAwaiter().GetResult();
                File.WriteAllText(Path.Combine(root,".staging/gm-world-qa.json"),JsonSerializer.Serialize(worldReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("World editor SQL/API: PASS");return 0;
            }
            if(args.Contains("--patch-tools"))
            {
                var patchReport=RunPatchTools(root);
                File.WriteAllText(Path.Combine(root,".staging/gm-patch-tools-qa.json"),JsonSerializer.Serialize(patchReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("Patch tools: PASS");return 0;
            }
            if(args.Contains("--patch-ui"))
            {
                var patchUiReport=RunPatchUi(root);
                File.WriteAllText(Path.Combine(root,".staging/gm-patch-ui-qa.json"),JsonSerializer.Serialize(patchUiReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("Patch builder UI: PASS");return 0;
            }
            if(args.Contains("--content-ui"))
            {
                RunContentUi(root);Console.WriteLine("Content editor UI: PASS");return 0;
            }
            if(args.Contains("--content"))
            {
                WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
                var contentReport=RunContent(root).GetAwaiter().GetResult();
                File.WriteAllText(Path.Combine(root,".staging/gm-content-qa.json"),JsonSerializer.Serialize(contentReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("Content editor SQL: PASS");return 0;
            }
            int pcProbeIndex=Array.IndexOf(args,"--probe-pc");
            if(pcProbeIndex>=0){ProbePcProfile(args[pcProbeIndex+1],Path.Combine(root,".staging/gm-pc-connection-check.json")).GetAwaiter().GetResult();return 0;}
            if(args.Contains("--thai-display")){WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);var thaiReport=RunThaiDisplay(root).GetAwaiter().GetResult();File.WriteAllText(Path.Combine(root,".staging/gm-thai-display-qa.json"),JsonSerializer.Serialize(thaiReport,new JsonSerializerOptions{WriteIndented=true}));Console.WriteLine("Thai display: PASS ("+Checks.Count+" checks)");return 0;}
            int exportIndex=Array.IndexOf(args,"--export-display-catalog");
            if(exportIndex>=0){ExportDisplayCatalog(args[exportIndex+1],Path.Combine(root,".staging/gm-display-catalog.json")).GetAwaiter().GetResult();return 0;}
            int probeIndex=Array.IndexOf(args,"--probe-config");
            if(probeIndex>=0){ProbeSavedConfig(args[probeIndex+1]).GetAwaiter().GetResult();return 0;}
            int prepareIndex=Array.IndexOf(args,"--prepare-schema");
            if(prepareIndex>=0){PrepareSavedSchema(args[prepareIndex+1]).GetAwaiter().GetResult();return 0;}
            if(args.Contains("--config-ui")) { Application.EnableVisualStyles(); ConfigStore.PathName=Path.Combine(root,".staging/gm-config-ui.json"); Application.Run(new ConfigurationForm(new ConnectionProfile {Host="127.0.0.1",Authentication="Windows",Encrypt=false})); return 0; }
            if(args.Contains("--sql-direct"))
            {
                var sqlReport=RunDirect(root).GetAwaiter().GetResult();
                File.WriteAllText(Path.Combine(root,"deliverables/Nage9-GMTool/reports/SQL-Direct-QA.json"),JsonSerializer.Serialize(sqlReport,new JsonSerializerOptions{WriteIndented=true}));
                Console.WriteLine("GMTool SQL Direct: PASS ("+Checks.Count+" checks)");
                if(args.Contains("--ui")){Application.EnableVisualStyles();Application.Run(new MainForm(api!));}
                return 0;
            }
            bool preview = args.Contains("--preview-only");
            var report = Run(root, preview).GetAwaiter().GetResult();
            if (!preview)
            {
                Directory.CreateDirectory(Path.Combine(root, "deliverables/Nage9-GMTool/reports"));
                File.WriteAllText(Path.Combine(root, "deliverables/Nage9-GMTool/reports/Integration-QA.json"), JsonSerializer.Serialize(report, new JsonSerializerOptions { WriteIndented = true }));
            }
            Console.WriteLine(preview ? "Isolated native UI preview ready" : "GMTool native HTTPS client: PASS (" + Checks.Count + " checks)");
            if (args.Contains("--ui"))
            {
                Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
                Form form;
                if(args.Contains("--inventory-edit")){var data=api!.Send("/api/admin/characters/900004/inventory").GetAwaiter().GetResult();form=new ItemSlotForm(api,900004,data,"inventory",data["areas"]![0]!["slots"]![0]!,false);}
                else form=args.Contains("--character")?new CharacterForm(api!,api!.Send("/api/admin/characters/900004").GetAwaiter().GetResult()):args.Contains("--inventory")?new InventoryForm(api!,900004):args.Contains("--skills")?new SkillsForm(api!,900004):new MainForm(api!);
                using(form)Application.Run(form);
            }
            return 0;
        }
        catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        finally { api?.Dispose(); if (server is { HasExited: false }) { server.Kill(); server.WaitForExit(); } server?.Dispose(); }
    }
    static void Check(bool pass, string name) { if (!pass) throw new Exception("FAIL: " + name); Checks.Add(name); }
    static async Task Denied(Func<Task> action, int status, string name)
    {
        try { await action(); throw new Exception("Unexpected allowed request: " + name); }
        catch (ApiException e) { Check(e.Status == status, name + (e.Status==status?"":$" (expected {status}, received {e.Status}: {e.Message})")); }
    }
    static async Task<object> Run(string root, bool preview)
    {
        var state = JsonNode.Parse(File.ReadAllText(Path.Combine(root, ".staging/web-qa-state.json")))!;
        string work = state["Work"]!.ToString(), config = Path.Combine(work, "tls-settings.json"), cer = Path.Combine(work, "qa-server.cer");
        var settings = JsonNode.Parse(File.ReadAllText(config))!;
        Check(settings["Testing"]!.GetValue<bool>() && settings["GameDatabase"]!.ToString().StartsWith("CodexWebTest_Game_") && settings["SqlServer"]!.ToString() == @".\SQLEXPRESS", "isolated test databases enforced");
        string exe = Path.Combine(root, "deliverables/Nage9-WebAdmin/app/Nage9WebAdmin.exe");
        string password = Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        var psi = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true };
        psi.ArgumentList.Add("--config"); psi.ArgumentList.Add(config); psi.ArgumentList.Add(preview?"--reset-admin":"--create-admin"); psi.ArgumentList.Add("--admin-name"); psi.ArgumentList.Add("qa_desktop"); psi.Environment["NAGEWEB_TEST_MODE"] = "1";
        using (var boot = Process.Start(psi)!)
        {
            await boot.StandardInput.WriteLineAsync(password); await boot.StandardInput.WriteLineAsync(password); boot.StandardInput.Close();
            await boot.WaitForExitAsync(); Check(boot.ExitCode == 0, "owner bootstrapped without command-line password");
        }
        psi = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
        psi.ArgumentList.Add("--config"); psi.ArgumentList.Add(config); psi.Environment["NAGEWEB_TEST_MODE"] = "1";
        server = Process.Start(psi)!; server.OutputDataReceived += (_, _) => { }; server.ErrorDataReceived += (_, _) => { }; server.BeginOutputReadLine(); server.BeginErrorReadLine();
        api = new ApiClient("https://localhost:18443", cer);
        bool ready = false;
        for (int i = 0; i < 40; i++) { try { await api.Send("/api/public/info"); ready = true; break; } catch (HttpRequestException) { await Task.Delay(250); } }
        Check(ready, "published backend accepts pinned native HTTPS client");
        if (preview)
        {
            await api.Login("qa_desktop", password);
            var fixture = await api.Send("/api/admin/characters/900004");
            await api.Send("/api/admin/characters/900004", "PATCH", new { group = "stats", editToken = fixture["editToken"]!.ToString(), values = new { Exp = "9007199254740993", Str = "345" }, reason = "Native UI isolated fixture preparation" });
            return new { preview = true };
        }
        using var cert = X509CertificateLoader.LoadCertificateFromFile(cer); var pin = SHA256.HashData(cert.RawData);
        Check(ApiClient.AcceptCertificate(cert, SslPolicyErrors.RemoteCertificateChainErrors, pin, DateTime.UtcNow), "explicit matching certificate pin permits self-signed chain");
        Check(!ApiClient.AcceptCertificate(cert, SslPolicyErrors.RemoteCertificateNameMismatch, pin, DateTime.UtcNow), "certificate pin never bypasses hostname validation");
        Check(!ApiClient.AcceptCertificate(cert, SslPolicyErrors.RemoteCertificateChainErrors, RandomNumberGenerator.GetBytes(32), DateTime.UtcNow), "different certificate pin rejected");
        Check(!ApiClient.AcceptCertificate(cert, SslPolicyErrors.RemoteCertificateChainErrors, pin, cert.NotAfter.ToUniversalTime().AddSeconds(1)), "expired pinned certificate rejected");
        using (var untrusted = new ApiClient("https://localhost:18443"))
        { bool blocked = false; try { await untrusted.Send("/api/public/info"); } catch (HttpRequestException) { blocked = true; } Check(blocked, "self-signed HTTPS rejected when no pin is selected"); }
        using (var wrongName = new ApiClient("https://127.0.0.1:18443", cer))
        { bool blocked = false; try { await wrongName.Send("/api/public/info"); } catch (HttpRequestException) { blocked = true; } Check(blocked, "real TLS handshake rejects hostname mismatch despite correct pin"); }
        foreach (string invalid in new[] { "http://140.99.98.145:8443", "https://user:pass@example.test", "https://example.test/admin", "https://example.test?x=1" })
        { bool blocked = false; try { ApiClient.ValidateServer(invalid); } catch (ArgumentException) { blocked = true; } Check(blocked, "unsafe endpoint rejected: " + invalid.Replace("user:pass@", "credentials@")); }
        await Denied(() => api.Send("/api/admin/characters"), 401, "anonymous native client cannot read characters");
        await api.Login("qa_desktop", password); Check(api.IsOwner && api.CanEdit && api.Testing, "native login exchanges CSRF and session cookies with owner role");
        Check((await api.Send("/api/admin/status"))["counts"] != null, "dashboard under restricted SQL principal");
        Check((await api.Send("/api/admin/accounts")).AsArray().Count > 0, "native account list reads backend");
        Check((await api.Send("/api/admin/characters?q=WebQA")).AsArray().Count == 1, "character search finds synthetic fixture only");
        var character = await api.Send("/api/admin/characters/900004");
        await api.Send("/api/admin/characters/900004", "PATCH", new { group = "stats", editToken = character["editToken"]!.ToString(), values = new { Exp = "9007199254740993", Str = "345" }, reason = "Native desktop QA exact scalar update" });
        var updated = await api.Send("/api/admin/characters/900004");
        Check(updated["Exp"]!.ToString() == "9007199254740993" && updated["Str"]!.GetValue<int>() == 345, "native client preserves bigint and writes targeted stats");
        await Denied(() => api.Send("/api/admin/characters/900004", "PATCH", new { group = "money", editToken = character["editToken"]!.ToString(), values = new { money = "1" }, reason = "Native desktop stale token must reject" }), 409, "stale character form cannot overwrite newer save");
        await api.Send("/api/admin/characters/900004", "PATCH", new { group = "money", editToken = updated["editToken"]!.ToString(), values = new { money = "54321" }, reason = "Native desktop wallet fixture update" });
        Check((await api.Send("/api/admin/characters/900004"))["money"]!.GetValue<int>() == 54321, "native wallet update commits");
        var gms = (await api.Send("/api/admin/gms")).AsArray();
        string gmName = "gm" + Guid.NewGuid().ToString("N")[..7];
        await api.Send("/api/admin/gms", "POST", new { login = gmName, password = "QAtool123", templateId = gms[0]!["mpropid"]!.GetValue<int>(), reason = "Native desktop template GM creation" });
        var gm = (await api.Send("/api/admin/gms")).AsArray().Single(r => r?["mlogin_id"]?.ToString() == gmName)!;
        Check(gm["mpropid"]!.GetValue<int>() < 100000 && gm["mlogin_pw"] == null, "native GM creation copies template without returning passwords");
        await api.Send("/api/admin/gms/" + gm["mpropid"], "PATCH", new { login = gmName, password = "QAnew123", templateId = 0, editToken = gm["editToken"]!.ToString(), reason = "Native desktop GM password reset" });
        gm = (await api.Send("/api/admin/gms")).AsArray().Single(r => r?["mlogin_id"]?.ToString() == gmName)!;
        await api.Send("/api/admin/gms/" + gm["mpropid"], "DELETE", new { login = gmName, templateId = 0, editToken = gm["editToken"]!.ToString(), reason = "Native desktop remove fixture GM" });
        Check(!(await api.Send("/api/admin/gms")).AsArray().Any(r => r?["mlogin_id"]?.ToString() == gmName), "native GM reset/delete use CSRF-protected API");
        string viewerPw = Convert.ToHexString(RandomNumberGenerator.GetBytes(20));
        await api.Send("/api/admin/users", "POST", new { userName = "qa_toolviewer", password = viewerPw, role = "viewer", enabled = true, reason = "Native viewer permissions test" });
        using (var viewer = new ApiClient("https://localhost:18443", cer))
        {
            await viewer.Login("qa_toolviewer", viewerPw); Check(!viewer.CanEdit && !viewer.IsOwner, "native viewer UI capability flags are read-only");
            await Denied(() => viewer.Send("/api/admin/gms"), 403, "server blocks GM read for viewer");
            await Denied(() => viewer.Send("/api/admin/characters/900004", "PATCH", new { group = "money", editToken = updated["editToken"]!.ToString(), values = new { money = "1" }, reason = "Native viewer forbidden write" }), 403, "server blocks viewer character write regardless of client flags");
            await viewer.Logout(); await Denied(() => viewer.Send("/api/admin/me"), 401, "logout revokes native client session");
        }
        var audit = (await api.Send("/api/admin/audit")).AsArray();
        Check(audit.Any(r => r?["Action"]?.ToString() == "character.stats") && !audit.ToJsonString().Contains("QAnew123") && !audit.ToJsonString().Contains(viewerPw), "audit includes native edits without credential values");
        await PackedTests(root,cer,viewerPw);
        return new { status = "PASS", checks = Checks, total = Checks.Count, nativeClientUsesProductionApiClient = true, certificateTrustedRootModified = false, sourceGameDatabasesTouched = false, productionInstalled = false, liveSql2014Tested = false };
    }
}
