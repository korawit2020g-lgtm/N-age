using System.Data;
using System.Data.SqlClient;
using System.Diagnostics;
using System.Management;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Identity;
using Microsoft.Extensions.Options;
using NageWeb;

namespace NageGmTool;

sealed record SqlProbe(string Machine, string Instance, string Version, string Login, string GameDatabase, string MemberDatabase, string AdminDatabase, bool AdminReady);
sealed record GameState(bool Known, bool Running, string Message);

sealed class GameProcessGuard(string sqlMachine, string host, string windowsUser, string windowsPassword)
{
    public GameState Last { get; private set; } = new(false, true, "ยังไม่ได้ตรวจสถานะเครื่องเกม");
    internal static bool IsGameProcess(string name)
    {
        name = Path.GetFileNameWithoutExtension(name).ToLowerInvariant();
        return name is "system_server" or "login_server" or "agent_server" or "agent_server_board" or "board_server" or "operate" or "operate_server" || Regex.IsMatch(name, @"^\[\d+\](map|npc)_", RegexOptions.IgnoreCase);
    }
    internal static GameState Assess(string expectedMachine, string observedMachine, IEnumerable<string> processes)
    {
        if (!expectedMachine.Equals(observedMachine, StringComparison.OrdinalIgnoreCase))
            return new(false, true, "เครื่องที่ตรวจสถานะเกมไม่ตรงกับเครื่อง SQL: ต้องเป็น " + expectedMachine);
        bool running = processes.Any(IsGameProcess);
        return new(true, running, running ? "โปรแกรมเกมกำลังทำงาน" : "ไม่พบโปรแกรมเกมที่รันอยู่บน " + observedMachine);
    }
    public GameState Check()
    {
        try
        {
            if (sqlMachine.Equals(Environment.MachineName, StringComparison.OrdinalIgnoreCase) && ConnectionProfile.LocalMachine(host))
            {
                // Process names are compared case-insensitively by IsGameProcess; every Process is disposed.
                var names = new List<string>();
                foreach (var p in Process.GetProcesses()) using (p) { try { names.Add(p.ProcessName); } catch (InvalidOperationException) { } }
                return Last = Assess(sqlMachine, Environment.MachineName, names);
            }
            var options = new ConnectionOptions { Impersonation = ImpersonationLevel.Impersonate, Authentication = AuthenticationLevel.PacketPrivacy, EnablePrivileges = false, Timeout = TimeSpan.FromSeconds(6) };
            if (windowsUser != "") { options.Username = windowsUser; options.Password = windowsPassword; }
            var scope = new ManagementScope(@"\\" + host + @"\root\cimv2", options); scope.Connect();
            var enumeration = new System.Management.EnumerationOptions { ReturnImmediately = false, Timeout = TimeSpan.FromSeconds(6), Rewindable = false };
            string? actual = null;
            using (var query = new ManagementObjectSearcher(scope, new ObjectQuery("SELECT Name FROM Win32_ComputerSystem"), enumeration))
            using (var rows = query.Get()) foreach (ManagementObject row in rows) using (row) actual = row["Name"]?.ToString();
            if (actual == null || !actual.Equals(sqlMachine, StringComparison.OrdinalIgnoreCase)) return Last = new(false, true, "ยืนยันเครื่องเกมไม่ได้: ต้องเป็นเครื่อง SQL " + sqlMachine);
            var processes = new List<string>();
            using (var query = new ManagementObjectSearcher(scope, new ObjectQuery("SELECT Name FROM Win32_Process"), enumeration))
            using (var rows = query.Get()) foreach (ManagementObject row in rows) using (row) processes.Add(row["Name"]?.ToString() ?? "");
            return Last = Assess(sqlMachine, actual, processes);
        }
        catch (Exception e) when (e is ManagementException or UnauthorizedAccessException or System.Runtime.InteropServices.COMException or System.ComponentModel.Win32Exception)
        {
            return Last = new(false, true, "ตรวจโปรเซสเครื่องเซิร์ฟเวอร์ไม่ได้ (" + e.GetType().Name + ") ให้เปิด GMTool บนเครื่อง SQL หรือระบุบัญชี Windows ที่อ่าน WMI ของเครื่องนั้นได้ใน GMToolConfig");
        }
    }
    public void RequireStopped()
    {
        var state = Check();
        if (!state.Known) throw new ApiError(409, state.Message);
        if (state.Running) throw new ApiError(409, "หยุดโปรแกรมเกมทั้งหมดบนเซิร์ฟเวอร์ก่อนแก้ GM ไอเทม คลัง หรือสกิล");
    }
}

