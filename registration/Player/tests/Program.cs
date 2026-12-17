using System.Net;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using NageRegister;

internal static class Program
{
    private static readonly List<string> Checks = [];
    private static void Check(bool condition, string name)
    { if (!condition) throw new Exception(name); Checks.Add(name); }
    private static async Task Reject(Func<Task> action, string name)
    { try { await action(); } catch (RegistrationException) { Checks.Add(name); return; } throw new Exception(name); }
    private static HttpResponseMessage Json(HttpStatusCode status, string body) => new(status) { Content = new StringContent(body, Encoding.UTF8, "application/json") };
    private sealed class Handler(Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> callback) : HttpMessageHandler
    {
        public int Calls;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        { ++Calls; return callback(request, cancellationToken); }
    }
    private sealed class UnknownLengthContent(byte[] data) : HttpContent
    {
        protected override bool TryComputeLength(out long length) { length = 0; return false; }
        protected override Task SerializeToStreamAsync(Stream stream, TransportContext? context) => stream.WriteAsync(data).AsTask();
        protected override Task<Stream> CreateContentReadStreamAsync() => Task.FromResult<Stream>(new MemoryStream(data));
    }
    private static readonly RegistrationConfig Config = new("https://localhost:18443");

    [STAThread]
    private static int Main(string[] args)
    {
        try
        {
            string root = args.Length == 0 ? Path.GetFullPath(".") : Path.GetFullPath(args[0]);
            if (args.Length > 1 && args[1] == "--https") return Integration(args[2], args[3]).GetAwaiter().GetResult();
            Policy();
            Api().GetAwaiter().GetResult();
            string output = Path.Combine(root, ".staging/nage-register-qa"); Directory.CreateDirectory(output);
            Ui(output);
            string report = Path.Combine(output, "registration-qa.json");
            File.WriteAllText(report, JsonSerializer.Serialize(new { passed = true, checks = Checks.Count, evidence = Checks,
                limitations = "Synthetic HTTP handler/certificates and offscreen WinForms rendering. Native game has not been executed. Actual HTTPS API integration is a separate run." }, new JsonSerializerOptions { WriteIndented = true }));
            Console.WriteLine(JsonSerializer.Serialize(new { passed = true, checks = Checks.Count, report }));
            return 0;
        }
        catch (Exception e) { Console.Error.WriteLine(e.GetType().Name + ": " + e.Message); return 1; }
    }

