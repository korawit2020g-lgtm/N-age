using System.Diagnostics;
using System.Drawing.Imaging;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageOfflineCompanion;

internal static class Program
{
    static int checks;
    static string output = "";
    static readonly string token = new('A', 43);
    static readonly CompanionConfig config = new("https://140.99.98.145:8444");
    static void Check(bool condition, string message)
    { checks++; if (!condition) throw new Exception(message); }
    static T Control<T>(Form form, string name) where T : System.Windows.Forms.Control =>
        (T)(form.Controls.Find(name, true).Single());

    [STAThread]
    static int Main(string[] args)
    {
        output = Path.GetFullPath(args.FirstOrDefault() ?? ".staging/offline-companion-ui-qa");
        Directory.CreateDirectory(output);
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        try
        {
            ConfigAndVault();
            UiCases().GetAwaiter().GetResult();
            File.WriteAllText(Path.Combine(output, "report.json"), JsonSerializer.Serialize(new
            {
                status = "PASS", checks, nativeGameStarted = false, networkCalls = false,
                screenshots = Directory.GetFiles(output, "*.png").Select(Path.GetFileName),
                scope = "Fake bridge/game/service UI transitions; real DPAPI roundtrip; strict config and native game hash guard. No native game or actual Gateway connection.",
                limitations = "Actual purchase after exit, native logout-save and server restart behavior remain untested."
            }, new JsonSerializerOptions { WriteIndented = true }));
            Console.WriteLine($"PASS: {checks} checks; no native game or network execution");
            return 0;
        }
        catch (Exception ex)
        { Console.Error.WriteLine(ex); return 1; }
    }

