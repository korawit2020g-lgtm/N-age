using System.Text.Json;
using System.Text.RegularExpressions;

namespace Nage9Launcher;

internal sealed class LauncherConfig
{
    private static readonly Regex Hex64 = new("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);

    public string ServerName { get; set; } = "N-Station • N-age 9.0";
    public string ServerSubtitle { get; set; } = "เซิร์ฟเวอร์ภาษาไทย 16:9 (1280x720)";
    public string ServerHost { get; set; } = "192.168.1.13";
    public int GameLoginPort { get; set; } = 300;
    public int GameAgentPort { get; set; } = 100;
    public string WebUrl { get; set; } = "https://192.168.1.13:8443";
    public string GatewayUrl { get; set; } = "https://192.168.1.13:8444";
    public string CertificateSha256 { get; set; } = "";
    public string NormalGameExe { get; set; } = "N-Age-Play.normal-192.exe";
    public string NormalGameArgs { get; set; } = "1 0";
    public string OfflineShopExe { get; set; } = "Nage9-Offline-Shop.exe";
    public string OfflineGameExe { get; set; } = "N-Age-Play.exe";
    public string RegisterExe { get; set; } = "Nage9-Register.exe";
    public string GuideFile { get; set; } = "อ่านก่อนเข้าเกม.txt";
    public string PatchManifestUrl { get; set; } = "";
    public string WebsiteUrl { get; set; } = "";
    public string DiscordUrl { get; set; } = "";
    public string Announcement { get; set; } =
        "เข้าเล่นปกติหรือเปิดหลายจอ กด \"เข้าเกม (โหมดปกติ)\" | ตั้งร้านขายของปิดจอรอขาย กด \"ร้านค้าออฟไลน์\"";

    public static LauncherConfig LoadFromDirectory(string baseDir)
    {
        var path = Path.Combine(baseDir, "Nage9-Launcher.json");
        LauncherConfig cfg;
        if (File.Exists(path))
        {
            var raw = File.ReadAllText(path);
            cfg = JsonSerializer.Deserialize<LauncherConfig>(raw, new JsonSerializerOptions
            {
                PropertyNameCaseInsensitive = true,
                ReadCommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true
            }) ?? new LauncherConfig();
        }
        else
        {
            cfg = new LauncherConfig();
        }

        // Fall back to sibling Nage9-Register.json if cert pin or web URL is omitted
        if (string.IsNullOrWhiteSpace(cfg.CertificateSha256))
        {
            var regPath = Path.Combine(baseDir, "Nage9-Register.json");
            if (File.Exists(regPath))
            {
                try
                {
                    using var doc = JsonDocument.Parse(File.ReadAllText(regPath));
                    if (doc.RootElement.TryGetProperty("CertificateSha256", out var pin) &&
                        pin.ValueKind == JsonValueKind.String &&
                        !string.IsNullOrWhiteSpace(pin.GetString()))
                    {
                        cfg.CertificateSha256 = pin.GetString()!.Trim();
                    }
                    if (string.IsNullOrWhiteSpace(cfg.WebUrl) &&
                        doc.RootElement.TryGetProperty("Endpoint", out var ep) &&
                        ep.ValueKind == JsonValueKind.String)
                    {
                        cfg.WebUrl = ep.GetString()!.Trim();
                    }
                }
                catch
                {
                    // Ignore unreadable sibling config; Validate() will report any fatal issue
                }
            }
        }

        cfg.Validate();
        return cfg;
    }

    public void Validate()
    {
        if (string.IsNullOrWhiteSpace(ServerName)) ServerName = "N-age 9.0";
        ServerHost = (ServerHost ?? "").Trim();
        if (string.IsNullOrWhiteSpace(ServerHost) || ServerHost.Contains('/') || ServerHost.Contains('\\') || ServerHost.Contains(' '))
        {
            throw new InvalidOperationException("ค่า ServerHost ใน Nage9-Launcher.json ไม่ถูกต้อง");
        }

        if (GameLoginPort is < 1 or > 65535) throw new InvalidOperationException("GameLoginPort ต้องอยู่ระหว่าง 1-65535");
        if (GameAgentPort is < 1 or > 65535) throw new InvalidOperationException("GameAgentPort ต้องอยู่ระหว่าง 1-65535");

        ValidateHttpsUrl(WebUrl, nameof(WebUrl), allowEmpty: true);
        ValidateHttpsUrl(GatewayUrl, nameof(GatewayUrl), allowEmpty: true);
        ValidateHttpsUrl(PatchManifestUrl, nameof(PatchManifestUrl), allowEmpty: true);
        ValidateHttpOrHttpsUrl(WebsiteUrl, nameof(WebsiteUrl), allowEmpty: true);
        ValidateHttpOrHttpsUrl(DiscordUrl, nameof(DiscordUrl), allowEmpty: true);

        CertificateSha256 = NormalizeHex(CertificateSha256);
        if (!string.IsNullOrEmpty(CertificateSha256) && !Hex64.IsMatch(CertificateSha256))
        {
            throw new InvalidOperationException("CertificateSha256 ต้องเป็นเลขฐานสิบหก 64 ตัวอักษร");
        }

        ValidateLocalFileName(NormalGameExe, nameof(NormalGameExe));
        ValidateLocalFileName(OfflineShopExe, nameof(OfflineShopExe));
        ValidateLocalFileName(OfflineGameExe, nameof(OfflineGameExe));
        ValidateLocalFileName(RegisterExe, nameof(RegisterExe));
        if (!string.IsNullOrWhiteSpace(GuideFile)) ValidateLocalFileName(GuideFile, nameof(GuideFile));
    }

    public static string NormalizeHex(string? value)
    {
        if (string.IsNullOrWhiteSpace(value)) return "";
        return value.Trim().Replace(":", "").Replace(" ", "").ToLowerInvariant();
    }

    public static void ValidateLocalFileName(string? name, string fieldName)
    {
        if (string.IsNullOrWhiteSpace(name))
        {
            throw new InvalidOperationException($"{fieldName} ห้ามว่าง");
        }
        var trimmed = name.Trim();
        if (Path.IsPathRooted(trimmed) || trimmed.Contains("..") || trimmed.Contains('/') || trimmed.Contains('\\'))
        {
            throw new InvalidOperationException($"{fieldName} ต้องเป็นชื่อไฟล์ภายในโฟลเดอร์เกมเท่านั้น ({trimmed})");
        }
    }

    private static void ValidateHttpsUrl(string? raw, string fieldName, bool allowEmpty)
    {
        if (string.IsNullOrWhiteSpace(raw))
        {
            if (allowEmpty) return;
            throw new InvalidOperationException($"{fieldName} ห้ามว่าง");
        }
        if (!Uri.TryCreate(raw.Trim(), UriKind.Absolute, out var uri) ||
            !string.Equals(uri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"{fieldName} ต้องขึ้นต้นด้วย https:// เท่านั้น");
        }
    }

    private static void ValidateHttpOrHttpsUrl(string? raw, string fieldName, bool allowEmpty)
    {
        if (string.IsNullOrWhiteSpace(raw))
        {
            if (allowEmpty) return;
            throw new InvalidOperationException($"{fieldName} ห้ามว่าง");
        }
        if (!Uri.TryCreate(raw.Trim(), UriKind.Absolute, out var uri) ||
            (!string.Equals(uri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase) &&
             !string.Equals(uri.Scheme, Uri.UriSchemeHttp, StringComparison.OrdinalIgnoreCase)))
        {
            throw new InvalidOperationException($"{fieldName} ต้องเป็นลิงก์ http:// หรือ https:// เท่านั้น");
        }
    }
}
