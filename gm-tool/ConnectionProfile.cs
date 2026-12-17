using System.Data.SqlClient;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace NageGmTool;

public sealed record ConnectionProfile
{
    public int Version { get; init; } = 1;
    public string ProfileId { get; init; } = Guid.NewGuid().ToString("N");
    public string Mode { get; set; } = "DirectSql";
    public string Host { get; set; } = "140.99.98.145";
    public int Port { get; set; } = 1290;
    public string Authentication { get; set; } = "SqlPassword";
    public string SqlUser { get; set; } = "";
    public string GameDatabase { get; set; } = "NAGE";
    public string MemberDatabase { get; set; } = "NageMember";
    public string AdminDatabase { get; set; } = "NageWebAdmin";
    public bool Encrypt { get; set; } = true;
    public bool TrustServerCertificate { get; set; }
    public bool AllowPublicTrustServerCertificate { get; set; }
    public string GameHost { get; set; } = "";
    public string WindowsUser { get; set; } = "";
    public bool RememberSqlPassword { get; set; }
    public bool RememberWindowsPassword { get; set; }
    public string AdminName { get; set; } = "";
    public string WebServer { get; set; } = "https://140.99.98.145:8443";
    public string CertificateFile { get; set; } = "";
    public string CertificateSha256 { get; set; } = "";
    [JsonIgnore] public string EffectiveGameHost => string.IsNullOrWhiteSpace(GameHost) ? Host : GameHost;