    static void ConfigAndVault()
    {
        Check(config.GatewayUri().Port == 8444 && config.LocalPort == 17001, "Default origin/port");
        foreach (string bad in new[] { "http://140.99.98.145:8444", "https://user:pass@example.test", "https://example.test/path", "https://example.test/?a=1", "https://example.test/#frag", "file:///C:/game" })
        {
            try { _ = new CompanionConfig(bad).GatewayUri(); Check(false, "Bad origin accepted"); }
            catch (CompanionException) { Check(true, "Bad origin rejected"); }
        }
        foreach (var bad in new[] { config with { LocalPort = 17002 }, config with { CertificateSha256 = "abc" }, config with { CertificateSha256 = new string('G', 64) }, config with { GameSha256 = "abc" }, config with { GameSha256 = new string('Z', 64) }, config with { TunnelAuthToken = "bad token" }, config with { TunnelAuthToken = "bad\r\ntoken" }, config with { Ijl11Sha256 = "abc" }, config with { Ijl11Sha256 = new string('Z', 64) } })
        {
            try { _ = bad.GatewayUri(); Check(false, "Bad pin/port accepted"); }
            catch (CompanionException) { Check(true, "Bad pin/port rejected"); }
        }
        Check(new CompanionConfig("https://example.test", new string('a', 64), 17001, new string('b', 64), "valid-token_123", new string('c', 64)).GatewayUri().Host == "example.test", "Valid TunnelAuthToken and Ijl11Sha256 accepted");
        // Production connection guard: refuse connecting to IP-literal HTTPS gateway with empty CertificateSha256.
        string? prevTestMode = Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE");
        Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", null);
        try
        {
            foreach (string unpinnedIp in new[] { "https://140.99.98.145:8444", "https://192.168.1.13:8444", "https://[::1]:8444" })
            {
                try { _ = RetainedSessionClient.Origin(new CompanionConfig(unpinnedIp)); Check(false, "Unpinned IP-literal gateway accepted in production: " + unpinnedIp); }
                catch (CompanionException) { Check(true, "Unpinned IP-literal gateway refused in production: " + unpinnedIp); }
            }
            Check(RetainedSessionClient.Origin(new CompanionConfig("https://140.99.98.145:8444", new string('a', 64))).Port == 8444, "Pinned IP-literal gateway accepted in production");
            Check(RetainedSessionClient.Origin(new CompanionConfig("https://nage9.example.test:8444")).Host == "nage9.example.test", "DNS hostname gateway without pin accepted (CA-validated)");
        }
        finally { Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", prevTestMode); }
        Check(new CompanionConfig("https://example.test", new string('a', 64), 17001, new string('b', 64)).EffectiveGameSha256() == new string('b', 64), "Valid custom game SHA256");
        Check(config.EffectiveGameSha256() == NativeGameHost.RequiredGameSha256, "Default game SHA256 fallback");
        string directory = Path.Combine(output, "vault-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory); string path = Path.Combine(directory, "session.dpapi");
        try
        {
            var vault = new DpapiTokenVault(path); Check(vault.Load(config) is null, "Missing token is empty");
            vault.Save(config, token);
            Check(vault.Load(config)?.Token == token, "Real current-user DPAPI roundtrip");
            Check(!System.Text.Encoding.UTF8.GetString(File.ReadAllBytes(path)).Contains(token, StringComparison.Ordinal), "No plaintext token on disk");
            try { _ = vault.Load(config with { GatewayUrl = "https://other.example.test" }); Check(false, "Cross-endpoint token accepted"); }
            catch (CompanionException) { Check(true, "Token bound to endpoint"); }
            // Certificate pin binding: saving with a pin rejects changed or cleared pin, accepts same pin case-insensitively.
            string pinA = new('a', 64), pinB = new('b', 64);
            var pinnedConfig = config with { CertificateSha256 = pinA };
            vault.Save(pinnedConfig, token);
            Check(vault.Load(pinnedConfig with { CertificateSha256 = pinA.ToUpperInvariant() })?.Token == token, "Token loads when certificate pin matches (case-insensitive)");
            try { _ = vault.Load(config with { CertificateSha256 = pinB }); Check(false, "Token accepted with changed pin"); }
            catch (CompanionException) { Check(true, "Token refused when certificate pin changes"); }
            try { _ = vault.Load(config); Check(false, "Pinned token accepted by unpinned config"); }
            catch (CompanionException) { Check(true, "Pinned token refused when config pin is cleared"); }
            // Legacy file without CertificateSha256 property loads only when config pin is empty.
            byte[] legacyPlain = JsonSerializer.SerializeToUtf8Bytes(new { Endpoint = config.GatewayUri().GetLeftPart(UriPartial.Authority), Token = token, SavedUtc = DateTimeOffset.UtcNow });
            byte[] legacyCipher = ProtectedData.Protect(legacyPlain, System.Text.Encoding.UTF8.GetBytes("Nage9.OfflineShop.TokenVault.v1"), DataProtectionScope.CurrentUser);
            File.WriteAllBytes(path, legacyCipher);
            Check(vault.Load(config)?.Token == token, "Legacy vault without pin loads when config is unpinned");
            try { _ = vault.Load(pinnedConfig); Check(false, "Legacy unpinned vault accepted by pinned config"); }
            catch (CompanionException) { Check(true, "Legacy unpinned vault refused when config requires a pin"); }
            try { vault.Save(config, "bad"); Check(false, "Invalid token accepted"); }
            catch (CompanionException) { Check(true, "Invalid token rejected"); }
            vault.Clear(); Check(!File.Exists(path), "Token cleared");
            File.WriteAllBytes(path, [1, 2, 3]);
            try { _ = vault.Load(config); Check(false, "Corrupted protected token accepted"); }
            catch (CompanionException) { Check(true, "Corrupted token fail-closed"); }
            vault.Clear();
            // ReparsePoint (directory junction) rejection on vault directory and game directory.
            string junctionPath = Path.Combine(output, "junc-" + Guid.NewGuid().ToString("N"));
            var mklink = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{junctionPath}\" \"{directory}\"")
            { CreateNoWindow = true, UseShellExecute = false });
            mklink!.WaitForExit();
            Check(mklink.ExitCode == 0 && (File.GetAttributes(junctionPath) & FileAttributes.ReparsePoint) != 0, "Test directory junction created");
            try
            {
                var junctionVault = new DpapiTokenVault(Path.Combine(junctionPath, "session.dpapi"));
                try { _ = junctionVault.Load(config); Check(false, "Junction vault Load accepted"); }
                catch (CompanionException) { Check(true, "Junction vault Load rejected"); }
                try { junctionVault.Save(config, token); Check(false, "Junction vault Save accepted"); }
                catch (CompanionException) { Check(true, "Junction vault Save rejected"); }
                try { junctionVault.Clear(); Check(false, "Junction vault Clear accepted"); }
                catch (CompanionException) { Check(true, "Junction vault Clear rejected"); }
                try { NativeGameHost.VerifyGame(junctionPath); Check(false, "Junction game directory accepted"); }
                catch (CompanionException) { Check(true, "Junction game directory rejected"); }
            }
            finally { Directory.Delete(junctionPath); }
            try { NativeGameHost.VerifyGame(directory); Check(false, "Missing game accepted"); }
            catch (CompanionException) { Check(true, "Missing game blocked before Process.Start"); }
            File.WriteAllBytes(Path.Combine(directory, "N-Age-Play.exe"), [0x4D, 0x5A]);
            try { NativeGameHost.VerifyGame(directory); Check(false, "Wrong game accepted"); }
            catch (CompanionException) { Check(true, "Wrong game SHA blocked"); }
            string mzSha = Convert.ToHexString(SHA256.HashData(new byte[] { 0x4D, 0x5A }));
            NativeGameHost.VerifyGame(directory, mzSha);
            Check(true, "Matching custom GameSha256 accepted");
            // OpenVerifiedGame holds a FileShare.Read lock preventing concurrent overwrite/swap (TOCTOU).
            using (var verifiedStream = NativeGameHost.OpenVerifiedGame(directory, mzSha))
            {
                bool writeBlocked = false;
                try { using var writer = new FileStream(Path.Combine(directory, "N-Age-Play.exe"), FileMode.Open, FileAccess.Write, FileShare.ReadWrite); }
                catch (IOException) { writeBlocked = true; }
                Check(writeBlocked, "OpenVerifiedGame blocks concurrent executable write while handle is held");
            }
            // OpenVerifiedGameWithDllLocks verifies optional Ijl11Sha256, locks ijl11.dll & ijl11_orig.dll, and rejects reparse points.
            string ijlPath = Path.Combine(directory, "ijl11.dll");
            string ijlOrigPath = Path.Combine(directory, "ijl11_orig.dll");
            byte[] ijlBytes = [0x4D, 0x5A, 0x11, 0x22];
            string ijlSha = Convert.ToHexString(SHA256.HashData(ijlBytes));
            try { NativeGameHost.VerifyGame(directory, mzSha, ijlSha); Check(false, "Missing ijl11.dll accepted when Ijl11Sha256 specified"); }
            catch (CompanionException) { Check(true, "Missing ijl11.dll rejected when Ijl11Sha256 specified"); }
            File.WriteAllBytes(ijlPath, ijlBytes);
            File.WriteAllBytes(ijlOrigPath, [0x4D, 0x5A, 0x33, 0x44]);
            try { NativeGameHost.VerifyGame(directory, mzSha, new string('0', 64)); Check(false, "Mismatched Ijl11Sha256 accepted"); }
            catch (CompanionException) { Check(true, "Mismatched Ijl11Sha256 rejected"); }
            using (var allLocks = NativeGameHost.OpenVerifiedGameWithDllLocks(directory, mzSha, ijlSha))
            {
                Check(allLocks.Ijl11Dll is not null && allLocks.Ijl11OrigDll is not null, "Both ijl11.dll and ijl11_orig.dll locks acquired");
                foreach (string lockedFile in new[] { Path.Combine(directory, "N-Age-Play.exe"), ijlPath, ijlOrigPath })
                {
                    bool blocked = false;
                    try { using var w = new FileStream(lockedFile, FileMode.Open, FileAccess.Write, FileShare.ReadWrite); }
                    catch (IOException) { blocked = true; }
                    Check(blocked, "OpenVerifiedGameWithDllLocks blocks concurrent write on " + Path.GetFileName(lockedFile));
                }
            }
            // Reparse point (junction) on ijl11.dll is rejected.
            File.Delete(ijlPath);
            string dummyTarget = Path.Combine(output, "junc-target-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(dummyTarget);
            try
            {
                var mkIjl = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{ijlPath}\" \"{dummyTarget}\"")
                { CreateNoWindow = true, UseShellExecute = false });
                mkIjl!.WaitForExit();
                Check(mkIjl.ExitCode == 0 && (File.GetAttributes(ijlPath) & FileAttributes.ReparsePoint) != 0, "Test ijl11.dll junction created");
                try { NativeGameHost.VerifyGame(directory, mzSha); Check(false, "ReparsePoint ijl11.dll accepted"); }
                catch (CompanionException) { Check(true, "ReparsePoint ijl11.dll rejected"); }
            }
            finally
            {
                if (Directory.Exists(ijlPath)) Directory.Delete(ijlPath);
                if (Directory.Exists(dummyTarget)) Directory.Delete(dummyTarget);
            }
            if (File.Exists(ijlOrigPath)) File.Delete(ijlOrigPath);
            // Loopback TCP owning PID resolution (GetExtendedTcpTable) resolves current process PID accurately.
            var pidListener = new TcpListener(IPAddress.Loopback, 0);
            pidListener.Start();
            try
            {
                int listenPort = ((IPEndPoint)pidListener.LocalEndpoint).Port;
                using var client = new TcpClient();
                var acceptTask = pidListener.AcceptTcpClientAsync();
                client.Connect(IPAddress.Loopback, listenPort);
                using var serverSide = acceptTask.GetAwaiter().GetResult();
                int? detectedPid = BridgeTransport.TryGetLoopbackClientProcessId(serverSide.Client);
                Check(detectedPid == Environment.ProcessId, "GetExtendedTcpTable resolves exact owning PID for loopback client");
            }
            finally { pidListener.Stop(); }
        }
        finally
        {
            foreach (string name in new[] { path, Path.Combine(directory, "N-Age-Play.exe") }) if (File.Exists(name)) File.Delete(name);
            Directory.Delete(directory); // exact task-owned empty directory, not recursive
        }
    }

    static MainForm Form(FakeBridge bridge, FakeVault vault, FakeGame game, FakeRetained service)
    {
        var form = new MainForm(config, () => bridge, vault, game, service)
        { ShowInTaskbar = false, StartPosition = FormStartPosition.Manual, Location = new Point(-30000, -30000) };
        form.Show(); Application.DoEvents(); return form;
    }

    static async Task UiCases()
    {
        var bridge = new FakeBridge(); var vault = new FakeVault(); var game = new FakeGame(); var api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            Check(Control<Button>(form, "OfflineLaunch").Enabled, "Launch initially available");
            Check(!Control<Button>(form, "OfflineDetach").Enabled, "No offline before active shop");
            Check(!Control<Button>(form, "OfflineRefresh").Enabled, "No saved session to query");
            Render(form, "01-initial.png", minimum: true);
            await form.LaunchAsync();
            Check(bridge.StartCalls == 1 && game.StartCalls == 1, "Only injected owned game starts after bridge");
            bridge.Emit(new("attached", false, false, "เชื่อมเกมแล้ว กรุณาตั้งร้านในเกม"));
            Check(!Control<Button>(form, "OfflineDetach").Enabled, "Attached without shop is insufficient");
            bridge.Emit(new("attached", true, false, "Server ยืนยันว่าร้านเปิดอยู่ พร้อมฝากร้าน"));
            Check(Control<Button>(form, "OfflineDetach").Enabled, "Authoritative active shop enables detach");
            Render(form, "02-shop-active.png");
            form.Close(); Application.DoEvents();
            Check(!form.IsDisposed && game.IsRunning, "Window close is blocked while it owns running game");
            bridge.OnDetach = () =>
            {
                Check(vault.Saves == 1 && vault.Saved?.Token == token, "Persist token before possible ambiguous ACK");
                Check(game.StopCalls == 0, "Do not stop game before server gate ACK");
                bridge.Emit(new("detached", true, true, "Server รับฝากร้านแล้ว"));
                return Task.CompletedTask;
            };
            await form.DetachAsync();
            Check(game.StopCalls == 1 && !game.IsRunning, "Stop only owned game after confirmed detach");
            Check(Control<Button>(form, "OfflineCloseRetained").Enabled, "Saved session can close remotely");
            Check(!Control<Button>(form, "OfflineLaunch").Enabled, "No new launch while retained token exists");
            Render(form, "03-detached.png", minimum: true);
            await form.CloseRetainedAsync();
            Check(api.Closes == 1 && vault.Clears == 1, "Bearer close and local cleanup");
            Check(game.StartCalls == 1, "Closing retained session never auto-launches native game");
            Check(Control<Label>(form, "OfflineMessage").Text.Contains("รอ Server บันทึก", StringComparison.Ordinal), "No false SQL completion claim");
            form.Close(); Application.DoEvents();
            Check(bridge.Disposes == 1 && form.IsDisposed, "Window close awaits asynchronous bridge cleanup before closing");
        }
        // Definitive detach-rejected: pre-saved capability is cleared, launch is not locked.
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            bridge.OnDetach = () => throw new DetachRejectedException("ยังไม่พบการเปิดร้านที่ Server ยืนยัน");
            await form.DetachAsync();
            Check(vault.Saves == 1 && vault.Clears == 1 && vault.Saved is null, "Definitive detach rejection clears the pre-saved retained capability");
            Check(game.IsRunning && game.StopCalls == 0 && !Control<Button>(form, "OfflineRefresh").Enabled, "Detach rejection keeps the game and leaves no stale retained session");
            var label = Control<Label>(form, "OfflineMessage");
            Check(label.Text.Contains("ยังไม่พบการเปิดร้าน", StringComparison.Ordinal) && label.ForeColor.R == 151, "Rejection reason is shown as an error");
            game.ManualExit(); Application.DoEvents();
            Check(label.ForeColor.R == 151 && label.Text.Contains("ยังไม่พบการเปิดร้าน", StringComparison.Ordinal), "Unrelated refresh does not clobber the error text");
            Check(Control<Button>(form, "OfflineLaunch").Enabled, "Launch is available again after rejection and game exit");
            bridge.Emit(new("closed", false, false, "การเชื่อมต่อปิดแล้ว"));
            Check(label.Text == "การเชื่อมต่อปิดแล้ว" && label.ForeColor.R == 31, "A new bridge message replaces the error and resets its colour");
            form.Close(); Application.DoEvents();
        }
        // Wrong-shape status JSON never leaks raw .NET exception text.
        bridge = new FakeBridge(); game = new FakeGame();
        vault = new FakeVault { Saved = new(config.GatewayUri().GetLeftPart(UriPartial.Authority), token, DateTimeOffset.UtcNow) };
        api = new FakeRetained { Status = JsonNode.Parse("{\"state\":42,\"shopActive\":\"yes\"}")! };
        using (var form = Form(bridge, vault, game, api))
        {
            await form.RefreshRetainedAsync();
            string text = Control<Label>(form, "OfflineMessage").Text;
            Check(text.Contains("ไม่รู้จัก", StringComparison.Ordinal) && !text.Contains("System.", StringComparison.Ordinal) && !text.Contains("JsonValue", StringComparison.Ordinal), "Wrong-shape status is reported with fixed text only");
            Check(vault.Clears == 0 && game.StopCalls == 0, "Wrong-shape status changes no local state");
            form.Close(); Application.DoEvents();
        }
        Check(GatewayJson.Text(JsonNode.Parse("[1]"), "type") is null && GatewayJson.Flag(JsonNode.Parse("{\"shopActive\":\"true\"}"), "shopActive") is null && GatewayJson.Text(JsonNode.Parse("{\"state\":\"closed\"}"), "state") == "closed", "Gateway JSON accessors are shape-checked");
        // Lost detach ACK: retained token survives, game is never killed blindly.
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            bridge.OnDetach = () => throw new TimeoutException("ยังยืนยันฝากร้านไม่ได้");
            await form.DetachAsync();
            Check(game.IsRunning && game.StopCalls == 0, "Lost ACK keeps native game");
            Check(vault.Saved?.Token == token && Control<Button>(form, "OfflineRefresh").Enabled, "Lost ACK keeps cleanup access");
            api.Status = JsonNode.Parse("{\"state\":\"detached\",\"shopActive\":true}")!;
            await form.RefreshRetainedAsync();
            Check(game.StopCalls == 1, "Authoritative detached status resolves prior explicit intent");
            form.Close(); Application.DoEvents();
        }
        // No state confirmation, even if the detach method returns successfully.
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            await form.DetachAsync();
            Check(game.StopCalls == 0 && game.IsRunning, "Method return alone is not a detach ACK");
            game.ManualExit(); form.Close(); Application.DoEvents();
        }
        // Cannot protect token -> no detach request, game untouched.
        bridge = new FakeBridge(); vault = new FakeVault { FailSave = true }; game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            await form.DetachAsync();
            Check(bridge.DetachCalls == 0 && game.StopCalls == 0 && game.IsRunning, "DPAPI write failure blocks detach before gate change");
            game.ManualExit(); form.Close(); Application.DoEvents();
        }
        bridge = new FakeBridge(); vault = new FakeVault { Saved = new(config.GatewayUri().GetLeftPart(UriPartial.Authority), token, DateTimeOffset.UtcNow) };
        game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            Check(!Control<Button>(form, "OfflineLaunch").Enabled && Control<Button>(form, "OfflineRefresh").Enabled, "Restored token requires own session check");
            await form.RefreshRetainedAsync();
            Check(api.StatusCalls == 1 && bridge.StartCalls == 0 && game.StartCalls == 0, "Status check does not start native game");
            api.Unavailable = true; await form.RefreshRetainedAsync();
            Check(vault.Clears == 1 && Control<Button>(form, "OfflineLaunch").Enabled, "Only explicit expired-session response clears token");
            form.Close(); Application.DoEvents();
        }
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame { FailStart = true }; api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); Check(bridge.Disposes == 1 && !game.IsRunning, "Failed native hash/start cleans listener");
            form.Close(); Application.DoEvents();
        }
        // Raw IOException and TimeoutException messages must never leak into the UI.
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            bridge.OnDetach = () => throw new IOException("C:\\secret\\internal\\socket-path-123");
            await form.DetachAsync();
            string ioText = Control<Label>(form, "OfflineMessage").Text;
            Check(!ioText.Contains("secret", StringComparison.Ordinal) && !ioText.Contains("C:\\", StringComparison.Ordinal), "Raw IOException message is never displayed in UI");
            game.ManualExit(); form.Close(); Application.DoEvents();
        }
        bridge = new FakeBridge(); vault = new FakeVault(); game = new FakeGame(); api = new FakeRetained();
        using (var form = Form(bridge, vault, game, api))
        {
            await form.LaunchAsync(); bridge.Emit(new("attached", true, false, "ร้านเปิดอยู่"));
            bridge.OnDetach = () => throw new TimeoutException("InternalTimerStackDetail999");
            await form.DetachAsync();
            string timeoutText = Control<Label>(form, "OfflineMessage").Text;
            Check(!timeoutText.Contains("InternalTimerStackDetail999", StringComparison.Ordinal), "Raw TimeoutException message is never displayed in UI");
            game.ManualExit(); form.Close(); Application.DoEvents();
        }
        foreach (string reason in new[] { "upstream-eof", "socket-exception", "native-frame-invalid",
                     "shop-close-ack", "unexpected-client-disconnect", "explicit-owner-close", "gateway-stopping", "client-protocol-error", "client-idle-timeout", "retained-duration-expired",
                     "write-timeout", "attached-idle-timeout", "attached-duration-expired", "client-rate-limit" })
        {
            bridge = new FakeBridge(); game = new FakeGame();
            vault = new FakeVault { Saved = new(config.GatewayUri().GetLeftPart(UriPartial.Authority), token, DateTimeOffset.UtcNow) };
            api = new FakeRetained { Status = new JsonObject { ["state"] = "closed", ["shopActive"] = false,
                ["closeReason"] = reason, ["closedUtc"] = "2026-11-16T00:00:00Z", ["token"] = token,
                ["lastServerOpcode"] = 0x292F, ["serverFrames"] = 100 } };
            using var form = Form(bridge, vault, game, api);
            await form.RefreshRetainedAsync();
            string text = Control<Label>(form, "OfflineMessage").Text;
            Check(text.Contains("[" + reason + "]", StringComparison.Ordinal), "Closed status shows fixed causal reason: " + reason);
            Check(text.Contains("รอ Server บันทึก", StringComparison.Ordinal), "Diagnostic does not claim save completion");
            Check(!text.Contains(token, StringComparison.Ordinal), "Closed diagnostic never displays token");
            Check(vault.Clears == 1 && Control<Button>(form, "OfflineLaunch").Enabled, "Closed status clears stale retained access");
            Check(game.StartCalls == 0 && game.StopCalls == 0, "Closed diagnostic never starts or stops a game");
            if (reason == "upstream-eof") Render(form, "04-closed-diagnostic.png", minimum: true);
            form.Close(); Application.DoEvents();
        }
        foreach (JsonNode? unknown in new JsonNode?[] { null, JsonValue.Create("private-token:" + token), JsonValue.Create(123), new JsonObject() })
        {
            string text = MainForm.ClosedSessionMessage(new JsonObject { ["closeReason"] = unknown });
            Check(text == "ปิดเซสชันร้านแล้ว โปรดรอ Server บันทึกก่อนเข้าเกมใหม่", "Unknown or malformed close reason uses generic message");
            Check(!text.Contains(token, StringComparison.Ordinal), "Unknown reason is never reflected into UI");
        }
    }

    static void Render(MainForm form, string filename, bool minimum = false)
    {
        if (minimum) form.Size = form.MinimumSize;
        Application.DoEvents(); form.PerformLayout();
        foreach (string name in new[] { "OfflineLaunch", "OfflineDetach", "OfflineRefresh", "OfflineCloseRetained" })
        {
            var control = Control<Button>(form, name);
            Rectangle r = form.RectangleToClient(control.RectangleToScreen(control.ClientRectangle));
            Check(r.Left >= 0 && r.Right <= form.ClientSize.Width, $"{name} stays within minimum width");
        }
        using var bitmap = new Bitmap(form.Width, form.Height);
        form.DrawToBitmap(bitmap, new Rectangle(Point.Empty, form.Size));
        bitmap.Save(Path.Combine(output, filename), ImageFormat.Png);
    }

    sealed class FakeBridge : IBridgeTransport
    {
        public BridgeView State { get; private set; } = new("waiting", false, false, "พร้อมเริ่มชุดทดลอง");
        public string? SessionToken => token;
        public event Action<BridgeView>? Changed;
        public int StartCalls, DetachCalls, Disposes;
        public Func<Task>? OnDetach;
        public void Emit(BridgeView state) { State = state; Changed?.Invoke(state); }
        public Task StartAsync(CancellationToken _) { StartCalls++; return Task.CompletedTask; }
        public Task DetachAsync(CancellationToken _) { DetachCalls++; return OnDetach?.Invoke() ?? Task.CompletedTask; }
        public ValueTask DisposeAsync() { Disposes++; return ValueTask.CompletedTask; }
    }
    sealed class FakeGame : IGameHost
    {
        public bool IsRunning { get; private set; }
        public event Action? Exited;
        public int StartCalls, StopCalls;
        public bool FailStart;
        public void Start() { if (FailStart) throw new CompanionException("ไฟล์เกมไม่ตรงชุดทดลอง"); StartCalls++; IsRunning = true; }
        public void StopOwned() { StopCalls++; IsRunning = false; Exited?.Invoke(); }
        public void ManualExit() { IsRunning = false; Exited?.Invoke(); }
        public void Dispose() { }
    }
    sealed class FakeVault : ITokenVault
    {
        public RetainedSession? Saved;
        public int Saves, Clears;
        public bool FailSave;
        public RetainedSession? Load(CompanionConfig _) => Saved;
        public void Save(CompanionConfig cfg, string value)
        {
            if (FailSave) throw new CompanionException("เก็บข้อมูลควบคุมร้านไม่ได้");
            Saves++; Saved = new(cfg.GatewayUri().GetLeftPart(UriPartial.Authority), value, DateTimeOffset.UtcNow);
        }
        public void Clear() { Saved = null; Clears++; }
    }
    sealed class FakeRetained : IRetainedSessionService
    {
        public JsonNode Status = JsonNode.Parse("{\"state\":\"detached\",\"shopActive\":true}")!;
        public bool Unavailable;
        public int Closes, StatusCalls;
        public Task<JsonNode> StatusAsync(CompanionConfig cfg, string value, CancellationToken _)
        {
            StatusCalls++; Check(value == token, "Only owner token sent to status service");
            if (Unavailable) throw new SessionUnavailableException("ไม่พบร้านเดิม");
            return Task.FromResult(Status.DeepClone());
        }
        public Task CloseAsync(CompanionConfig cfg, string value, CancellationToken _)
        { Closes++; Check(value == token, "Only owner token sent to close service"); return Task.CompletedTask; }
    }
}
