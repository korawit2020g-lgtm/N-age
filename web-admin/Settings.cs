using System.Data.SqlClient;
using System.Diagnostics;
using System.Text.RegularExpressions;

namespace NageWeb;
public interface IDbSettings
{
    string GameDatabase { get; }
    string MemberDatabase { get; }
    string AdminDatabase { get; }
    string ConnectionString { get; }
    bool Testing { get; }
    string TestSqlLogin { get; }
    bool GameRunning();
}
public sealed class WebSettings : IDbSettings
{
    public string SqlServer { get; set; } = @".\NAGE";
    public string GameDatabase { get; set; } = "NAGE";
    public string MemberDatabase { get; set; } = "NageMember";
    public string AdminDatabase { get; set; } = "NageWebAdmin";
    public string ServerRoot { get; set; } = @"C:\N-age\Server\GameServer";
    public string ListenUrl { get; set; } = "http://127.0.0.1:8090";
    public string PublicOrigin { get; set; } = "http://127.0.0.1:8090";
    public bool EncryptSql { get; set; } = true;
    public string CertificatePath { get; set; } = "";
    public string CertificateThumbprint { get; set; } = "";
    public string CertificateStoreName { get; set; } = "LocalMachine";
    public string ProtectedCertificatePassword { get; set; } = "";
    public bool Testing { get; set; }
    public string TestGameState { get; set; } = "stopped";
    public string TestSqlLogin { get; set; } = "";
    public void Validate()
    {
        foreach (var id in new[] { GameDatabase, MemberDatabase, AdminDatabase })
            if (!Regex.IsMatch(id, @"^[A-Za-z][A-Za-z0-9_]{0,100}$")) throw new Exception("Invalid database identifier.");
        var listen = new Uri(ListenUrl.Replace("0.0.0.0", "127.0.0.1"));
        if (listen.Scheme != "https" && !(listen.Scheme == "http" && listen.IsLoopback))
            throw new Exception("HTTP is permitted only on loopback. Use HTTPS for player access.");
        var origin = new Uri(PublicOrigin);
        if (origin.AbsolutePath != "/" || !string.IsNullOrEmpty(origin.Query) || !string.IsNullOrEmpty(origin.UserInfo)) throw new Exception("Invalid PublicOrigin.");
        if (Testing && (Environment.GetEnvironmentVariable("NAGEWEB_TEST_MODE") != "1" || !listen.IsLoopback ||
            new[] { GameDatabase, MemberDatabase, AdminDatabase }.Any(x => !x.StartsWith("CodexWebTest_", StringComparison.Ordinal)) ||
            !SqlServer.Equals(@".\SQLEXPRESS", StringComparison.OrdinalIgnoreCase)))
            throw new Exception("Test mode only supports isolated CodexWebTest databases on local SQLEXPRESS.");
        if (Testing && TestSqlLogin != "" && !Regex.IsMatch(TestSqlLogin, @"^CodexWebTest_[A-Za-z0-9_]+$")) throw new Exception("Invalid isolated test principal.");
        if (!Testing && !SqlServer.Equals(@".\NAGE", StringComparison.OrdinalIgnoreCase) &&
            !SqlServer.Equals(Environment.MachineName + @"\NAGE", StringComparison.OrdinalIgnoreCase))
            throw new Exception("Deploy the website on the SQL host and use .\\NAGE.");
        if (CertificateStoreName != "LocalMachine" && !(Testing && CertificateStoreName == "CurrentUser")) throw new Exception("Invalid certificate store.");
    }
    public bool GameRunning()
    {
        if (Testing) return TestGameState == "running";
        try
        {
            foreach (var p in Process.GetProcesses())
            {
                using (p)
                {
                    string n; try { n = p.ProcessName; } catch { continue; }
                    if (n is "system_server" or "login_server" or "agent_server" or "agent_server_board" or "board_server" ||
                        Regex.IsMatch(n, @"^\[\d+\](map|npc)_", RegexOptions.IgnoreCase)) return true;
                }
            }
            return false;
        }
        catch { return true; }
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