    public static void DatabaseIdentifier(string value)
    {
        if (!Regex.IsMatch(value ?? "", @"^[A-Za-z][A-Za-z0-9_]{0,100}$"))
            throw new ArgumentException("ชื่อฐานข้อมูลใช้ A–Z, 0–9 หรือ _ และต้องขึ้นต้นด้วยตัวอักษร");
    }
    public static bool LocalName(string host) => host is "." or "(local)" ||
        host.Equals("localhost", StringComparison.OrdinalIgnoreCase) ||
        host.Equals(Environment.MachineName, StringComparison.OrdinalIgnoreCase) ||
        IPAddress.TryParse(host, out var ip) && IPAddress.IsLoopback(ip);
    public static bool IsPrivateOrLoopbackHost(string host)
    {
        if (LocalName(host)) return true;
        if (!IPAddress.TryParse(host, out var ip)) return false;
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        if (IPAddress.IsLoopback(ip)) return true;
        if (ip.AddressFamily == System.Net.Sockets.AddressFamily.InterNetwork)
        {
            byte[] b = ip.GetAddressBytes();
            return b[0] == 10 || (b[0] == 172 && b[1] >= 16 && b[1] <= 31) || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254);
        }
        if (ip.AddressFamily == System.Net.Sockets.AddressFamily.InterNetworkV6)
        {
            byte[] b = ip.GetAddressBytes();
            return ip.IsIPv6LinkLocal || (b[0] & 0xFE) == 0xFC;
        }
        return false;
    }
    // Broader check for the process guard: also any address bound to a local NIC and the
    // machine FQDN, so GMTool running on the server itself (Host = public IP) inspects
    // local processes instead of attempting remote WMI against itself.
    public static bool LocalMachine(string host)
    {
        if (LocalName(host)) return true;
        if (IPAddress.TryParse(host, out var ip))
        {
            if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
            return LocalAddresses().Contains(ip);
        }
        try
        {
            var props = System.Net.NetworkInformation.IPGlobalProperties.GetIPGlobalProperties();
            if (props.DomainName != "" && host.Equals(props.HostName + "." + props.DomainName, StringComparison.OrdinalIgnoreCase)) return true;
            if (host.Equals(props.HostName, StringComparison.OrdinalIgnoreCase)) return true;
            return host.Equals(Dns.GetHostEntry(Dns.GetHostName()).HostName, StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception e) when (e is System.Net.Sockets.SocketException or System.Net.NetworkInformation.NetworkInformationException or ArgumentException) { return false; }
    }
    internal static HashSet<IPAddress> LocalAddresses()
    {
        var set = new HashSet<IPAddress>();
        try
        {
            foreach (var nic in System.Net.NetworkInformation.NetworkInterface.GetAllNetworkInterfaces())
                foreach (var a in nic.GetIPProperties().UnicastAddresses) set.Add(a.Address.IsIPv4MappedToIPv6 ? a.Address.MapToIPv4() : a.Address);
        }
        catch (System.Net.NetworkInformation.NetworkInformationException) { }
        try { foreach (var a in Dns.GetHostAddresses(Dns.GetHostName())) set.Add(a.IsIPv4MappedToIPv6 ? a.MapToIPv4() : a); }
        catch (System.Net.Sockets.SocketException) { }
        return set;
    }
    static void HostName(string value)
    {
        if (value == "." || value == "(local)") return;
        if (string.IsNullOrWhiteSpace(value) || value != value.Trim() || value.Length > 253 ||
            Uri.CheckHostName(value) == UriHostNameType.Unknown || value.IndexOfAny([';', ',', '\\', '/', '@', ':']) >= 0)
            throw new ArgumentException("กรอกเฉพาะ IP IPv4 หรือชื่อเครื่อง ไม่ใส่ tcp:, พอร์ต หรือชื่อ instance");
    }
    public void Validate()
    {
        if (Version != 1 || !Guid.TryParseExact(ProfileId, "N", out _)) throw new ArgumentException("รูปแบบ GMToolConfig ไม่ถูกต้อง");
        if (Mode == "Https") { ApiClient.ValidateServer(WebServer); return; }
        if (Mode != "DirectSql") throw new ArgumentException("โหมดต้องเป็น DirectSql หรือ Https");
        HostName(Host); HostName(EffectiveGameHost);
        if (Port < 1 || Port > 65535) throw new ArgumentException("SQL Port ต้องอยู่ระหว่าง 1–65535");
        foreach (string name in new[] { GameDatabase, MemberDatabase, AdminDatabase }) DatabaseIdentifier(name);
        if (new[] { GameDatabase, MemberDatabase, AdminDatabase }.Distinct(StringComparer.OrdinalIgnoreCase).Count() != 3)
            throw new ArgumentException("ฐานเกม สมาชิก และประวัติ GMTool ต้องเป็นคนละฐานกัน");
        if (Authentication is not ("SqlPassword" or "Windows")) throw new ArgumentException("เลือก SQL Login หรือ Windows Authentication");
        if (Authentication == "SqlPassword" && (string.IsNullOrWhiteSpace(SqlUser) || SqlUser.Length > 128)) throw new ArgumentException("กรอกชื่อ SQL Login");
        if (!Encrypt && !LocalName(Host)) throw new ArgumentException("การต่อ SQL ข้ามเครื่องต้องเปิด Encrypt SQL");
        if (TrustServerCertificate && !IsPrivateOrLoopbackHost(Host) && !AllowPublicTrustServerCertificate)
            throw new ArgumentException("ไม่อนุญาต TrustServerCertificate=true กับโฮสต์สาธารณะผ่านอินเทอร์เน็ต กรุณาใช้ใบรับรองที่เชื่อถือได้หรือเชื่อมต่อผ่าน LAN/localhost");
        if (WindowsUser.Length > 256 || WindowsUser.IndexOfAny(['\r', '\n', '\0']) >= 0) throw new ArgumentException("ชื่อบัญชี Windows ไม่ถูกต้อง");
    }
    [JsonIgnore] public string SqlScope => $"{Host.ToLowerInvariant()}:{Port}|{Authentication}|{SqlUser}|{GameDatabase}|{MemberDatabase}|{AdminDatabase}";
    [JsonIgnore] public string WindowsScope => $"{EffectiveGameHost.ToLowerInvariant()}|{WindowsUser}";
    public string ConnectionString(string? password, string database)
    {
        Validate(); DatabaseIdentifier(database);
        var b = new SqlConnectionStringBuilder
        {
            DataSource = "tcp:" + (Host is "." or "(local)" ? "localhost" : Host) + "," + Port,
            InitialCatalog = database, IntegratedSecurity = Authentication == "Windows",
            Encrypt = Encrypt || !LocalName(Host),
            TrustServerCertificate = TrustServerCertificate && (IsPrivateOrLoopbackHost(Host) || AllowPublicTrustServerCertificate),
            ConnectTimeout = 7,
            ApplicationName = "Nage9 GMTool SQL Direct", PersistSecurityInfo = false,
            // Pooling avoids a new TCP+TLS handshake per request; the session clears its
            // pools on logout/dispose so credentials do not outlive the session.
            Pooling = true, MaxPoolSize = 10
        };
        if (!b.IntegratedSecurity) { b.UserID = SqlUser; b.Password = password ?? ""; }
        return b.ConnectionString;
    }
}

sealed record ProfileSecrets(string SqlScope, string SqlPassword, string WindowsScope, string WindowsPassword);
sealed record StoredSecrets(string SqlScope, string ProtectedSqlPassword, string WindowsScope, string ProtectedWindowsPassword);

