using System.Net;
using System.Net.Http.Json;
using System.Net.Security;
using System.Reflection;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageRegister;

internal sealed record RegistrationConfig(string Endpoint, string CertificateSha256 = "")
{
    public Uri EndpointUri()
    {
        if (!Uri.TryCreate(Endpoint, UriKind.Absolute, out var uri) || uri.Scheme != Uri.UriSchemeHttps ||
            uri.UserInfo.Length != 0 || uri.Query.Length != 0 || uri.Fragment.Length != 0 || uri.AbsolutePath != "/")
            throw new RegistrationException("ที่อยู่สมัครสมาชิกต้องเป็น HTTPS ของเซิร์ฟเวอร์ เช่น https://140.99.98.145:8443");
        if (!string.IsNullOrEmpty(CertificateSha256) && !Regex.IsMatch(CertificateSha256, "\\A[0-9A-Fa-f]{64}\\z"))
            throw new RegistrationException("ค่า CertificateSha256 ในไฟล์ตั้งค่าต้องเป็นเลขฐานสิบหก 64 ตัว");
        return uri;
    }

    internal const string DefaultEmbeddedEndpoint = "https://140.99.98.179:8443";
    internal const string DefaultEmbeddedCertSha256 = "7a62befb7096f8145a5fe279f0ec3cfabcb8271e55c867beeb750cb51e476f29";

    private static string GetMetadata(string key, string fallback)
    {
        foreach (var attr in typeof(RegistrationConfig).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>())
        {
            if (string.Equals(attr.Key, key, StringComparison.OrdinalIgnoreCase) &&
                !string.IsNullOrWhiteSpace(attr.Value))
            {
                return attr.Value.Trim();
            }
        }
        return fallback;
    }

    public static RegistrationConfig LoadEmbedded()
    {
        var config = new RegistrationConfig(
            Endpoint: GetMetadata("Nage9.RegisterEndpoint", DefaultEmbeddedEndpoint),
            CertificateSha256: GetMetadata("Nage9.CertificateSha256", DefaultEmbeddedCertSha256));
        _ = config.EndpointUri();
        return config;
    }

    public static RegistrationConfig Load(string? directory = null)
    {
        string path = Path.Combine(directory ?? AppContext.BaseDirectory, "Nage9-Register.json");
        try
        {
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (stream.Length > 16 * 1024) throw new RegistrationException("ไฟล์ตั้งค่าสมัครสมาชิกมีขนาดไม่ถูกต้อง");
            var config = JsonSerializer.Deserialize<RegistrationConfig>(stream,
                new JsonSerializerOptions { PropertyNameCaseInsensitive = true, MaxDepth = 8 })
                ?? throw new RegistrationException("ไฟล์ตั้งค่าสมัครสมาชิกว่างเปล่า");
            _ = config.EndpointUri();
            return config;
        }
        catch (RegistrationException) { throw; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        { throw new RegistrationException("อ่าน Nage9-Register.json ข้างโปรแกรมไม่สำเร็จ กรุณาขอไฟล์ Client ชุดล่าสุดจากผู้ดูแล"); }
    }
}

internal sealed class RegistrationException(string message) : Exception(message);

internal static class RegistrationRules
{
    public static string? Validate(string login, string password, string confirm)
    {
        if (!Regex.IsMatch(login, "\\A[A-Za-z0-9_]{3,15}\\z"))
            return "ชื่อบัญชีต้องเป็น A–Z, a–z, 0–9 หรือ _ จำนวน 3–15 ตัว";
        if (!Regex.IsMatch(password, @"\A[A-Za-z0-9!@#$%^&*()_+\-=.?]{6,15}\z"))
            return "รหัสผ่านต้องมี 6–15 ตัว ใช้ภาษาอังกฤษ ตัวเลข หรือ !@#$%^&*()_+-=.?";
        return password == confirm ? null : "รหัสผ่านยืนยันไม่ตรงกัน";
    }
}

internal static class RegistrationCertificate
{
    public static bool Accept(X509Certificate2? certificate, X509Chain? chain, SslPolicyErrors errors,
        string pin, DateTimeOffset now)
    {
        if (certificate is null || (errors & (SslPolicyErrors.RemoteCertificateNameMismatch |
            SslPolicyErrors.RemoteCertificateNotAvailable)) != 0) return false;
        if (now.UtcDateTime < certificate.NotBefore.ToUniversalTime() ||
            now.UtcDateTime > certificate.NotAfter.ToUniversalTime()) return false;
        if (string.IsNullOrEmpty(pin)) return errors == SslPolicyErrors.None;
        if (!Regex.IsMatch(pin, "\\A[0-9A-Fa-f]{64}\\z")) return false;
        byte[] expected = Convert.FromHexString(pin);
        if (!CryptographicOperations.FixedTimeEquals(expected, SHA256.HashData(certificate.RawData))) return false;
        // A matching configured pin permits an untrusted chain, never a name/date mismatch.
        // Explicit revocation is also refused even when the exact certificate was pinned.
        if (chain?.ChainStatus.Any(s => (s.Status & X509ChainStatusFlags.Revoked) != 0) == true) return false;
        return errors == SslPolicyErrors.None || errors == SslPolicyErrors.RemoteCertificateChainErrors;
    }
}

internal sealed class RegistrationClient : IDisposable
{
    internal const int MaximumResponseBytes = 64 * 1024;
    private readonly HttpClient client;
    private readonly Uri endpoint;
    public string Server => endpoint.Authority;