    private static void Policy()
    {
        foreach (string id in new[] { "abc", "A_1", new string('a', 15), "User123_45" }) Check(RegistrationRules.Validate(id, "Abc!123", "Abc!123") is null, "valid login " + id.Length);
        foreach (string id in new[] { "ab", new string('a', 16), "กขค", "a b", "abc\n", " abc", "abc'", "abc/", "abc-", "abc😀" }) Check(RegistrationRules.Validate(id, "Abc!123", "Abc!123") is not null, "invalid login shape " + id.Length);
        foreach (char symbol in "!@#$%^&*()_+-=.?") { string p = "Ab12" + symbol + "x"; Check(RegistrationRules.Validate("user", p, p) is null, "supported password symbol " + symbol); }
        foreach (string p in new[] { "abc12", new string('x', 16), "abcd12\n", "abcd 12", "ภาษาไทย123", "abcd'1", "abcd/1", "abcd\\1", "abcd:1", "abcd;1", "abcd,1", "abcd\"1" }) Check(RegistrationRules.Validate("user", p, p) is not null, "invalid password shape " + p.Length);
        Check(RegistrationRules.Validate("user", "abcdef", "abcdef") is null, "six password chars accepted");
        Check(RegistrationRules.Validate("user", new string('x', 15), new string('x', 15)) is null, "fifteen password chars accepted");
        Check(RegistrationRules.Validate("user", "Abc!123", "abc!123") is not null, "confirmation case sensitive");
        foreach (string uri in new[] { "http://localhost:8443", "https://user:pass@localhost", "https://localhost/path", "https://localhost/?q=x", "https://localhost/#x", "file:///c:/x" })
        { try { _ = new RegistrationConfig(uri).EndpointUri(); } catch (RegistrationException) { Checks.Add("config refused unsafe endpoint"); continue; } throw new Exception("config endpoint guard"); }
        Check(Config.EndpointUri().Scheme == "https", "HTTPS loopback accepted without insecure test flag");
        try { _ = new RegistrationConfig("https://localhost", "00").EndpointUri(); throw new Exception("bad pin accepted"); } catch (RegistrationException) { Checks.Add("invalid pin length rejected"); }
        using var rsa = RSA.Create(2048);
        var req = new CertificateRequest("CN=localhost", rsa, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        var san = new SubjectAlternativeNameBuilder(); san.AddDnsName("localhost"); req.CertificateExtensions.Add(san.Build());
        var now = DateTimeOffset.UtcNow;
        using var cert = req.CreateSelfSigned(now.AddHours(-1), now.AddHours(2));
        string pin = Convert.ToHexString(SHA256.HashData(cert.RawData));
        Check(RegistrationCertificate.Accept(cert, null, SslPolicyErrors.None, "", now), "normal trust accepted without pin");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.RemoteCertificateChainErrors, "", now), "untrusted chain refused without pin");
        Check(RegistrationCertificate.Accept(cert, null, SslPolicyErrors.RemoteCertificateChainErrors, pin, now), "exact SHA256 permits chain-only error");
        Check(RegistrationCertificate.Accept(cert, null, SslPolicyErrors.None, pin.ToLowerInvariant(), now), "lowercase correct pin accepted");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.None, new string('0', 64), now), "wrong pin refused even for standard trust");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.RemoteCertificateNameMismatch, pin, now), "pin never bypasses hostname");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.RemoteCertificateNameMismatch | SslPolicyErrors.RemoteCertificateChainErrors, pin, now), "pin rejects combined hostname-chain errors");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.None, pin, now.AddDays(1)), "expired certificate refused");
        Check(!RegistrationCertificate.Accept(cert, null, SslPolicyErrors.None, pin, now.AddDays(-1)), "not-yet-valid certificate refused");
        Check(!RegistrationCertificate.Accept(null, null, SslPolicyErrors.None, pin, now), "missing certificate refused");
        Check(GameOwner.MatchesGamePath(@"C:\Games\Nage\N-Age-Play.exe", @"c:\games\nage\"), "owner same folder case insensitive");
        Check(!GameOwner.MatchesGamePath(@"C:\Other\N-Age-Play.exe", @"C:\Games\Nage"), "owner other game folder refused");
        Check(!GameOwner.MatchesGamePath(@"C:\Games\Nage\other.exe", @"C:\Games\Nage"), "owner other executable refused");
        string folder = Path.Combine(Path.GetTempPath(), "NageRegisterQa-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(folder);
        try
        {
            File.WriteAllText(Path.Combine(folder, "Nage9-Register.json"), JsonSerializer.Serialize(Config));
            Check(RegistrationConfig.Load(folder).Endpoint == Config.Endpoint, "config read from specified executable folder");
        }
        finally { File.Delete(Path.Combine(folder, "Nage9-Register.json")); Directory.Delete(folder); }
    }

    private static async Task Api()
    {
        using (var handler = new Handler(async (r, ct) =>
        {
            Check(r.RequestUri!.Scheme == "https" && r.RequestUri.Host == "localhost", "API keeps endpoint origin");
            if (r.Method == HttpMethod.Get) { Check(r.RequestUri.AbsolutePath == "/api/csrf", "CSRF requested before signup"); return Json(HttpStatusCode.OK, "{\"token\":\"synthetic-token\"}"); }
            Check(r.Method == HttpMethod.Post && r.RequestUri.AbsolutePath == "/api/register", "public register POST only");
            Check(r.Headers.GetValues("Origin").Single() == "https://localhost:18443", "exact Origin includes port");
            Check(r.Headers.GetValues("X-CSRF-TOKEN").Single() == "synthetic-token", "CSRF token attached");
            using var body = JsonDocument.Parse(await r.Content!.ReadAsStringAsync(ct));
            Check(body.RootElement.GetProperty("login").GetString() == "qa_user", "login sent as JSON field");
            Check(body.RootElement.GetProperty("confirmPassword").GetString() == "Synthetic!1", "confirmation sent to API");
            Check(body.RootElement.GetProperty("website").GetString() == "", "honeypot empty");
            Check(body.RootElement.EnumerateObject().Count() == 4, "no SQL or admin fields in signup request");
            return Json(HttpStatusCode.OK, "{\"message\":\"สมัครสำเร็จ\"}");
        }))
        using (var api = new RegistrationClient(Config, handler))
        { Check(await api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default) == "สมัครสำเร็จ", "Thai successful API message"); Check(handler.Calls == 2, "signup uses two requests only"); }
        using (var handler = new Handler((_, _) => throw new Exception("invalid input made network request")))
        using (var api = new RegistrationClient(Config, handler))
        { await Reject(() => api.RegisterAsync("xx", "Synthetic!1", "Synthetic!1", default), "invalid local fields block HTTP"); Check(handler.Calls == 0, "local validation sends no password"); }
        foreach (var (status, body, name) in new[] {
            (HttpStatusCode.OK,"{}","missing CSRF token"), (HttpStatusCode.OK,"{\"token\":\"bad\\r\\nheader\"}","header injection token"),
            (HttpStatusCode.OK,"{\"token\":\"bad\\u0E01nonascii\"}","non-ASCII CSRF token rejected"),
            (HttpStatusCode.OK,"{\"token\":\"bad space\"}","space in CSRF token rejected"),
            (HttpStatusCode.Forbidden,"{\"error\":\"แบบฟอร์มหมดอายุ\"}","CSRF HTTP refusal"),
            (HttpStatusCode.OK,"not JSON","malformed CSRF response"),
            (HttpStatusCode.Found,"{\"message\":\"redirect\"}","redirect not accepted as success") })
        {
            using var handler = new Handler((_, _) => Task.FromResult(Json(status, body)));
            using var api = new RegistrationClient(Config, handler);
            await Reject(() => api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default), name);
            Check(handler.Calls == 1, name + " stops before password POST");
        }
        using (var handler = new Handler((r, _) => Task.FromResult(r.Method == HttpMethod.Get
            ? Json(HttpStatusCode.OK, "{\"token\":\"ok-ascii-token\"}")
            : Json(HttpStatusCode.OK, "{\"message\":\"\\u202Eสมัคร\\u200F\\tสำเร็จ\\u2066\\u0007\"}"))))
        using (var api = new RegistrationClient(Config, handler))
        {
            Check(await api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default) == "สมัครสำเร็จ",
                "bidi and control chars stripped from server message");
        }
        foreach (var status in new[] { HttpStatusCode.Conflict, HttpStatusCode.TooManyRequests, HttpStatusCode.ServiceUnavailable, HttpStatusCode.Forbidden })
        {
            using var handler = new Handler((r, _) => Task.FromResult(r.Method == HttpMethod.Get ? Json(HttpStatusCode.OK,"{\"token\":\"ok\"}") : Json(status,"{\"error\":\"ข้อความปฏิเสธตัวอย่าง\"}")));
            using var api = new RegistrationClient(Config, handler);
            try { await api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default); throw new Exception("HTTP refusal accepted"); }
            catch (RegistrationException e) { Check(e.Message == "ข้อความปฏิเสธตัวอย่าง", "Thai error preserved for HTTP " + (int)status); }
        }
        using (var handler = new Handler((_, _) => Task.FromResult(Json(HttpStatusCode.OK, "{\"token\":\"" + new string('x', RegistrationClient.MaximumResponseBytes) + "\"}"))))
        using (var api = new RegistrationClient(Config, handler))
        { await Reject(() => api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default), "oversized response bounded"); Check(handler.Calls == 1, "oversized response blocks signup POST"); }
        using (var handler = new Handler((_, _) => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
            { Content = new UnknownLengthContent(Encoding.UTF8.GetBytes(new string('x', RegistrationClient.MaximumResponseBytes + 4096))) })))
        using (var api = new RegistrationClient(Config, handler))
        { await Reject(() => api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default), "unknown-length streamed response bounded"); }
        using (var handler = new Handler((_, _) => Task.FromResult(new HttpResponseMessage(HttpStatusCode.TooManyRequests) { Content = new StringContent("") })))
        using (var api = new RegistrationClient(Config, handler))
        {
            try { await api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", default); throw new Exception("empty 429 accepted"); }
            catch (RegistrationException e) { Check(e.Message.Contains("ถี่เกินไป"), "empty rate-limit response gives useful Thai message"); }
        }
        using (var handler = new Handler(async (_, ct) => { await Task.Delay(Timeout.Infinite, ct); return Json(HttpStatusCode.OK, "{}"); }))
        using (var api = new RegistrationClient(Config, handler))
        using (var cts = new CancellationTokenSource(30))
        {
            try { await api.RegisterAsync("qa_user", "Synthetic!1", "Synthetic!1", cts.Token); throw new Exception("cancel ignored"); }
            catch (OperationCanceledException) { Checks.Add("caller cancellation aborts in-flight request"); }
        }
    }

    private static T Control<T>(Form form, string name) where T : System.Windows.Forms.Control => form.Controls.Find(name, true).OfType<T>().Single();
    private static void Ui(string output)
    {
        Application.EnableVisualStyles();
        using var handler = new Handler((r, _) => Task.FromResult(r.Method == HttpMethod.Get
            ? Json(HttpStatusCode.OK, "{\"token\":\"offscreen-fake-token\"}")
            : Json(HttpStatusCode.OK, "{\"message\":\"สมัครสำเร็จ ใช้บัญชีและรหัสผ่านที่ตั้งไว้เข้าเกมได้เลย บัญชีใช้เงื่อนไขอายุเดิมของเซิร์ฟเวอร์\"}")));
        using var api = new RegistrationClient(Config, handler);
        using var form = new RegistrationForm(api) { StartPosition = FormStartPosition.Manual, Location = new Point(-20000, -20000), ShowInTaskbar = false };
        form.Show(); Application.DoEvents();
        Check(Control<TextBox>(form,"RegistrationPassword").UseSystemPasswordChar && Control<TextBox>(form,"RegistrationConfirm").UseSystemPasswordChar, "both password fields masked");
        Check(Control<TextBox>(form,"RegistrationLogin").MaxLength == 15, "login length capped in form");
        Snapshot(form, Path.Combine(output, "01-registration.png"));
        form.PresentMessage("ชื่อบัญชีนี้ถูกใช้แล้ว กรุณาเลือกชื่ออื่น", false);
        Snapshot(form, Path.Combine(output, "02-validation.png"));
        Check(handler.Calls == 0, "initial/error UI previews perform zero HTTP calls");
        form.Size = form.MinimumSize;
        Control<TextBox>(form,"RegistrationLogin").Text = "preview_user";
        Control<TextBox>(form,"RegistrationPassword").Text = "Synthetic!1";
        Control<TextBox>(form,"RegistrationConfirm").Text = "Synthetic!1";
        Task task = form.SubmitAsync();
        while (!task.IsCompleted) { Application.DoEvents(); Thread.Sleep(5); }
        task.GetAwaiter().GetResult();
        Check(Control<TextBox>(form,"RegistrationPassword").Text.Length == 0 && Control<TextBox>(form,"RegistrationConfirm").Text.Length == 0, "successful form clears both password inputs");
        Check(!Control<TextBox>(form,"RegistrationLogin").Enabled && Control<Button>(form,"RegistrationSubmit").Text.Contains("สมัครสำเร็จ"), "successful form offers return to game and prevents second signup");
        Snapshot(form, Path.Combine(output, "03-minimum-success.png"));
        Check(handler.Calls == 2, "success UI uses isolated fake handler only");
        form.Close();
        CancelInFlight();
    }

    // Regression: the cancel/return button must only cancel an in-flight request (never close
    // the form, including the modal ShowDialog case) and must close the form only when idle.
    private static void CancelInFlight()
    {
        using var handler = new Handler(async (r, token) =>
        {
            if (r.Method == HttpMethod.Get) return Json(HttpStatusCode.OK, "{\"token\":\"offscreen-fake-token\"}");
            await Task.Delay(Timeout.Infinite, token);
            throw new InvalidOperationException("unreachable");
        });
        using var api = new RegistrationClient(Config, handler);
        using var form = new RegistrationForm(api) { StartPosition = FormStartPosition.Manual, Location = new Point(-20000, -20000), ShowInTaskbar = false };
        form.Show(); Application.DoEvents();
        var cancel = Control<Button>(form, "RegistrationCancel");
        Check(cancel.DialogResult == DialogResult.None, "cancel button has no DialogResult so a modal form is not auto-closed");
        Control<TextBox>(form, "RegistrationLogin").Text = "cancel_user";
        Control<TextBox>(form, "RegistrationPassword").Text = "Synthetic!1";
        Control<TextBox>(form, "RegistrationConfirm").Text = "Synthetic!1";
        Task task = form.SubmitAsync();
        var wait = System.Diagnostics.Stopwatch.StartNew();
        while (!form.Busy && wait.ElapsedMilliseconds < 5000) { Application.DoEvents(); Thread.Sleep(5); }
        Check(form.Busy, "registration request is in flight before cancel");
        cancel.PerformClick();
        wait.Restart();
        while (!task.IsCompleted && wait.ElapsedMilliseconds < 5000) { Application.DoEvents(); Thread.Sleep(5); }
        Check(task.IsCompleted, "cancel aborts the in-flight registration request");
        Check(!form.IsDisposed && form.Visible && !form.Busy, "cancel during request keeps the form open");
        Check(Control<TextBox>(form, "RegistrationStatus").Text.Contains("ยกเลิก"), "cancel during request reports cancellation");
        cancel.PerformClick(); Application.DoEvents();
        Check(form.IsDisposed || !form.Visible, "cancel while idle closes the form");
    }

    private static void Snapshot(Form form, string path)
    {
        form.PerformLayout(); form.Refresh(); Application.DoEvents();
        using var image = new Bitmap(form.Width, form.Height);
        form.DrawToBitmap(image, new Rectangle(Point.Empty, image.Size)); image.Save(path);
        foreach (string name in new[] {"RegistrationLogin","RegistrationPassword","RegistrationConfirm","RegistrationSubmit","RegistrationCancel","RegistrationStatus"})
        {
            var c = Control<System.Windows.Forms.Control>(form,name);
            var rect = form.RectangleToClient(c.RectangleToScreen(c.ClientRectangle));
            Check(c.Visible && rect.Width >= 80 && rect.Height >= 20 && form.ClientRectangle.Contains(rect), "visible in-window control " + name);
        }
    }

    private static async Task<int> Integration(string configPath, string login)
    {
        var config = JsonSerializer.Deserialize<RegistrationConfig>(File.ReadAllText(configPath))!;
        Uri endpoint = config.EndpointUri();
        if (!endpoint.IsLoopback) throw new Exception("integration fixture must be HTTPS loopback");
        using var api = new RegistrationClient(config);
        _ = await api.RegisterAsync(login, "Synthetic!1", "Synthetic!1", default);
        bool duplicate = false;
        try { await api.RegisterAsync(login, "Synthetic!1", "Synthetic!1", default); }
        catch (RegistrationException e) { duplicate = e.Message.Contains("ถูกใช้แล้ว", StringComparison.Ordinal); }
        Check(duplicate, "real HTTPS API refuses duplicate after successful signup");
        Console.WriteLine(JsonSerializer.Serialize(new { passed = true, checks = Checks.Count, endpoint = endpoint.Authority,
            createdLogin = login, cookieCsrfOrigin = "accepted by actual server middleware", passwordLogged = false }));
        return 0;
    }
}
