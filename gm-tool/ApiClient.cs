using System.Net;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace NageGmTool;

public sealed class ApiException(int status, string message) : Exception(message)
{
    public int Status { get; } = status;
}

public sealed class ApiClient : IDisposable
{
    readonly HttpClient? http;
    readonly DirectSqlSession? direct;
    string csrf = "";
    public Uri Server { get; }
    public string UserName { get; private set; } = "";
    public string Role { get; private set; } = "";
    public bool Testing { get; private set; }
    public bool CanEdit => Role is "owner" or "editor";
    public bool IsOwner => Role == "owner";
    public bool IsDirectSql => direct != null;
    public string ConnectionLabel { get; } = "";

    public static Uri ValidateServer(string address)
    {
        if (!Uri.TryCreate(address.Trim(), UriKind.Absolute, out var u) ||
            u.UserInfo != "" || u.AbsolutePath != "/" || u.Query != "" || u.Fragment != "" ||
            !(u.Scheme == "https" || u.Scheme == "http" && u.IsLoopback))
            throw new ArgumentException("ระบุ HTTPS ของเซิร์ฟเวอร์ เช่น https://140.99.98.145:8443 (HTTP ใช้ได้เฉพาะ localhost)");
        return u;
    }
    public static bool AcceptCertificate(X509Certificate2? certificate, SslPolicyErrors errors, byte[] pin, DateTime nowUtc)
    {
        if (certificate == null || (errors & ~SslPolicyErrors.RemoteCertificateChainErrors) != 0 ||
            nowUtc < certificate.NotBefore.ToUniversalTime() || nowUtc > certificate.NotAfter.ToUniversalTime()) return false;
        return CryptographicOperations.FixedTimeEquals(SHA256.HashData(certificate.RawData), pin);
    }
    public ApiClient(string address, string? certificateFile = null, string? expectedSha256 = null)
    {
        Server = ValidateServer(address);
        ConnectionLabel = Server.ToString();
        var handler = new HttpClientHandler { CookieContainer = new CookieContainer(), AllowAutoRedirect = false };
        byte[]? pin = null;
        if (!string.IsNullOrWhiteSpace(certificateFile))
        {
            using var cert = X509CertificateLoader.LoadCertificateFromFile(certificateFile);
            pin = SHA256.HashData(cert.RawData);
            if (expectedSha256 != null)
            {
                var expectedPin = ParseSha256Pin(expectedSha256);
                if (expectedPin == null || !CryptographicOperations.FixedTimeEquals(pin, expectedPin))
                    throw new ArgumentException("ไฟล์ใบรับรองเปลี่ยนไป กรุณาเลือกและตรวจลายนิ้วมือใหม่ใน GMToolConfig");
            }
        }
        else if (!string.IsNullOrWhiteSpace(expectedSha256))
        {
            pin = ParseSha256Pin(expectedSha256) ?? throw new ArgumentException("ลายนิ้วมือ SHA-256 ของใบรับรองไม่ถูกต้อง");
        }
        if (pin != null)
        {
            var pinnedHash = pin;
            handler.ServerCertificateCustomValidationCallback = (_, presented, _, errors) => AcceptCertificate(presented, errors, pinnedHash, DateTime.UtcNow);
        }
        http = new HttpClient(handler) { BaseAddress = Server, Timeout = TimeSpan.FromSeconds(25), MaxResponseContentBufferSize = 2 * 1024 * 1024 };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("Nage9-GMTool/3.3");
    }
    public ApiClient(string address, byte[] certificatePin)
    {
        ArgumentNullException.ThrowIfNull(certificatePin);
        if (certificatePin.Length != 32) throw new ArgumentException("ลายนิ้วมือ SHA-256 ต้องยาว 32 ไบต์", nameof(certificatePin));
        Server = ValidateServer(address);
        ConnectionLabel = Server.ToString();
        var pinnedHash = (byte[])certificatePin.Clone();
        var handler = new HttpClientHandler
        {
            CookieContainer = new CookieContainer(),
            AllowAutoRedirect = false,
            ServerCertificateCustomValidationCallback = (_, presented, _, errors) => AcceptCertificate(presented, errors, pinnedHash, DateTime.UtcNow)
        };
        http = new HttpClient(handler) { BaseAddress = Server, Timeout = TimeSpan.FromSeconds(25), MaxResponseContentBufferSize = 2 * 1024 * 1024 };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("Nage9-GMTool/3.3");
    }
    static byte[]? ParseSha256Pin(string hex)
    {
        var trimmed = hex.Trim();
        if (trimmed.Length != 64) return null;
        try { return Convert.FromHexString(trimmed); } catch (FormatException) { return null; }
    }
    public ApiClient(ConnectionProfile profile, string sqlPassword, string windowsPassword = "")
    {
        if (profile.Mode != "DirectSql") throw new ArgumentException("เลือกโหมด DirectSql ใน GMToolConfig");
        direct = new DirectSqlSession(profile, sqlPassword, windowsPassword);
        Server = new Uri($"sql://{(profile.Host is "." or "(local)" ? "localhost" : profile.Host)}:{profile.Port}/{profile.GameDatabase}");
        ConnectionLabel = $"SQL {profile.Host}:{profile.Port} · {profile.GameDatabase} / {profile.MemberDatabase}";
    }
    internal ApiClient(NageWeb.WebSettings isolatedSettings)
    {
        direct = new DirectSqlSession(isolatedSettings); Server = new Uri("sql://localhost:1290/" + isolatedSettings.GameDatabase); ConnectionLabel = "SQL Direct · isolated QA";
    }
    internal ApiClient(HttpMessageHandler isolatedHandler)
    {
        Server=new Uri("http://localhost/");ConnectionLabel="Isolated read-only transport test";
        http=new HttpClient(isolatedHandler){BaseAddress=Server,Timeout=TimeSpan.FromSeconds(10)};
    }
    public async Task<JsonNode> Send(string path, string method = "GET", object? body = null)
    {
        if (direct != null)
        {
            try { return await Task.Run(() => direct.Send(path, method, body)); }
            catch (ApiException e) when (e.Status == 401) { UserName = ""; Role = ""; throw; }
        }
        if (!path.StartsWith("/api/", StringComparison.Ordinal)) throw new ArgumentException("Unsupported API path");
        using var request = new HttpRequestMessage(new HttpMethod(method), path);
        if (method != "GET")
        {
            request.Headers.Add("Origin", Server.GetLeftPart(UriPartial.Authority));
            request.Headers.Add("X-CSRF-TOKEN", csrf);
            request.Content = new StringContent(JsonSerializer.Serialize(body), Encoding.UTF8, "application/json");
        }
        using var response = await http!.SendAsync(request);
        var text = await response.Content.ReadAsStringAsync();
        JsonNode? data;
        try { data = JsonNode.Parse(text); } catch (JsonException) { data = null; }
        if (!response.IsSuccessStatusCode)
        {
            if (response.StatusCode == HttpStatusCode.Unauthorized) { UserName = ""; Role = ""; }
            throw new ApiException((int)response.StatusCode, data?["error"]?.ToString() ?? ((int)response.StatusCode switch
            {
                401 => "การเข้าสู่ระบบหมดอายุ กรุณาเข้าสู่ระบบใหม่",
                403 => "บัญชีนี้ไม่มีสิทธิ์ทำรายการ",
                429 => "ทำรายการถี่เกินไป กรุณารอสักครู่",
                _ => "เซิร์ฟเวอร์ตอบกลับไม่สำเร็จ (HTTP " + (int)response.StatusCode + ")"
            }));
        }
        return data ?? throw new ApiException(502, "ข้อมูลตอบกลับไม่ใช่ JSON ของ Nage9 Web Admin");
    }
    public async Task Login(string name, string password)
    {
        if (direct != null)
        {
            await Task.Run(() => direct.Login(name, password));
            UserName = direct.UserName; Role = direct.Role; Testing = direct.Testing; return;
        }
        csrf = (await Send("/api/csrf"))["token"]!.ToString();
        await Send("/api/admin/login", "POST", new { userName = name, password });
        var me = await Send("/api/admin/me");
        UserName = me["name"]!.ToString(); Role = me["role"]!.ToString(); Testing = me["testing"]!.GetValue<bool>();
        csrf = (await Send("/api/csrf"))["token"]!.ToString();
    }
    public async Task Logout()
    {
        if (direct != null) { direct.Logout(); UserName = ""; Role = ""; return; }
        try { if (UserName != "") await Send("/api/admin/logout", "POST", new { }); }
        finally { UserName = ""; Role = ""; csrf = ""; }
    }
    public async Task RequirePackedFeatures()
    {
        try { var c=await Send("/api/admin/capabilities"); if(c["version"]!.GetValue<int>()<2)throw new InvalidOperationException("ต้องอัปเดตระบบหลังบ้านเป็นรุ่น 2 ก่อนใช้ไอเทมและสกิล"); }
        catch(ApiException e) when(e.Status==404){throw new InvalidOperationException("ระบบหลังบ้านยังเป็นรุ่นเดิม ให้อัปเดตชุด Server-Setup และรัน 1-Setup-Web.cmd อีกครั้ง โดยคง settings.json และโฟลเดอร์ data เดิม");}
    }
    public void Dispose() { direct?.Dispose(); http?.Dispose(); }
}
