using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Nage9Launcher;

internal sealed class LauncherConfig
{
    internal const string DefaultPatchSigningPublicKey = "";
    private static readonly Regex Hex64 = new("^[0-9a-fA-F]{64}$", RegexOptions.Compiled);
    internal static readonly Regex NormalGameArgsPattern = new("^[0-9 ]{0,32}$", RegexOptions.Compiled);
    private static readonly string[] ExeExtensions = [".exe"];
    private static readonly string[] GuideExtensions = [".txt", ".md"];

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
    public string OfflineGameSha256 { get; set; } = "";
    public string RegisterExe { get; set; } = "Nage9-Register.exe";
    public string GuideFile { get; set; } = "อ่านก่อนเข้าเกม.txt";
    public string PatchManifestUrl { get; set; } = "";
    public string PatchSigningPublicKey { get; set; } = "";
    public string WebsiteUrl { get; set; } = "";

    internal string EffectivePatchSigningPublicKey =>
        string.IsNullOrWhiteSpace(PatchSigningPublicKey) ? DefaultPatchSigningPublicKey : PatchSigningPublicKey.Trim();

    internal const string DefaultEmbeddedServerHost = "140.99.98.179";
    internal const string DefaultEmbeddedCertSha256 = "7a62befb7096f8145a5fe279f0ec3cfabcb8271e55c867beeb750cb51e476f29";
    internal const string DefaultEmbeddedOfflineGameSha256 = "f16a154bd1954029e5578f323b65989b1c9c63afe023fdf84c1a7f78f490e665";

    private static string GetMetadata(string key, string fallback)
    {
        var attrs = typeof(LauncherConfig).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>();
        foreach (var attr in attrs)
        {
            if (string.Equals(attr.Key, key, StringComparison.OrdinalIgnoreCase) &&
                !string.IsNullOrWhiteSpace(attr.Value))
            {
                return attr.Value.Trim();
            }
        }
        return fallback;
    }

    public static LauncherConfig LoadEmbedded()
    {
        var host = GetMetadata("Nage9.ServerHost", DefaultEmbeddedServerHost);
        var pin = GetMetadata("Nage9.CertificateSha256", DefaultEmbeddedCertSha256);
        var offlineSha = GetMetadata("Nage9.OfflineGameSha256", DefaultEmbeddedOfflineGameSha256);

        var cfg = new LauncherConfig
        {
            ServerName = "N-Station • N-age 9.0",
            ServerSubtitle = "เซิร์ฟเวอร์ภาษาไทย 16:9 (1280x720)",
            ServerHost = host,
            GameLoginPort = 300,
            GameAgentPort = 100,
            WebUrl = $"https://{host}:8443",
            GatewayUrl = $"https://{host}:8444",
            CertificateSha256 = pin,
            NormalGameExe = "N-Age-Play.normal-192.exe",
            NormalGameArgs = "1 0",
            OfflineShopExe = "Nage9-Offline-Shop.exe",
            OfflineGameExe = "N-Age-Play.exe",
            OfflineGameSha256 = offlineSha,
            RegisterExe = "Nage9-Register.exe",
            GuideFile = "อ่านก่อนเข้าเกม.txt",
            PatchManifestUrl = $"https://{host}:8443/patch/manifest.json",
            WebsiteUrl = $"https://{host}:8443/member",
            DiscordUrl = "",
            Announcement = "เข้าเล่นปกติหรือเปิดหลายจอ กด \"เข้าเกม (โหมดปกติ)\" | ตั้งร้านฝากขาย กด \"ร้านค้าออฟไลน์\" | เติมเงิน เช็กยอดสะสม และซื้อชุดแฟชั่น กด \"เติมเงิน / เว็บมอลล์\""
        };
        cfg.Validate();
        return cfg;
    }
    public string DiscordUrl { get; set; } = "";
    public string Announcement { get; set; } =
        "เข้าเล่นปกติหรือเปิดหลายจอ กด \"เข้าเกม (โหมดปกติ)\" | ตั้งร้านขายของปิดจอรอขาย กด \"ร้านค้าออฟไลน์\"";

