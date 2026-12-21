using System.Reflection;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageOfflineCompanion;

internal sealed record CompanionConfig(
    string GatewayUrl,
    string CertificateSha256 = "",
    int LocalPort = 17001,
    string GameSha256 = "",
    string TunnelAuthToken = "",
    string Ijl11Sha256 = "")
{
    internal Uri GatewayUri()
    {
        if (!Uri.TryCreate(GatewayUrl, UriKind.Absolute, out var uri) ||
            uri.Scheme != Uri.UriSchemeHttps || uri.UserInfo.Length != 0 ||
            uri.Query.Length != 0 || uri.Fragment.Length != 0 || uri.AbsolutePath != "/")
            throw new CompanionException("ที่อยู่ Server ต้องเป็น HTTPS เช่น https://140.99.98.145:8444");
        if (LocalPort != 17001)
            throw new CompanionException("ชุดทดลองนี้ใช้ LocalPort 17001 ตามไฟล์เข้าเกมที่ตรวจแล้ว กรุณาใช้ไฟล์ตั้งค่าจากชุดเดียวกัน");
        if (CertificateSha256 is null || (!string.IsNullOrEmpty(CertificateSha256) &&
            !Regex.IsMatch(CertificateSha256, "\\A[0-9A-Fa-f]{64}\\z")))
            throw new CompanionException("ค่า CertificateSha256 ต้องว่าง หรือเป็นเลขฐานสิบหก 64 ตัวจากผู้ดูแล");
        if (GameSha256 is null || (!string.IsNullOrEmpty(GameSha256) &&
            !Regex.IsMatch(GameSha256, "\\A[0-9A-Fa-f]{64}\\z")))
            throw new CompanionException("ค่า GameSha256 ต้องว่าง หรือเป็นเลขฐานสิบหก 64 ตัวจากผู้ดูแล");
        if (TunnelAuthToken is null || (!string.IsNullOrEmpty(TunnelAuthToken) &&
            (TunnelAuthToken.Length > 256 || TunnelAuthToken.Any(c => c < 0x21 || c > 0x7E))))
            throw new CompanionException("ค่า TunnelAuthToken ไม่ถูกต้อง กรุณาใช้ไฟล์ตั้งค่าจากผู้ดูแล");
        if (Ijl11Sha256 is null || (!string.IsNullOrEmpty(Ijl11Sha256) &&
            !Regex.IsMatch(Ijl11Sha256, "\\A[0-9A-Fa-f]{64}\\z")))
            throw new CompanionException("ค่า Ijl11Sha256 ต้องว่าง หรือเป็นเลขฐานสิบหก 64 ตัวจากผู้ดูแล");
        return uri;
    }

    internal string EffectiveGameSha256() =>
        string.IsNullOrEmpty(GameSha256) ? NativeGameHost.RequiredGameSha256 : GameSha256;

    internal const string DefaultEmbeddedGatewayUrl = "https://140.99.98.179:8444";
    internal const string DefaultEmbeddedCertSha256 = "7a62befb7096f8145a5fe279f0ec3cfabcb8271e55c867beeb750cb51e476f29";
    internal const string DefaultEmbeddedGameSha256 = "f16a154bd1954029e5578f323b65989b1c9c63afe023fdf84c1a7f78f490e665";

    private static string GetMetadata(string key, string fallback)
    {
        foreach (var attr in typeof(CompanionConfig).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>())
        {
            if (string.Equals(attr.Key, key, StringComparison.OrdinalIgnoreCase) &&
                !string.IsNullOrWhiteSpace(attr.Value))
            {
                return attr.Value.Trim();
            }
        }
        return fallback;
    }

    internal static CompanionConfig LoadEmbedded()
    {
        var config = new CompanionConfig(
            GatewayUrl: GetMetadata("Nage9.GatewayUrl", DefaultEmbeddedGatewayUrl),
            CertificateSha256: GetMetadata("Nage9.CertificateSha256", DefaultEmbeddedCertSha256),
            LocalPort: 17001,
            GameSha256: GetMetadata("Nage9.GameSha256", DefaultEmbeddedGameSha256),
            TunnelAuthToken: GetMetadata("Nage9.TunnelAuthToken", ""));
        _ = config.GatewayUri();
        return config;
    }

    internal static CompanionConfig Load(string? directory = null)
    {
        string path = Path.Combine(directory ?? AppContext.BaseDirectory, "Nage9-Offline-Shop.json");
        try
        {
            if (File.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                throw new CompanionException("ไฟล์ตั้งค่าต้องไม่ใช่ symlink หรือ reparse point");
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (stream.Length > 16 * 1024) throw new CompanionException("ไฟล์ตั้งค่ามีขนาดไม่ถูกต้อง");
            var config = JsonSerializer.Deserialize<CompanionConfig>(stream,
                new JsonSerializerOptions { PropertyNameCaseInsensitive = true, MaxDepth = 8 })
                ?? throw new CompanionException("ไฟล์ตั้งค่าว่างเปล่า");
            _ = config.GatewayUri();
            return config;
        }
        catch (CompanionException) { throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        { throw new CompanionException("อ่าน Nage9-Offline-Shop.json ข้างโปรแกรมไม่ได้ กรุณาขอไฟล์ชุดทดลองจากผู้ดูแลอีกครั้ง"); }
    }
}

internal sealed class CompanionException(string message) : Exception(message);
