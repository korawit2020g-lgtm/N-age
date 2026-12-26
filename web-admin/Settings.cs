using System.Data.SqlClient;
using System.Diagnostics;
using System.Text.RegularExpressions;

namespace NageWeb;
public interface IDbSettings
{
    string GameDatabase { get; }
    string MemberDatabase { get; }
    string AdminDatabase { get; }
    string BoardDatabase => "";
    string ConnectionString { get; }
    bool Testing { get; }
    string TestSqlLogin { get; }
    bool GameRunning();
    bool GameRunning(bool bypassCache) => GameRunning();
}
public sealed class WebSettings : IDbSettings
{
    public string SqlServer { get; set; } = @".\NAGE";
    public string GameDatabase { get; set; } = "NAGE";
    public string MemberDatabase { get; set; } = "NageMember";
    public string AdminDatabase { get; set; } = "NageWebAdmin";
    public string BoardDatabase { get; set; } = "NageBoard";
    public string ServerRoot { get; set; } = @"C:\N-age\Server\GameServer";
    public string ListenUrl { get; set; } = "http://127.0.0.1:8090";
    public string PublicOrigin { get; set; } = "http://127.0.0.1:8090";
    public bool EncryptSql { get; set; } = true;
    public string CertificatePath { get; set; } = "";
    public string CertificateThumbprint { get; set; } = "";
    public string CertificateStoreName { get; set; } = "LocalMachine";
    public string ProtectedCertificatePassword { get; set; } = "";
    public List<string> AdminAllowedIps { get; set; } = new() { "127.0.0.1", "::1" };
    public bool Testing { get; set; }
    public string TestGameState { get; set; } = "stopped";
    public string TestSqlLogin { get; set; } = "";
    private readonly object _gameRunningLock = new();
    private bool _hasGameRunningCache;
    private bool _gameRunningCached;
    private long _gameRunningCachedTick;
    private const long GameRunningCacheMs = 2500;
    public void Validate()
    {
        foreach (var id in new[] { GameDatabase, MemberDatabase, AdminDatabase })
            if (id == null || !Regex.IsMatch(id, @"\A[A-Za-z][A-Za-z0-9_]{0,100}\z")) throw new Exception("Invalid database identifier.");
        if (!string.IsNullOrEmpty(BoardDatabase) && !Regex.IsMatch(BoardDatabase, @"\A[A-Za-z][A-Za-z0-9_]{0,100}\z")) throw new Exception("Invalid board database identifier.");
        bool listenLoopback = ListenIsLoopback(ListenUrl, out var listen);
        if (listen.Scheme != "https" && !(listen.Scheme == "http" && listenLoopback))
            throw new Exception("HTTP is permitted only on loopback. Use HTTPS for player access.");
        var origin = new Uri(PublicOrigin);
        if (origin.AbsolutePath != "/" || !string.IsNullOrEmpty(origin.Query) || !string.IsNullOrEmpty(origin.UserInfo)) throw new Exception("Invalid PublicOrigin.");
        if (Testing && (Environment.GetEnvironmentVariable("NAGEWEB_TEST_MODE") != "1" || !listenLoopback ||
            new[] { GameDatabase, MemberDatabase, AdminDatabase }.Any(x => !x.StartsWith("CodexWebTest_", StringComparison.Ordinal)) ||
            !SqlServer.Equals(@".\SQLEXPRESS", StringComparison.OrdinalIgnoreCase)))
            throw new Exception("Test mode only supports isolated CodexWebTest databases on local SQLEXPRESS.");
        if (Testing && TestSqlLogin != "" && !Regex.IsMatch(TestSqlLogin, @"\ACodexWebTest_[A-Za-z0-9_]+\z")) throw new Exception("Invalid isolated test principal.");
        if (!Testing && !SqlServer.Equals(@".\NAGE", StringComparison.OrdinalIgnoreCase) &&
            !SqlServer.Equals(Environment.MachineName + @"\NAGE", StringComparison.OrdinalIgnoreCase))
            throw new Exception("Deploy the website on the SQL host and use .\\NAGE.");
        if (CertificateStoreName != "LocalMachine" && !(Testing && CertificateStoreName == "CurrentUser")) throw new Exception("Invalid certificate store.");
    }
    /// <summary>
    /// True only when the listen URL binds exclusively to a loopback address.
    /// Wildcard hosts (0.0.0.0, [::], *, +) bind every interface and are NOT loopback.
    /// </summary>
    public static bool ListenIsLoopback(string listenUrl, out Uri parsed)
    {
        // Kestrel accepts "*" and "+" hosts which System.Uri rejects; map them to an
        // explicit non-loopback wildcard so parsing succeeds and the check fails closed.
        string normalized = Regex.Replace(listenUrl ?? "", @"\A([A-Za-z]+://)[*+](?=[:/]|\z)", "${1}0.0.0.0");
        parsed = new Uri(normalized);
        string host = parsed.Host.Trim('[', ']');
        if (host is "0.0.0.0" or "::" or "0:0:0:0:0:0:0:0" or "*" or "+" || host.Length == 0) return false;
        if (System.Net.IPAddress.TryParse(host, out var ip) && (ip.Equals(System.Net.IPAddress.Any) || ip.Equals(System.Net.IPAddress.IPv6Any))) return false;
        return parsed.IsLoopback;
    }
    /// <summary>Kept consistent with gm-tool GameProcessGuard.IsGameProcess (case-insensitive).</summary>
    public static bool IsGameProcessName(string name)
    {
        name = Path.GetFileNameWithoutExtension(name ?? "").ToLowerInvariant();
        return name is "system_server" or "login_server" or "agent_server" or "agent_server_board" or "board_server"
            or "operate" or "operate_server" or "map_server" or "npc_server" ||
            Regex.IsMatch(name, @"\A\[\d+\](map|npc)_", RegexOptions.IgnoreCase);
    }
    public bool GameRunning() => GameRunning(bypassCache: false);
    public bool GameRunning(bool bypassCache)
    {
        if (Testing) return TestGameState == "running";
        lock (_gameRunningLock)
        {
            long now = Environment.TickCount64;
            if (!bypassCache && _hasGameRunningCache && (now - _gameRunningCachedTick) < GameRunningCacheMs)
                return _gameRunningCached;
            bool running = ProbeGameProcesses();
            _gameRunningCached = running;
            _gameRunningCachedTick = Environment.TickCount64;
            _hasGameRunningCache = true;
            return running;
        }
    }
    private static bool ProbeGameProcesses()
    {
        Process[] all;
        try { all = Process.GetProcesses(); }
        catch { return true; }
        try
        {
            bool running = false;
            foreach (var p in all)
            {
                string n; try { n = p.ProcessName; } catch { continue; }
                if (IsGameProcessName(n)) { running = true; break; }
            }
            return running;
        }
        catch { return true; }
        finally { foreach (var p in all) { try { p.Dispose(); } catch { } } }
    }
    public string ConnectionString => new SqlConnectionStringBuilder
    {
        DataSource = SqlServer, InitialCatalog = AdminDatabase, IntegratedSecurity = true,
        Encrypt = EncryptSql, TrustServerCertificate = true, ConnectTimeout = 5,
        ApplicationName = "Nage9 Web Admin", MaxPoolSize = 40, Pooling = !(Testing && TestSqlLogin != "")
    }.ConnectionString;
}
public sealed class ApiError(int status, string message) : Exception(message) { public int Status { get; } = status; }
public sealed record Actor(int Id, string Name, string Role, string Ip);
public sealed record AdminUser(int Id, string UserName, string PasswordHash, string Role, bool Enabled, string Stamp, int Failures, DateTime? LockedUntil);
public sealed record RegisterRequest(string Login, string Password, string ConfirmPassword, string? Website);
public sealed record LoginRequest(string UserName, string Password);
public sealed record CharacterChange(string Group, string EditToken, Dictionary<string, string> Values, string Reason);
public sealed record GmChange(string Login, string? Password, int TemplateId, string Reason, string? EditToken);
public sealed record AdminChange(string UserName, string? Password, string Role, bool Enabled, string Reason);