    public static LauncherConfig LoadFromDirectory(string baseDir)
    {
        var path = Path.Combine(baseDir, "Nage9-Launcher.json");
        LauncherConfig cfg;
        if (File.Exists(path))
        {
            ClientIntegrity.EnsureNotReparsePoint(path, "Nage9-Launcher.json");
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
                    ClientIntegrity.EnsureNotReparsePoint(regPath, "Nage9-Register.json");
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
        ValidateHttpsOrLoopbackHttpUrl(WebsiteUrl, nameof(WebsiteUrl), allowEmpty: true);
        ValidateHttpsOrLoopbackHttpUrl(DiscordUrl, nameof(DiscordUrl), allowEmpty: true);

        CertificateSha256 = NormalizeHex(CertificateSha256);
        if (!string.IsNullOrEmpty(CertificateSha256) && !Hex64.IsMatch(CertificateSha256))
        {
            throw new InvalidOperationException("CertificateSha256 ต้องเป็นเลขฐานสิบหก 64 ตัวอักษร");
        }

        PatchSigningPublicKey = (PatchSigningPublicKey ?? "").Trim();
        if (!string.IsNullOrWhiteSpace(EffectivePatchSigningPublicKey))
        {
            _ = DecodeSigningPublicKeySpki(EffectivePatchSigningPublicKey);
        }

        ValidateLocalFileName(NormalGameExe, nameof(NormalGameExe), ExeExtensions);
        ValidateLocalFileName(OfflineShopExe, nameof(OfflineShopExe), ExeExtensions);
        ValidateLocalFileName(OfflineGameExe, nameof(OfflineGameExe), ExeExtensions);
        ValidateLocalFileName(RegisterExe, nameof(RegisterExe), ExeExtensions);
        if (!string.IsNullOrWhiteSpace(GuideFile))
        {
            ValidateLocalFileName(GuideFile, nameof(GuideFile), GuideExtensions);
        }

        NormalGameArgs = ValidateNormalGameArgs(NormalGameArgs);
    }

    internal static string ValidateNormalGameArgs(string? args)
    {
        var value = args ?? "";
        if (!NormalGameArgsPattern.IsMatch(value))
        {
            throw new InvalidOperationException("NormalGameArgs ต้องประกอบด้วยตัวเลขและช่องว่างไม่เกิน 32 ตัวอักษรเท่านั้น");
        }
        return value;
    }

    public static string NormalizeHex(string? value)
    {
        if (string.IsNullOrWhiteSpace(value)) return "";
        return value.Trim().Replace(":", "").Replace(" ", "").ToLowerInvariant();
    }

    internal static byte[] DecodeSigningPublicKeySpki(string raw)
    {
        var cleaned = (raw ?? "").Trim();
        if (cleaned.StartsWith("-----BEGIN PUBLIC KEY-----", StringComparison.Ordinal))
        {
            cleaned = cleaned
                .Replace("-----BEGIN PUBLIC KEY-----", "", StringComparison.Ordinal)
                .Replace("-----END PUBLIC KEY-----", "", StringComparison.Ordinal);
        }
        cleaned = string.Concat(cleaned.Where(c => !char.IsWhiteSpace(c)));
        if (string.IsNullOrEmpty(cleaned))
        {
            throw new InvalidOperationException("PatchSigningPublicKey ต้องเป็นคีย์สาธารณะ ECDSA P-256 (Base64 SPKI) ที่ถูกต้อง");
        }
        byte[] spki;
        try
        {
            spki = Convert.FromBase64String(cleaned);
        }
        catch (FormatException)
        {
            throw new InvalidOperationException("PatchSigningPublicKey ต้องเป็นคีย์สาธารณะ ECDSA P-256 (Base64 SPKI) ที่ถูกต้อง");
        }

        using var ecdsa = ECDsa.Create();
        try
        {
            ecdsa.ImportSubjectPublicKeyInfo(spki, out int bytesRead);
            if (bytesRead != spki.Length || ecdsa.KeySize != 256)
            {
                throw new InvalidOperationException("PatchSigningPublicKey ต้องเป็นคีย์ ECDSA P-256 เท่านั้น");
            }
            var parameters = ecdsa.ExportParameters(false);
            if (!string.Equals(parameters.Curve.Oid?.Value, "1.2.840.10045.3.1.7", StringComparison.Ordinal))
            {
                throw new InvalidOperationException("PatchSigningPublicKey ต้องเป็นคีย์ ECDSA NIST P-256 เท่านั้น");
            }
        }
        catch (CryptographicException)
        {
            throw new InvalidOperationException("PatchSigningPublicKey ต้องเป็นคีย์สาธารณะ ECDSA P-256 (Base64 SPKI) ที่ถูกต้อง");
        }

        return spki;
    }

    public static void ValidateLocalFileName(string? name, string fieldName, IReadOnlyList<string>? allowedExtensions = null)
    {
        if (string.IsNullOrWhiteSpace(name))
        {
            throw new InvalidOperationException($"{fieldName} ห้ามว่าง");
        }
        var trimmed = name.Trim();
        if (Path.IsPathRooted(trimmed) ||
            trimmed.Contains("..") ||
            trimmed.Contains('/') ||
            trimmed.Contains('\\') ||
            trimmed.Contains(':') ||
            trimmed.Any(char.IsControl) ||
            trimmed.EndsWith('.') ||
            trimmed.EndsWith(' ') ||
            ClientIntegrity.IsReservedWindowsDeviceName(trimmed))
        {
            throw new InvalidOperationException($"{fieldName} ต้องเป็นชื่อไฟล์ภายในโฟลเดอร์เกมเท่านั้น ({trimmed})");
        }

        if (allowedExtensions is not null && allowedExtensions.Count > 0)
        {
            var ext = Path.GetExtension(trimmed);
            if (!allowedExtensions.Any(a => string.Equals(a, ext, StringComparison.OrdinalIgnoreCase)))
            {
                var expectedList = string.Join(", ", allowedExtensions);
                throw new InvalidOperationException($"{fieldName} ต้องมีนามสกุล {expectedList} เท่านั้น ({trimmed})");
            }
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

    internal static Uri? ParseSafeBrowserUri(string? raw, string fieldName, bool allowEmpty)
    {
        if (string.IsNullOrWhiteSpace(raw))
        {
            if (allowEmpty) return null;
            throw new InvalidOperationException($"{fieldName} ห้ามว่าง");
        }
        if (!Uri.TryCreate(raw.Trim(), UriKind.Absolute, out var uri))
        {
            throw new InvalidOperationException($"{fieldName} ต้องเป็นลิงก์ https:// ที่ถูกต้อง");
        }
        var isHttps = string.Equals(uri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase);
        var isLoopbackHttp = string.Equals(uri.Scheme, Uri.UriSchemeHttp, StringComparison.OrdinalIgnoreCase) && uri.IsLoopback;
        if (!isHttps && !isLoopbackHttp)
        {
            throw new InvalidOperationException($"{fieldName} ต้องขึ้นต้นด้วย https:// เท่านั้น (ยกเว้น localhost)");
        }
        return uri;
    }

    private static void ValidateHttpsOrLoopbackHttpUrl(string? raw, string fieldName, bool allowEmpty)
    {
        _ = ParseSafeBrowserUri(raw, fieldName, allowEmpty);
    }
}