    public RegistrationClient(RegistrationConfig config, HttpMessageHandler? testHandler = null)
    {
        endpoint = config.EndpointUri();
        HttpMessageHandler handler = testHandler ?? new HttpClientHandler
        {
            AllowAutoRedirect = false,
            UseCookies = true,
            CookieContainer = new CookieContainer(),
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
            MaxResponseHeadersLength = 16,
            CheckCertificateRevocationList = true,
            ServerCertificateCustomValidationCallback = (_, cert, chain, errors) =>
                RegistrationCertificate.Accept(cert, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow)
        };
        client = new HttpClient(handler, disposeHandler: true) { Timeout = TimeSpan.FromSeconds(25) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Nage9-Register/1.0");
    }

    public async Task<string> RegisterAsync(string login, string password, string confirm, CancellationToken cancellationToken)
    {
        string? invalid = RegistrationRules.Validate(login, password, confirm);
        if (invalid is not null) throw new RegistrationException(invalid);
        try
        {
            using var csrfRequest = new HttpRequestMessage(HttpMethod.Get, new Uri(endpoint, "/api/csrf"));
            using var csrfResponse = await client.SendAsync(csrfRequest, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
            using var csrf = await ReadJson(csrfResponse, cancellationToken);
            if (!csrfResponse.IsSuccessStatusCode) throw Failure(csrfResponse.StatusCode, csrf.RootElement);
            string? token = StringValue(csrf.RootElement, "token", 8192);
            if (string.IsNullOrWhiteSpace(token) || token.Any(c => c < 0x21 || c > 0x7E))
                throw new RegistrationException("รับแบบฟอร์มสมัครสมาชิกไม่สำเร็จ กรุณาลองใหม่");
            using var request = new HttpRequestMessage(HttpMethod.Post, new Uri(endpoint, "/api/register"));
            request.Headers.Add("Origin", endpoint.GetLeftPart(UriPartial.Authority));
            request.Headers.Add("X-CSRF-TOKEN", token);
            request.Content = JsonContent.Create(new { login, password, confirmPassword = confirm, website = "" });
            using var response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
            using var body = await ReadJson(response, cancellationToken);
            if (!response.IsSuccessStatusCode) throw Failure(response.StatusCode, body.RootElement);
            string? rawMessage = StringValue(body.RootElement, "message", 1200);
            string cleanMessage = rawMessage is null ? "" : SanitizeDisplayMessage(rawMessage);
            return string.IsNullOrWhiteSpace(cleanMessage)
                ? "สมัครสำเร็จ ใช้บัญชีและรหัสผ่านที่ตั้งไว้เข้าเกมได้เลย"
                : cleanMessage;
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        { throw new RegistrationException("เซิร์ฟเวอร์ใช้เวลาตอบนานเกินไป กรุณาลองใหม่ภายหลัง"); }
        catch (HttpRequestException)
        { throw new RegistrationException("เชื่อมต่อสมัครสมาชิกไม่ได้ กรุณาตรวจอินเทอร์เน็ตและไฟล์ตั้งค่าจากผู้ดูแล (HTTPS/ใบรับรองต้องถูกต้อง)"); }
        catch (JsonException)
        { throw new RegistrationException("เซิร์ฟเวอร์ตอบข้อมูลสมัครสมาชิกไม่ถูกต้อง กรุณาติดต่อผู้ดูแล"); }
    }

    private static async Task<JsonDocument> ReadJson(HttpResponseMessage response, CancellationToken cancellationToken)
    {
        if (response.Content.Headers.ContentLength > MaximumResponseBytes)
            throw new RegistrationException("ข้อมูลตอบกลับจากเซิร์ฟเวอร์มีขนาดเกินที่กำหนด");
        using var stream = await response.Content.ReadAsStreamAsync(cancellationToken);
        using var buffer = new MemoryStream();
        byte[] block = new byte[4096];
        int length;
        while ((length = await stream.ReadAsync(block, cancellationToken)) != 0)
        {
            if (buffer.Length + length > MaximumResponseBytes)
                throw new RegistrationException("ข้อมูลตอบกลับจากเซิร์ฟเวอร์มีขนาดเกินที่กำหนด");
            buffer.Write(block, 0, length);
        }
        if (buffer.Length == 0)
        {
            if (!response.IsSuccessStatusCode) throw Failure(response.StatusCode, default);
            throw new RegistrationException("เซิร์ฟเวอร์ไม่ส่งผลสมัครสมาชิก กรุณาลองใหม่ภายหลัง");
        }
        try { return JsonDocument.Parse(buffer.ToArray(), new JsonDocumentOptions { MaxDepth = 16 }); }
        catch (JsonException) when (!response.IsSuccessStatusCode)
        { throw Failure(response.StatusCode, default); }
    }

    internal static string SanitizeDisplayMessage(string raw)
    {
        var sb = new StringBuilder(raw.Length);
        foreach (char c in raw)
        {
            if (char.IsControl(c)) continue;
            if (c is (>= '\u202A' and <= '\u202E') or (>= '\u2066' and <= '\u2069') or '\u200E' or '\u200F')
                continue;
            sb.Append(c);
        }
        return sb.ToString().Trim();
    }

    private static string? StringValue(JsonElement root, string property, int maxLength) =>
        root.ValueKind == JsonValueKind.Object && root.TryGetProperty(property, out var value) &&
        value.ValueKind == JsonValueKind.String && value.GetString() is string text && text.Length <= maxLength ? text : null;

    private static RegistrationException Failure(HttpStatusCode status, JsonElement body)
    {
        string fallback = status switch
        {
            HttpStatusCode.Conflict => "ชื่อบัญชีนี้ถูกใช้แล้ว กรุณาเลือกชื่ออื่น",
            HttpStatusCode.TooManyRequests => "สมัครถี่เกินไป กรุณารอสักครู่แล้วลองใหม่",
            HttpStatusCode.Forbidden => "แบบฟอร์มสมัครสมาชิกไม่ผ่านการตรวจสอบ กรุณาปิดแล้วเปิดใหม่",
            _ => "สมัครสมาชิกไม่สำเร็จ กรุณาลองใหม่หรือติดต่อผู้ดูแล"
        };
        string? rawError = StringValue(body, "error", 1200);
        string cleanError = rawError is null ? "" : SanitizeDisplayMessage(rawError);
        return new RegistrationException(string.IsNullOrWhiteSpace(cleanError) ? fallback : cleanError);
    }

    public void Dispose() => client.Dispose();
}
