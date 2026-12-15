using System.Data;
using System.Data.SqlClient;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;
using NageWeb;

internal static partial class Program
{
    static async Task<object> RunSignupIntegration(string root)
    {
        int first = Checks.Count;
        bool newlineLoginRejected = false, newlinePasswordRejected = false;
        try { Db.GameLogin("abc\n"); } catch (ApiError e) { newlineLoginRejected = e.Status == 400; }
        try { Db.GamePassword("Ab12!x\n"); } catch (ApiError e) { newlinePasswordRejected = e.Status == 400; }
        Check(newlineLoginRejected, "backend ASCII login validation rejects a trailing newline");
        Check(newlinePasswordRejected, "backend ASCII password validation rejects a trailing newline");
        Db.GameLogin("abc"); Db.GameLogin(new string('A', 15));
        Check(true, "backend ASCII login validation retains valid 3/15-character boundaries");
        Db.GamePassword("Ab12!x"); Db.GamePassword(new string('Z', 15));
        Check(true, "backend ASCII password validation retains valid 6/15-character boundaries");
        string tag = Guid.NewGuid().ToString("N");
        // These names satisfy the same strict local-only fixture guards used by
        // ContentOpen/CreateTable. Every name is new and is recorded before cleanup.
        string game = "CodexWebTest_Game_Content_" + tag;
        string member = "CodexWebTest_Member_Content_" + tag;
        string admin = "CodexWebTest_Admin_Content_" + tag;
        string work = Path.Combine(root, ".staging/signup-https-" + tag);
        Directory.CreateDirectory(work);
        string catalog = Path.Combine(root, "deliverables/Nage9-SQL-Admin-Catalog");
        string modulesPath = Path.Combine(catalog, "NageMember/modules.json");
        string[] sourceFiles = [Path.Combine(catalog, "NAGE/columns.json"), Path.Combine(catalog, "NageMember/columns.json"), modulesPath];
        var hashes = sourceFiles.ToDictionary(x => x, x => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(x))));
        var created = new List<string>();
        X509Certificate2? certificate = null;
        Process? backend = null;
        Task<string>? stdout = null, stderr = null;
        string oldMode = Environment.GetEnvironmentVariable("NAGEWEB_TEST_MODE") ?? "";
        bool storeAdded = false, storeRemoved = false, privateKeyDeleted = false;
        string? certThumbprint = null;
        string testLogin = "qa" + tag[..10];
        string helperOutput = "";
        DateTime expiration = default;
        try
        {
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE", "1");
            foreach (string name in new[] { game, member, admin })
            {
                ContentFixtureName(name, tag);
                using var c = await ContentOpen("master");
                using var absent = Db.Cmd(c, "SELECT DB_ID(@name)", null, Db.P("@name", name, SqlDbType.NVarChar, 128));
                Check(await absent.ExecuteScalarAsync() is null or DBNull, "signup fixture database name is new and GUID-scoped");
                using var q = Db.Cmd(c, "CREATE DATABASE " + ContentQuote(name)); await q.ExecuteNonQueryAsync(); created.Add(name);
            }
            foreach (string table in new[] { "CharInfo", "manage" })
                await SignupCreateTable(game, table, ContentCatalogColumns(catalog, "NAGE", table));
            foreach (string table in new[] { "chr_log_info", "chr_log_info_plus", "LoginTable" })
                await SignupCreateTable(member, table, ContentCatalogColumns(catalog, "NageMember", table));
            await ContentExec(admin, File.ReadAllText(Path.Combine(root, "web-admin/sql/AdminSchema.sql")));
            var modules = JsonNode.Parse(File.ReadAllText(modulesPath))!.AsArray();
            foreach (string name in new[] { "sp_member_regist", "sp_member_regist2" })
            {
                var module = modules.Single(x => x!["schema"]!.ToString() == "dbo" && x["name"]!.ToString() == name)!;
                string definition = module["definition"]!.ToString();
                Check(definition.StartsWith("CREATE PROCEDURE " + name + "\r\n", StringComparison.OrdinalIgnoreCase) &&
                    !definition.Contains("USE ", StringComparison.OrdinalIgnoreCase) && !definition.Contains("NageMember.", StringComparison.OrdinalIgnoreCase),
                    "signup installs exact catalog procedure only within its fresh member database: " + name);
                await ContentExec(member, definition);
            }
            using (var c = await ContentOpen(admin))
            using (var q = Db.Cmd(c, "SELECT COUNT(*) FROM dbo.AdminUsers"))
                Check(Convert.ToInt32(await q.ExecuteScalarAsync()) == 0, "public signup fixture has no administrator account");
            using var rsa = RSA.Create(2048);
            var request = new CertificateRequest("CN=localhost, OU=NageSignupQA-" + tag, rsa, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
            request.CertificateExtensions.Add(new X509BasicConstraintsExtension(false, false, 0, true));
            request.CertificateExtensions.Add(new X509KeyUsageExtension(X509KeyUsageFlags.DigitalSignature | X509KeyUsageFlags.KeyEncipherment, true));
            request.CertificateExtensions.Add(new X509EnhancedKeyUsageExtension(new OidCollection { new("1.3.6.1.5.5.7.3.1") }, true));
            var san = new SubjectAlternativeNameBuilder(); san.AddDnsName("localhost"); san.AddIpAddress(IPAddress.Loopback); request.CertificateExtensions.Add(san.Build());
            using (var temporary = request.CreateSelfSigned(DateTimeOffset.UtcNow.AddMinutes(-5), DateTimeOffset.UtcNow.AddHours(1)))
                certificate = X509CertificateLoader.LoadPkcs12(temporary.Export(X509ContentType.Pfx), null,
                    X509KeyStorageFlags.UserKeySet | X509KeyStorageFlags.PersistKeySet | X509KeyStorageFlags.Exportable);
            certThumbprint = certificate.Thumbprint;
            using (var store = new X509Store(StoreName.My, StoreLocation.CurrentUser))
            { store.Open(OpenFlags.ReadWrite); Check(store.Certificates.Find(X509FindType.FindByThumbprint, certThumbprint, false).Count == 0, "synthetic HTTPS certificate is new"); store.Add(certificate); storeAdded = true; }
            string pin = Convert.ToHexString(SHA256.HashData(certificate.RawData));
            await File.WriteAllBytesAsync(Path.Combine(work, "public-fixture.cer"), certificate.RawData);
            var listener = new TcpListener(IPAddress.Loopback, 0); listener.Start(); int port = ((IPEndPoint)listener.LocalEndpoint).Port; listener.Stop();
            string origin = "https://localhost:" + port;
            var settings = new WebSettings { SqlServer = @".\SQLEXPRESS", GameDatabase = game, MemberDatabase = member, AdminDatabase = admin,
                EncryptSql = false, Testing = true, TestGameState = "stopped", ListenUrl = origin, PublicOrigin = origin,
                ServerRoot = Path.Combine(work, "NoGameServer"), CertificateStoreName = "CurrentUser", CertificateThumbprint = certThumbprint };
            settings.Validate();
            string settingsPath = Path.Combine(work, "settings.json"); await File.WriteAllTextAsync(settingsPath, JsonSerializer.Serialize(settings));
            string playerConfig = Path.Combine(work, "Nage9-Register.json");
            await File.WriteAllTextAsync(playerConfig, JsonSerializer.Serialize(new { Endpoint = origin, CertificateSha256 = pin }));
            string backendExe = Path.Combine(root, ".staging/gm-world-web/Nage9WebAdmin.exe");
            if (!File.Exists(backendExe)) throw new Exception("Missing staged actual Web API binary");
            var psi = new ProcessStartInfo(backendExe) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
            psi.ArgumentList.Add("--config"); psi.ArgumentList.Add(settingsPath); psi.Environment["NAGEWEB_TEST_MODE"] = "1";
            backend = Process.Start(psi) ?? throw new Exception("Cannot start own signup HTTPS fixture backend");
            stdout = backend.StandardOutput.ReadToEndAsync(); stderr = backend.StandardError.ReadToEndAsync();
            using var probe = new ApiClient(origin, Path.Combine(work, "public-fixture.cer"));
            bool ready = false;
            for (int i = 0; i < 80; ++i)
            {
                if (backend.HasExited) break;
                try { _ = await probe.Send("/api/public/info"); ready = true; break; }
                catch (HttpRequestException) { await Task.Delay(150); }
            }
            if (!ready)
            {
                if (!backend.HasExited) { backend.Kill(); await backend.WaitForExitAsync(); }
                throw new Exception("Own isolated HTTPS fixture startup failed: " + await stderr + await stdout);
            }
            Check(ready, "actual staged Web API starts on ephemeral HTTPS loopback with owned certificate and fresh schemas");
            string testsExe = Path.Combine(root, "registration/Player/tests/bin/Release/net10.0-windows/win-x64/Nage9.Register.Tests.exe");
            if (!File.Exists(testsExe)) throw new Exception("Build the real player registration tests before this fixture");
            string badConfig = Path.Combine(work, "wrong-pin.json");
            await File.WriteAllTextAsync(badConfig, JsonSerializer.Serialize(new { Endpoint = origin, CertificateSha256 = new string('0', 64) }));
            var denied = await SignupHelperProcess(testsExe, root, badConfig, testLogin);
            Check(denied.ExitCode != 0, "actual player HTTP stack rejects wrong TLS certificate pin");
            Check(await SignupCount(member, "chr_log_info") == 0 && await SignupCount(member, "chr_log_info_plus") == 0,
                "wrong TLS pin creates no SQL account or profile");
            await SignupCsrfGuards(origin, certificate, member);
            var result = await SignupHelperProcess(testsExe, root, playerConfig, testLogin);
            Check(result.ExitCode == 0 && result.Output.Contains("\"passed\":true", StringComparison.Ordinal), "actual player helper service registers through real TLS, cookie, Origin, CSRF and original SQL procedures");
            helperOutput = result.Output.Trim();
            Check(await SignupCount(member, "chr_log_info") == 1 && await SignupCount(member, "chr_log_info_plus") == 1,
                "successful signup plus duplicate retry leaves exactly one account and one profile");
            Check(await SignupCount(member, "LoginTable") == 0, "signup does not fabricate an online game session");
            using (var c = await ContentOpen(member))
            using (var q = Db.Cmd(c, "SELECT propid,id_loginid,id_eday,sta_num,type_num,DATEDIFF(second,GETDATE(),id_eday) AS secondsLeft FROM dbo.chr_log_info"))
            using (var reader = await q.ExecuteReaderAsync())
            {
                Check(await reader.ReadAsync(), "created fixture account can be read without exposing its password");
                expiration = reader.GetDateTime(2);
                int seconds = reader.GetInt32(5);
                Check(reader.GetInt32(0) == 100001 && reader.GetString(1) == testLogin && reader.GetByte(3) == 1 && reader.GetByte(4) == 10,
                    "actual original procedure preserves generated propid/status/type policy");
                Check(seconds is >= 518280 and <= 518410, "original procedure retains six-day account expiration");
            }
            foreach (string path in sourceFiles)
                Check(Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path))) == hashes[path], "signup catalog source remains unchanged: " + Path.GetFileName(path));
        }
        finally
        {
            if (backend is not null)
            {
                if (!backend.HasExited) { backend.Kill(); await backend.WaitForExitAsync(); }
                string output = stdout is null ? "" : await stdout, error = stderr is null ? "" : await stderr;
                Check(!output.Contains("Synthetic!1", StringComparison.Ordinal) && !error.Contains("Synthetic!1", StringComparison.Ordinal) && !helperOutput.Contains("Synthetic!1", StringComparison.Ordinal), "owned API and helper output contain no submitted password");
                await File.WriteAllTextAsync(Path.Combine(work, "server-stdout.log"), output);
                await File.WriteAllTextAsync(Path.Combine(work, "server-stderr.log"), error);
                backend.Dispose();
            }
            if (certificate is not null)
            {
                if (storeAdded)
                {
                    using var store = new X509Store(StoreName.My, StoreLocation.CurrentUser); store.Open(OpenFlags.ReadWrite);
                    foreach (var found in store.Certificates.Find(X509FindType.FindByThumbprint, certThumbprint!, false))
                        if (found.RawData.AsSpan().SequenceEqual(certificate.RawData)) store.Remove(found);
                    storeRemoved = store.Certificates.Find(X509FindType.FindByThumbprint, certThumbprint!, false).Count == 0;
                    Check(storeRemoved, "only the owned synthetic CurrentUser certificate is removed");
                }
                using var key = certificate.GetRSAPrivateKey();
                if (key is RSACng cng) { cng.Key.Delete(); privateKeyDeleted = true; }
                else if (key is RSACryptoServiceProvider csp) { csp.PersistKeyInCsp = false; csp.Clear(); privateKeyDeleted = true; }
                certificate.Dispose();
                Check(privateKeyDeleted, "owned synthetic certificate private key is deleted after backend exit");
            }
            SqlConnection.ClearAllPools();
            foreach (string name in created.AsEnumerable().Reverse())
            {
                ContentFixtureName(name, tag);
                await ContentExec("master", "ALTER DATABASE " + ContentQuote(name) + " SET SINGLE_USER WITH ROLLBACK IMMEDIATE;DROP DATABASE " + ContentQuote(name));
                using var c = await ContentOpen("master"); using var q = Db.Cmd(c, "SELECT DB_ID(@name)", null, Db.P("@name", name, SqlDbType.NVarChar, 128));
                Check(await q.ExecuteScalarAsync() is null or DBNull, "owned signup fixture database is deleted: " + name);
            }
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE", oldMode.Length == 0 ? null : oldMode);
        }
        return new { passed = true, checks = Checks.Count - first, evidence = Checks.Skip(first).ToArray(), isolatedDatabaseNames = created,
            syntheticOnly = true, databasesDeleted = true, gameProcessesStartedOrStopped = false, existingGameDatabasesReadOrChanged = false,
            realHttps = true, actualPlayerRegistrationClient = true, originalStoredProcedures = true, noAdminAccountRequired = true,
            testLogin, originalExpiration = expiration, playerHelperResult = JsonNode.Parse(helperOutput),
            temporaryCertificateStore = "CurrentUser/My only", temporaryCertificateRemoved = storeRemoved, temporaryPrivateKeyDeleted = privateKeyDeleted,
            localMachineCertificateStoreChanged = false, serviceInstalled = false, liveSql2014Tested = false, work };
    }

    static async Task SignupCreateTable(string database, string table, JsonObject[] columns)
    {
        if (columns.Length == 0) throw new Exception("Missing signup fixture table schema");
        var declarations = new List<string>();
        foreach (var column in columns)
        {
            string collation = column["collation_name"]?.ToString() ?? "";
            if (collation != "" && !System.Text.RegularExpressions.Regex.IsMatch(collation, "^[A-Za-z0-9_]+$")) throw new Exception("Invalid fixture collation");
            string type = column["type"]!.ToString() == "text" ? "text" : ContentColumnType(column);
            string defaultValue = column["default"]?.ToString() ?? "";
            if (defaultValue != "" && defaultValue is not ("(getdate())" or "(0)" or "((0))" or "(10)" or "(110000)")) throw new Exception("Unreviewed fixture default");
            declarations.Add(ContentQuote(column["name"]!.ToString()) + " " + type + (collation == "" ? "" : " COLLATE " + collation) +
                (column["is_identity"]!.GetValue<bool>() ? " IDENTITY(1,1)" : "") +
                (column["is_nullable"]!.GetValue<bool>() ? " NULL" : " NOT NULL") + (defaultValue == "" ? "" : " DEFAULT " + defaultValue));
        }
        var primary = columns.Where(c => c["is_primary_key"]!.GetValue<int>() == 1).Select(c => ContentQuote(c["name"]!.ToString())).ToArray();
        if (primary.Length > 0) declarations.Add("PRIMARY KEY(" + string.Join(",", primary) + ")");
        await ContentExec(database, "CREATE TABLE dbo." + ContentQuote(table) + "(" + string.Join(",", declarations) + ")");
    }

    static async Task<long> SignupCount(string database, string table)
    {
        if (table is not ("chr_log_info" or "chr_log_info_plus" or "LoginTable")) throw new Exception("Unsafe signup fixture count table");
        using var c = await ContentOpen(database); using var q = Db.Cmd(c, "SELECT COUNT(*) FROM dbo." + ContentQuote(table));
        return Convert.ToInt64(await q.ExecuteScalarAsync());
    }

    static async Task<(int ExitCode, string Output)> SignupHelperProcess(string exe, string root, string config, string login)
    {
        var psi = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
        foreach (string arg in new[] { root, "--https", config, login }) psi.ArgumentList.Add(arg);
        using var process = Process.Start(psi) ?? throw new Exception("Cannot start owned registration integration probe");
        Task<string> output = process.StandardOutput.ReadToEndAsync(), error = process.StandardError.ReadToEndAsync();
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(45));
        try { await process.WaitForExitAsync(cts.Token); }
        catch { if (!process.HasExited) { process.Kill(); await process.WaitForExitAsync(); } throw; }
        string text = await output + await error;
        Check(!text.Contains("Synthetic!1", StringComparison.Ordinal), "player integration probe does not log the submitted password");
        return (process.ExitCode, text);
    }

    static async Task SignupCsrfGuards(string origin, X509Certificate2 cert, string member)
    {
        byte[] pin = SHA256.HashData(cert.RawData);
        using var handler = new HttpClientHandler { CookieContainer = new CookieContainer(), AllowAutoRedirect = false,
            ServerCertificateCustomValidationCallback = (_, certificate, _, errors) => ApiClient.AcceptCertificate(certificate, errors, pin, DateTime.UtcNow) };
        using var client = new HttpClient(handler) { BaseAddress = new Uri(origin), Timeout = TimeSpan.FromSeconds(10) };
        using var csrf = JsonDocument.Parse(await client.GetStringAsync("/api/csrf"));
        string token = csrf.RootElement.GetProperty("token").GetString()!;
        foreach (var (wrongOrigin, sendToken, expected) in new[] { (false, false, HttpStatusCode.BadRequest), (true, true, HttpStatusCode.Forbidden) })
        {
            using var request = new HttpRequestMessage(HttpMethod.Post, "/api/register");
            request.Headers.Add("Origin", wrongOrigin ? "https://wrong-origin.invalid" : origin);
            if (sendToken) request.Headers.Add("X-CSRF-TOKEN", token);
            request.Content = new StringContent(JsonSerializer.Serialize(new { login = "guard_test", password = "Synthetic!1", confirmPassword = "Synthetic!1", website = "" }), Encoding.UTF8, "application/json");
            using var response = await client.SendAsync(request);
            Check(response.StatusCode == expected, wrongOrigin ? "actual HTTPS signup rejects mismatched Origin" : "actual HTTPS signup rejects missing CSRF token");
        }
        Check(await SignupCount(member, "chr_log_info") == 0, "rejected actual HTTPS CSRF/Origin probes write no account");
    }
}