sealed class DirectSqlSettings(ConnectionProfile profile, string password, GameProcessGuard guard) : IDbSettings
{
    public string GameDatabase => profile.GameDatabase;
    public string MemberDatabase => profile.MemberDatabase;
    public string AdminDatabase => profile.AdminDatabase;
    public string ConnectionString => profile.ConnectionString(password, AdminDatabase);
    public bool Testing => false;
    public string TestSqlLogin => "";
    public bool GameRunning() => guard.Check().Running;
}

static class SqlConnectionService
{
    public static readonly PasswordHasher<AdminUser> Hasher = new(Options.Create(new PasswordHasherOptions { IterationCount = 600000 }));
    public static string Error(SqlException e) => e.Number switch
    {
        18456 => "SQL Login หรือรหัสผ่านไม่ถูกต้อง หรือ SQL Server ยังไม่อนุญาต SQL Authentication",
        4060 or 916 => "เปิดฐานข้อมูลไม่ได้ ตรวจชื่อฐานและสิทธิ์ SQL Login",
        229 or 230 => "SQL Login ไม่มีสิทธิ์ทำรายการนี้ ตรวจสิทธิ์ตามคู่มือ SQL Direct",
        208 => "ไม่พบตารางที่จำเป็น ตรวจชื่อฐานข้อมูลและตั้งค่าฐาน GMTool ครั้งแรก",
        -2 => "SQL Server ไม่ตอบกลับภายในเวลาที่กำหนด ตรวจ IP และ TCP Port ของ instance NAGE",
        _ => "เชื่อมต่อหรือทำรายการ SQL ไม่สำเร็จ (SQL " + e.Number + ") ตรวจ IP, TCP Port, สิทธิ์ และใบรับรอง TLS ใน GMToolConfig"
    };
    static async Task<SqlProbe> ProbeOpen(SqlConnection c, ConnectionProfile p, bool testing)
    {
        using var facts = Db.Cmd(c, "SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ComputerNamePhysicalNetBIOS')) AS machine,CONVERT(nvarchar(128),SERVERPROPERTY('MachineName')) AS fallback,CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName')) AS instance,CONVERT(varchar(40),SERVERPROPERTY('ProductVersion')) AS version,CONVERT(nvarchar(128),SUSER_SNAME()) AS login");
        var row = (await Db.Rows(facts)).Single(); string version = row["version"]!.ToString()!;
        var v = Version.Parse(version);
        if (!testing && (v.Major != 12 || v < new Version(12, 0, 6024))) throw new ArgumentException("เซิร์ฟเวอร์ชุดนี้ต้องใช้ SQL Server 2014 SP3; เครื่องที่ต่ออยู่เป็นรุ่น " + version);
        foreach (string sql in new[] { $"SELECT TOP 0 charPropID,charName,iitem_,titem_,cskill,pskill FROM [{p.GameDatabase}].dbo.CharInfo", $"SELECT TOP 0 propid,id_loginid FROM [{p.MemberDatabase}].dbo.chr_log_info" })
        { using var q = Db.Cmd(c, sql); using var r = await q.ExecuteReaderAsync(); }
        bool ready = false;
        using (var exists = Db.Cmd(c, "SELECT DB_ID(@db)", null, Db.P("@db", p.AdminDatabase, SqlDbType.NVarChar, 128)))
        {
            if (await exists.ExecuteScalarAsync() is not (null or DBNull))
            {
                using var marker = Db.Cmd(c, $"SELECT CASE WHEN OBJECT_ID(N'[{p.AdminDatabase}].dbo.WebSchemaInfo',N'U') IS NULL THEN 0 ELSE 1 END");
                if (Convert.ToInt32(await marker.ExecuteScalarAsync()) == 1)
                {
                    using var check = Db.Cmd(c, $"SELECT COUNT(*) FROM [{p.AdminDatabase}].dbo.WebSchemaInfo WHERE Id=1 AND Product='Nage9WebAdmin' AND Version=2");
                    ready = Convert.ToInt32(await check.ExecuteScalarAsync()) == 1;
                }
            }
        }
        return new(row["machine"]?.ToString() ?? row["fallback"]!.ToString()!, row["instance"]?.ToString() ?? "MSSQLSERVER", version, row["login"]!.ToString()!, p.GameDatabase, p.MemberDatabase, p.AdminDatabase, ready);
    }
    public static async Task<SqlProbe> Probe(ConnectionProfile p, string password)
    {
        using var c = new SqlConnection(new SqlConnectionStringBuilder(p.ConnectionString(password, "master")) { Pooling = false }.ConnectionString); await c.OpenAsync();
        return await ProbeOpen(c, p, false);
    }
    public static async Task<(Db db, GameProcessGuard guard)> Connect(ConnectionProfile p, string password, string windowsPassword)
    {
        p.Validate(); var probe = await Probe(p, password);
        if (!probe.AdminReady) throw new ArgumentException("SQL เชื่อมต่อสำเร็จ แต่ฐานประวัติ GMTool ยังไม่พร้อม ให้กด ‘ตั้งค่าฐาน GMTool ครั้งแรก’ ใน GMToolConfig หรือเลือก NageWebAdmin เดิมที่ติดตั้งไว้");
        var guard = new GameProcessGuard(probe.Machine, p.EffectiveGameHost, p.WindowsUser, windowsPassword);
        var db = new Db(new DirectSqlSettings(p, password, guard)); await db.Check(); return (db, guard);
    }
    public static Task<bool> Initialize(ConnectionProfile p, string password, string ownerName, string ownerPassword) => InitializeCore(p,password,ownerName,ownerPassword,null,false);
    public static Task PrepareSchema(ConnectionProfile p,string password)=>InitializeCore(p,password,"","",null,true);
    internal static Task<bool> InitializeForTest(WebSettings s,string name,string password)
    {
        s.Validate(); if(!s.Testing)throw new ArgumentException("Only isolated QA settings accepted");
        return InitializeCore(new ConnectionProfile{Host="localhost",Authentication="Windows",GameDatabase=s.GameDatabase,MemberDatabase=s.MemberDatabase,AdminDatabase=s.AdminDatabase},"",name,password,s,false);
    }
    internal static Task PrepareForTest(WebSettings s)
    {
        s.Validate(); if(!s.Testing)throw new ArgumentException("Only isolated QA settings accepted");
        return InitializeCore(new ConnectionProfile{Host="localhost",Authentication="Windows",GameDatabase=s.GameDatabase,MemberDatabase=s.MemberDatabase,AdminDatabase=s.AdminDatabase},"","","",s,true);
    }
    static async Task<bool> InitializeCore(ConnectionProfile p, string password, string ownerName, string ownerPassword, WebSettings? qa,bool prepareOnly)
    {
        p.Validate();
        if (!prepareOnly&&(!Regex.IsMatch(ownerName, @"^[A-Za-z0-9_]{3,32}$") || ownerPassword.Length < 12 || ownerPassword.Length > 128)) throw new ArgumentException("ชื่อผู้ดูแล 3–32 ตัว (อังกฤษ ตัวเลข _) และรหัสผ่าน 12–128 ตัว");
        // Setup connections are not pooled so a failed first-time setup can drop its new database.
        string Connection(string database) => new SqlConnectionStringBuilder(qa==null?p.ConnectionString(password,database):qa.ConnectionString){InitialCatalog=database,Pooling=false}.ConnectionString;
        using var master = new SqlConnection(Connection("master")); await master.OpenAsync(); await ProbeOpen(master, p, qa!=null);
        using var gate = Db.Cmd(master, "DECLARE @r int;EXEC @r=sys.sp_getapplock @Resource=@key,@LockMode='Exclusive',@LockOwner='Session',@LockTimeout=5000;SELECT @r", null, Db.P("@key", "Nage9.GMTool.Setup:" + p.AdminDatabase, SqlDbType.NVarChar, 255));
        if (Convert.ToInt32(await gate.ExecuteScalarAsync()) < 0) throw new ArgumentException("มีผู้ดูแลกำลังตั้งค่าฐาน GMTool กรุณาลองใหม่");
        bool created;
        using (var exists = Db.Cmd(master, "SELECT DB_ID(@db)", null, Db.P("@db", p.AdminDatabase, SqlDbType.NVarChar, 128))) created = await exists.ExecuteScalarAsync() is null or DBNull;
        if (created && prepareOnly) throw new ArgumentException("ยังไม่มีฐานประวัติ GMTool " + p.AdminDatabase + " จึงไม่สร้างฐานใหม่ในขั้นอัปเดตตาราง ให้กด ‘ตั้งค่าฐาน GMTool ครั้งแรก’ หรือตรวจชื่อฐาน");
        if (created) { using var create = Db.Cmd(master, "CREATE DATABASE [" + p.AdminDatabase + "]"); await create.ExecuteNonQueryAsync(); }
        try { return await InstallSchema(Connection(p.AdminDatabase), created, ownerName, ownerPassword, prepareOnly); }
        catch (Exception) when (created)
        {
            // Leave no empty half-created database behind, so the setup can simply be retried.
            await DropIfEmpty(master, p.AdminDatabase);
            throw;
        }
    }
    static async Task DropIfEmpty(SqlConnection master, string database)
    {
        try
        {
            using var tables = Db.Cmd(master, $"SELECT COUNT(*) FROM [{database}].sys.tables WHERE is_ms_shipped=0");
            if (Convert.ToInt32(await tables.ExecuteScalarAsync()) != 0) return;
            using var drop = Db.Cmd(master, "DROP DATABASE [" + database + "]"); await drop.ExecuteNonQueryAsync();
        }
        catch (SqlException) { /* Keep the original setup failure; the administrator can drop the empty database manually. */ }
    }
    static async Task<bool> InstallSchema(string connection, bool created, string ownerName, string ownerPassword, bool prepareOnly)
    {
        using var c = new SqlConnection(connection); await c.OpenAsync();
        if (!created)
        {
            using var marker = Db.Cmd(c, "SELECT CASE WHEN OBJECT_ID('dbo.WebSchemaInfo','U') IS NULL THEN 0 ELSE 1 END");
            if (Convert.ToInt32(await marker.ExecuteScalarAsync()) != 1) throw new ArgumentException("ฐานนี้ไม่ใช่ฐานประวัติ Nage9 GMTool จึงไม่แก้ไข ให้เลือกชื่อฐานใหม่หรือ NageWebAdmin ที่ถูกต้อง");
            using var version = Db.Cmd(c, "SELECT COUNT(*) FROM dbo.WebSchemaInfo WHERE Id=1 AND Product='Nage9WebAdmin' AND Version IN(1,2)");
            if (Convert.ToInt32(await version.ExecuteScalarAsync()) != 1) throw new ArgumentException("รุ่นฐานประวัติ GMTool ไม่รองรับ");
        }
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var resource = typeof(SqlConnectionService).Assembly.GetManifestResourceStream("NageGmTool.AdminSchema.sql")!;
            using var reader = new StreamReader(resource);
            using (var schema = Db.Cmd(c, await reader.ReadToEndAsync(), tx)) await schema.ExecuteNonQueryAsync();
            using var contentResource = typeof(SqlConnectionService).Assembly.GetManifestResourceStream("NageGmTool.ContentSchema.sql")!;
            using var contentReader = new StreamReader(contentResource);
            using (var contentSchema = Db.Cmd(c, await contentReader.ReadToEndAsync(), tx)) await contentSchema.ExecuteNonQueryAsync();
            if(prepareOnly){tx.Commit();return false;}
            using var owners = Db.Cmd(c, "SELECT COUNT(*) FROM dbo.AdminUsers WITH(TABLOCKX,HOLDLOCK) WHERE Enabled=1 AND Role='owner'", tx);
            if (Convert.ToInt32(await owners.ExecuteScalarAsync()) > 0) { tx.Commit(); return false; }
            using var add = Db.Cmd(c, "INSERT dbo.AdminUsers(UserName,PasswordHash,Role,Enabled,SecurityStamp) VALUES(@name,@hash,'owner',1,@stamp)", tx, Db.P("@name", ownerName, SqlDbType.VarChar, 32), Db.P("@hash", Hasher.HashPassword(null!, ownerPassword), SqlDbType.NVarChar, 512), Db.P("@stamp", Guid.NewGuid().ToString("N"), SqlDbType.VarChar, 64));
            await add.ExecuteNonQueryAsync(); tx.Commit(); return true;
        }
        catch { try { tx.Rollback(); } catch (Exception) { /* keep the original failure */ } throw; }
    }
    internal static Task<SqlProbe> ProbeForTest(SqlConnection c, ConnectionProfile p) => ProbeOpen(c, p, true);
}