static class ConfigStore
{
    public static string PathName { get; set; } = Path.Combine(AppContext.BaseDirectory, "GMToolConfig.json");
    static readonly JsonSerializerOptions Json = new() { WriteIndented = true };
    static string SecretPath(ConnectionProfile p) => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Nage9-GMTool", "secrets", p.ProfileId + ".json");
    public static ConnectionProfile Load()
    {
        if (File.Exists(PathName)) return JsonSerializer.Deserialize<ConnectionProfile>(File.ReadAllText(PathName)) ?? throw new ArgumentException("GMToolConfig.json ว่างหรือเสียหาย");
        // Existing HTTPS users retain their working endpoint on first upgrade.
        var legacy = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Nage9-GMTool", "connection.json");
        if (File.Exists(legacy))
        {
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(legacy)); var v = doc.RootElement;
                return new ConnectionProfile { Mode = "Https", WebServer = v.GetProperty("Server").GetString()!, AdminName = v.GetProperty("UserName").GetString()!, CertificateFile = v.GetProperty("CertificateFile").GetString()!, CertificateSha256 = v.GetProperty("CertificateSha256").GetString()! };
            }
            catch (JsonException) { }
            catch (KeyNotFoundException) { }
        }
        return new ConnectionProfile();
    }
    public static void Save(ConnectionProfile p)
    {
        p.Validate(); Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(PathName))!);
        AtomicWrite(PathName, JsonSerializer.Serialize(p, Json));
    }
    static byte[] Entropy(ConnectionProfile p, string scope) => SHA256.HashData(Encoding.UTF8.GetBytes("Nage9-GMTool-v3|" + p.ProfileId + "|" + scope));
    static string Protect(ConnectionProfile p, string text, string scope)
    {
        var plain = Encoding.UTF8.GetBytes(text);
        try { return Convert.ToBase64String(ProtectedData.Protect(plain, Entropy(p, scope), DataProtectionScope.CurrentUser)); }
        finally { CryptographicOperations.ZeroMemory(plain); }
    }
    static string Unprotect(ConnectionProfile p, string text, string scope)
    {
        if (text == "") return "";
        var plain = ProtectedData.Unprotect(Convert.FromBase64String(text), Entropy(p, scope), DataProtectionScope.CurrentUser);
        try { return Encoding.UTF8.GetString(plain); } finally { CryptographicOperations.ZeroMemory(plain); }
    }
    public static ProfileSecrets Secrets(ConnectionProfile p)
    {
        if (!Guid.TryParseExact(p.ProfileId, "N", out _)) throw new ArgumentException("ProfileId ไม่ถูกต้อง");
        string sql = "", windows = "", path = SecretPath(p);
        if (File.Exists(path))
        {
            StoredSecrets? s;
            try { s = JsonSerializer.Deserialize<StoredSecrets>(File.ReadAllText(path)); }
            catch (Exception e) when (e is JsonException or NotSupportedException or IOException or UnauthorizedAccessException) { s = null; }
            if (s?.SqlScope == null || s.ProtectedSqlPassword == null || s.WindowsScope == null || s.ProtectedWindowsPassword == null)
            {
                // A damaged secret file must not prevent the login window from opening.
                try { File.Move(path, path + ".corrupt", true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
                return new(p.SqlScope, "", p.WindowsScope, "");
            }
            try { if (p.RememberSqlPassword && s.SqlScope == p.SqlScope) sql = Unprotect(p, s.ProtectedSqlPassword, p.SqlScope); } catch (Exception e) when (e is CryptographicException or FormatException) { }
            try { if (p.RememberWindowsPassword && s.WindowsScope == p.WindowsScope) windows = Unprotect(p, s.ProtectedWindowsPassword, p.WindowsScope); } catch (Exception e) when (e is CryptographicException or FormatException) { }
        }
        return new(p.SqlScope, sql, p.WindowsScope, windows);
    }
    static void AtomicWrite(string path, string text)
    {
        var temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try { File.WriteAllText(temp, text, new UTF8Encoding(false)); File.Move(temp, path, true); }
        finally { if (File.Exists(temp)) File.Delete(temp); }
    }
    public static void SaveSecrets(ConnectionProfile p, string sqlPassword, string windowsPassword)
    {
        p.Validate(); string path = SecretPath(p);
        if (!p.RememberSqlPassword && !p.RememberWindowsPassword) { if (File.Exists(path)) File.Delete(path); return; }
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var value = new StoredSecrets(p.SqlScope, p.RememberSqlPassword ? Protect(p, sqlPassword, p.SqlScope) : "", p.WindowsScope, p.RememberWindowsPassword ? Protect(p, windowsPassword, p.WindowsScope) : "");
        AtomicWrite(path, JsonSerializer.Serialize(value));
    }
    internal static string SecretFile(ConnectionProfile p) => SecretPath(p);
}
