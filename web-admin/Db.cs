using System.Data;
using System.Data.SqlClient;
using System.Globalization;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.DataProtection;

namespace NageWeb;
public sealed partial class Db(IDbSettings s)
{
    IDataProtector? _slipKeyProtector;
    public void SetDataProtector(IDataProtector protector) => _slipKeyProtector = protector;
    public string G => "[" + s.GameDatabase + "].dbo.";
    public string M => "[" + s.MemberDatabase + "].dbo.";
    public string W => "[" + s.AdminDatabase + "].dbo.";
    public string B => string.IsNullOrWhiteSpace(s.BoardDatabase) ? "" : "[" + s.BoardDatabase + "].dbo.";
    public static SqlParameter P(string key, object? value, SqlDbType type = SqlDbType.NVarChar, int size = 0)
    { var p = new SqlParameter(key, type) { Value = value ?? DBNull.Value }; if (size != 0) p.Size = size; return p; }
    public async Task<SqlConnection> Open()
    {
        var c = new SqlConnection(s.ConnectionString);
        try
        {
            await c.OpenAsync();
            if (s.Testing && !string.IsNullOrEmpty(s.TestSqlLogin))
            {
                if (!Regex.IsMatch(s.TestSqlLogin, @"\ACodexWebTest_[A-Za-z0-9_]{1,64}\z"))
                    throw new InvalidOperationException("Invalid isolated test SQL login.");
                using var impersonate = new SqlCommand("EXECUTE AS LOGIN='" + s.TestSqlLogin + "'", c);
                await impersonate.ExecuteNonQueryAsync();
            }
            return c;
        }
        catch { c.Dispose(); throw; }
    }
    public static SqlCommand Cmd(SqlConnection c, string text, SqlTransaction? tx = null, params SqlParameter[] ps)
    { var q = new SqlCommand(text, c, tx) { CommandTimeout = 15 }; q.Parameters.AddRange(ps); return q; }
    public static async Task<List<Dictionary<string, object?>>> Rows(SqlCommand q)
    {
        var rows = new List<Dictionary<string, object?>>();
        using var r = await q.ExecuteReaderAsync();
        while (await r.ReadAsync())
        {
            var row = new Dictionary<string, object?>();
            for (var i = 0; i < r.FieldCount; i++)
            {
                object? v = r.IsDBNull(i) ? null : r.GetValue(i);
                if (v is string st) v = st.TrimEnd(' ');
                if (v is DateTime dt && r.GetName(i).EndsWith("Utc", StringComparison.Ordinal)) v = DateTime.SpecifyKind(dt, DateTimeKind.Utc);
                if (v is long l) v = l.ToString(CultureInfo.InvariantCulture); // preserve bigint precision in JS
                if (v is byte[] b) v = Convert.ToBase64String(b);
                row[r.GetName(i)] = v;
            }
            rows.Add(row);
        }
        return rows;
    }
    public async Task<List<Dictionary<string, object?>>> Query(string sql, params SqlParameter[] p)
    { using var c = await Open(); using var q = Cmd(c, sql, null, p); return await Rows(q); }
    public async Task Check()
    {
        using var c = await Open();
        using var q = Cmd(c, "SELECT CONVERT(varchar(40),SERVERPROPERTY('ProductVersion'))");
        var v = Version.Parse((string)(await q.ExecuteScalarAsync())!);
        if (!s.Testing && (v.Major != 12 || v < new Version(12, 0, 6024, 0))) throw new Exception("SQL Server 2014 SP3 instance NAGE is required.");
        foreach (var sql in new[] {
            $"SELECT TOP 0 {CharacterFields} FROM {G}CharInfo",
            $"SELECT TOP 0 {PackedColumns} FROM {G}CharInfo",
            $"SELECT TOP 0 BackupId FROM {W}PackedBackups",
            $"SELECT TOP 0 mindex,mpropid,mlogin_id FROM {G}manage",
            $"SELECT TOP 0 propid,id_loginid,id_passwd FROM {M}chr_log_info",
            $"SELECT TOP 0 propid FROM {M}LoginTable",
            $"SELECT TOP 0 Id FROM {W}AdminUsers",
            $"SELECT TOP 0 Id FROM {W}AdminAuditLog",
            $"SELECT TOP 0 Id,TmwEnabled,TmwConId FROM {W}ShopSettings",
            $"SELECT TOP 0 MemberPropId,SessionStamp,EventPoints,VipTier,VipExpiresUtc,VipDiscountPct FROM {W}PlayerWallets",
            $"SELECT TOP 0 MemberId FROM {W}PlayerAuthState",
            $"SELECT TOP 0 OrderId FROM {W}TopupOrders",
            $"SELECT TOP 0 IdPay FROM {W}TmwPaySessions",
            $"SELECT TOP 0 MallId FROM {W}MallItems",
            $"SELECT TOP 0 RecipeId FROM {W}CraftRecipes",
            $"SELECT TOP 0 LogId FROM {W}CraftLogs",
            $"SELECT TOP 0 MissionId FROM {W}Missions",
            $"SELECT TOP 0 ClaimId FROM {W}MissionClaims",
            $"SELECT TOP 0 PackageId FROM {W}VipPackages",
            $"SELECT TOP 0 RequestId FROM {W}RecoveryRequests",
            $"SELECT TOP 0 Id FROM {W}UpgradeRecoverySettings",
            $"SELECT TOP 0 BreakId FROM {W}UpgradeBreakLogs",
            $"IF OBJECT_ID(N'{G}UpgradeInfo', N'U') IS NOT NULL SELECT TOP 0 ItemID FROM {G}UpgradeInfo",
            $"IF OBJECT_ID(N'{G}UpgradeProb', N'U') IS NOT NULL SELECT TOP 0 upgrade FROM {G}UpgradeProb"
        })
        { using var check = Cmd(c, sql); using var reader = await check.ExecuteReaderAsync(); }
    }
    public static void GameLogin(string name)
    { if (!Regex.IsMatch(name ?? "", @"\A[A-Za-z0-9_]{3,15}\z")) throw new ApiError(400, "ชื่อบัญชีต้องเป็น A–Z, 0–9 หรือ _ จำนวน 3–15 ตัว"); }
    public static void GamePassword(string? password)
    { if (password == null || !Regex.IsMatch(password, @"\A[A-Za-z0-9!@#$%^&*()_+\-=.?]{6,15}\z")) throw new ApiError(400, "รหัสเกมใช้ 6–15 ตัว: อังกฤษ ตัวเลข หรือ !@#$%^&*()_+-=.? เพื่อให้เข้ากับเกมเดิม"); }
    public static void Reason(string r)
    { if (string.IsNullOrWhiteSpace(r) || r.Trim().Length < 5 || r.Length > 250) throw new ApiError(400, "กรุณาระบุเหตุผล 5–250 ตัวอักษร"); }
    static string NormalizeIp15(string? ip)
    {
        if (string.IsNullOrWhiteSpace(ip)) return "127.0.0.1";
        var s = ip.Trim();
        if (IPAddress.TryParse(s, out var addr))
        {
            if (addr.IsIPv4MappedToIPv6) addr = addr.MapToIPv4();
            if (addr.Equals(IPAddress.IPv6Loopback)) return "127.0.0.1";
            s = addr.ToString();
        }
        return s.Length <= 15 ? s : s[..15];
    }
    public async Task Register(RegisterRequest r, string? remoteIp = null)
    {
        GameLogin(r.Login); GamePassword(r.Password);
        if (r.Password != r.ConfirmPassword) throw new ApiError(400, "รหัสผ่านยืนยันไม่ตรงกัน");
        if (!string.IsNullOrEmpty(r.Website)) throw new ApiError(400, "ไม่สามารถสมัครได้");
        string userIp = NormalizeIp15(remoteIp);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        string registerStage = "allocate";
        try
        {
            using var lockq = Cmd(c, $"SELECT ISNULL(MAX(CONVERT(bigint,propid)),100000)+1 FROM {M}chr_log_info WITH(TABLOCKX,HOLDLOCK)", tx);
            long id = Convert.ToInt64(await lockq.ExecuteScalarAsync()); id = Math.Max(id, 100001);
            if (id > int.MaxValue) throw new ApiError(409, "รหัสบัญชีเต็ม กรุณาติดต่อผู้ดูแล");
            registerStage = "duplicate-check";
            using var exists = Cmd(c, $"SELECT COUNT(*) FROM {M}chr_log_info WHERE id_loginid=@login", tx, P("@login", r.Login, SqlDbType.VarChar, 15));
            if (Convert.ToInt32(await exists.ExecuteScalarAsync()) != 0) throw new ApiError(409, "ชื่อบัญชีนี้ถูกใช้แล้ว");
            registerStage = "registration-one";
            using var one = Cmd(c, "EXEC " + M + "sp_member_regist @propid=@propid,@login_id=@login_id,@passwd=@passwd", tx, P("@propid", (int)id, SqlDbType.Int), P("@login_id", r.Login, SqlDbType.VarChar, 15), P("@passwd", r.Password, SqlDbType.VarChar, 15));
            await one.ExecuteNonQueryAsync();
            registerStage = "registration-two";
            using var two = Cmd(c, "EXEC " + M + "sp_member_regist2 @login_id=@login_id,@name=@name,@jumin=@jumin,@tel=@tel,@zip=@zip,@address=@address,@email=@email,@mail_check=@mail_check,@Userip=@Userip,@Userlang=@Userlang", tx,
                P("@login_id", r.Login, SqlDbType.VarChar, 15), P("@name", r.Login[..Math.Min(10, r.Login.Length)], SqlDbType.VarChar, 10),
                P("@jumin", "", SqlDbType.VarChar, 16), P("@tel", "", SqlDbType.VarChar, 14), P("@zip", "", SqlDbType.Char, 7),
                P("@address", "", SqlDbType.VarChar, 50), P("@email", "", SqlDbType.VarChar, 50), P("@mail_check", "0", SqlDbType.Char, 2),
                P("@Userip", userIp, SqlDbType.VarChar, 15), P("@Userlang", "CHN", SqlDbType.VarChar, 5));
            await two.ExecuteNonQueryAsync();
            registerStage = "commit"; tx.Commit();
        }
        catch (Exception e) { try { tx.Rollback(); } catch { } if (s.Testing && e is not ApiError) throw new ApiError(503, registerStage + ": " + e.Message); throw; }
    }
    public async Task RotateAdminSecurityStamp(int adminId)
    {
        using var c = await Open();
        using var q = Cmd(c, $"UPDATE {W}AdminUsers SET SecurityStamp=@stamp WHERE Id=@id", null,
            P("@stamp", Guid.NewGuid().ToString("N"), SqlDbType.VarChar, 64), P("@id", adminId, SqlDbType.Int));
        await q.ExecuteNonQueryAsync();
    }
    public async Task<AdminUser?> FindAdmin(string? name = null, int? id = null, SqlConnection? c = null, SqlTransaction? tx = null)
    {
        bool own = c == null; c ??= await Open();
        try
        {
            using var q = Cmd(c, $"SELECT Id,UserName,PasswordHash,Role,Enabled,SecurityStamp,FailedLogins,LockedUntil FROM {W}AdminUsers WHERE " + (id != null ? "Id=@id" : "UserName=@name"), tx, id != null ? P("@id", id, SqlDbType.Int) : P("@name", name, SqlDbType.VarChar, 32));
            using var r = await q.ExecuteReaderAsync(); if (!await r.ReadAsync()) return null;
            return new AdminUser(r.GetInt32(0), r.GetString(1), r.GetString(2), r.GetString(3), r.GetBoolean(4), r.GetString(5), r.GetInt32(6), r.IsDBNull(7) ? null : r.GetDateTime(7));
        }
        finally { if (own) c.Dispose(); }
    }
    public async Task Audit(SqlConnection c, SqlTransaction? tx, Actor a, string action, string target, string reason, object? before, object? after)
    {
        using var q = Cmd(c, $"INSERT {W}AdminAuditLog(ActorId,Actor,Action,Target,Reason,BeforeJson,AfterJson,Ip,CreatedUtc) VALUES(@id,@actor,@action,@target,@reason,@before,@after,@ip,GETUTCDATE())", tx,
            P("@id", a.Id, SqlDbType.Int), P("@actor", a.Name, SqlDbType.VarChar, 32), P("@action", action, SqlDbType.VarChar, 64), P("@target", target, SqlDbType.NVarChar, 100),
            P("@reason", reason, SqlDbType.NVarChar, 250), P("@before", before == null ? null : JsonSerializer.Serialize(before), SqlDbType.NVarChar, -1),
            P("@after", after == null ? null : JsonSerializer.Serialize(after), SqlDbType.NVarChar, -1), P("@ip", a.Ip, SqlDbType.VarChar, 64));
        await q.ExecuteNonQueryAsync();
    }
    public static string Token(Dictionary<string, object?> row) => Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(JsonSerializer.Serialize(row))));
    public static bool TokensEqual(string expected, string? actual) =>
        actual != null && CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(expected), Encoding.UTF8.GetBytes(actual));
    public static string Like(string q) => "%" + q.Replace("~", "~~").Replace("%", "~%").Replace("_", "~_").Replace("[", "~[") + "%";
    public const string CharacterFields = "charPropID,charName,used,Lv,hero,Exp,ecLv,ecExp,HP,SP,STM,Str,Dex,Esp,Spt,Int,money,bankmoney,lvpoint,skpoint,ccity,cmap,x,z,struct,layer,glogin,glogout";
    public async Task<Dictionary<string, object?>> Character(int id, SqlConnection? c = null, SqlTransaction? tx = null)
    {
        bool own = c == null; c ??= await Open();
        try
        {
            using var q = Cmd(c, $"SELECT {CharacterFields} FROM {G}CharInfo " + (tx != null ? "WITH(UPDLOCK,HOLDLOCK) " : "") + "WHERE charPropID=@id", tx, P("@id", id, SqlDbType.Int));
            var rows = await Rows(q); if (rows.Count != 1) throw new ApiError(404, "ไม่พบตัวละคร"); return rows[0];
        }
        finally { if (own) c.Dispose(); }
    }
    public async Task<List<int>> AccountIds(SqlConnection c, SqlTransaction? tx, int charId)
    {
        // In this package only charname_1 contains account propid. Tables 2..4
        // contain character names only, so they cannot establish ownership.
        var sql = $"SELECT DISTINCT propid FROM {M}charname_1 WHERE charpropid=@id";
        using var q = Cmd(c, sql, tx, P("@id", charId, SqlDbType.Int)); using var r = await q.ExecuteReaderAsync();
        var ids = new List<int>(); while (await r.ReadAsync()) ids.Add(Convert.ToInt32(r[0])); return ids.Distinct().ToList();
    }
    public static readonly Dictionary<string, (long min, long max, SqlDbType type)> Limits = new(StringComparer.Ordinal)
    {
        ["Lv"]=(1,350,SqlDbType.SmallInt),["hero"]=(0,2,SqlDbType.TinyInt),["Exp"]=(0,long.MaxValue,SqlDbType.BigInt),["ecLv"]=(0,255,SqlDbType.TinyInt),["ecExp"]=(0,int.MaxValue,SqlDbType.Int),
        ["HP"]=(0,65535,SqlDbType.Int),["SP"]=(0,65535,SqlDbType.Int),["STM"]=(0,65535,SqlDbType.Int),
        ["Str"]=(0,10000,SqlDbType.Int),["Dex"]=(0,10000,SqlDbType.Int),["Esp"]=(0,10000,SqlDbType.Int),["Spt"]=(0,10000,SqlDbType.Int),["Int"]=(0,10000,SqlDbType.Int),
        ["lvpoint"]=(0,100000,SqlDbType.Int),["skpoint"]=(0,255,SqlDbType.TinyInt),["money"]=(0,int.MaxValue,SqlDbType.Int),["bankmoney"]=(0,int.MaxValue,SqlDbType.Int),
        ["ccity"]=(0,255,SqlDbType.TinyInt),["cmap"]=(1,31,SqlDbType.TinyInt),["x"]=(short.MinValue,short.MaxValue,SqlDbType.SmallInt),["z"]=(short.MinValue,short.MaxValue,SqlDbType.SmallInt),["struct"]=(short.MinValue,short.MaxValue,SqlDbType.SmallInt),["layer"]=(0,255,SqlDbType.TinyInt)
    };
    public static readonly Dictionary<string, string[]> Groups = new()
    {
        ["stats"]=["Lv","hero","Exp","ecLv","ecExp","HP","SP","STM","Str","Dex","Esp","Spt","Int","lvpoint","skpoint"],
        ["money"]=["money","bankmoney"],
        ["location"]=["ccity","cmap","x","z","struct","layer"]
    };
    public async Task<Dictionary<string, object?>?> CharacterOwner(int charId)
    {
        using var c = await Open();
        var ids = await AccountIds(c, null, charId);
        if (ids.Count != 1) return null;
        int propId = ids[0];
        using var q = Cmd(c, $"SELECT TOP 1 propid, id_loginid FROM {M}chr_log_info WHERE propid=@id", null, P("@id", propId, SqlDbType.Int));
        var rows = await Rows(q);
        if (rows.Count != 1) return null;
        int pts = 0;
        try
        {
            using var wq = Cmd(c, $"SELECT TOP 1 PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", propId, SqlDbType.Int));
            var v = await wq.ExecuteScalarAsync();
            if (v != null && v != DBNull.Value) pts = Convert.ToInt32(v);
        }
        catch { }
        return new Dictionary<string, object?> { ["memberPropId"] = propId, ["loginId"] = rows[0]["id_loginid"]?.ToString()?.Trim(), ["pointsBalance"] = pts };
    }
    private static bool TryGetCp874ByteLength(string s, out int byteLen)
    {
        byteLen = 0;
        foreach (char ch in s)
        {
            if (ch <= 0x7F || (ch >= '\u0E01' && ch <= '\u0E3A') || (ch >= '\u0E3F' && ch <= '\u0E5B'))
                byteLen++;
            else
                return false;
        }
        return true;
    }
    public async Task RenameCharacter(int id, RenameCharacterRequest r, Actor a)
    {
        Reason(r.Reason);
        string newName = (r.NewName ?? "").Trim();
        if (!Regex.IsMatch(newName, @"\A[A-Za-z0-9\u0E01-\u0E5B_\-]{2,15}\z"))
            throw new ApiError(400, "ชื่อตัวละครต้องยาว 2–15 ตัวอักษร และใช้ได้เฉพาะภาษาไทย อังกฤษ ตัวเลข _ หรือ - เท่านั้น");
        if (!TryGetCp874ByteLength(newName, out int cp874Len) || cp874Len > 15)
            throw new ApiError(400, "ชื่อตัวละครไม่รองรับในรหัสภาษา Windows-874 หรือยาวเกิน 15 ไบต์");
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var sessions = Cmd(c, $"SELECT propid FROM {M}LoginTable WITH(TABLOCKX,HOLDLOCK)", tx);
            var online = await Rows(sessions);
            var before = await Character(id, c, tx);
            if (!TokensEqual(Token(before), r.EditToken)) throw new ApiError(409, "ข้อมูลเปลี่ยนแล้ว กรุณาโหลดตัวละครใหม่");
            if (Convert.ToByte(before["used"]) != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
            if (s.GameRunning())
            {
                var ids = await AccountIds(c, tx, id);
                if (ids.Count != 1) throw new ApiError(409, "ยังยืนยันบัญชีเจ้าของไม่ได้ ต้องหยุดเซิร์ฟเวอร์เกมก่อนแก้ตัวละครนี้");
                if (online.Any(x => Convert.ToInt32(x["propid"]) == ids[0])) throw new ApiError(409, "บัญชีนี้ออนไลน์อยู่ ให้ออกจากเกมก่อน");
                using var settled = Cmd(c, $"SELECT CASE WHEN glogout IS NOT NULL AND (glogin IS NULL OR glogin<=glogout) AND glogout<=DATEADD(second,-30,GETDATE()) THEN 1 ELSE 0 END FROM {G}CharInfo WHERE charPropID=@id", tx, P("@id", id, SqlDbType.Int));
                if (before["glogout"] is not DateTime || Convert.ToInt32(await settled.ExecuteScalarAsync()) != 1)
                    throw new ApiError(409, "ต้องออกจากเกมและรออย่างน้อย 30 วินาที หรือหยุดเซิร์ฟเวอร์ก่อนแก้");
            }
            using var dup = Cmd(c, $"SELECT COUNT(*) FROM {G}CharInfo WHERE charName=@n AND charPropID<>@id", tx, P("@n", newName, SqlDbType.NVarChar, 20), P("@id", id, SqlDbType.Int));
            if (Convert.ToInt32(await dup.ExecuteScalarAsync()) > 0) throw new ApiError(409, "ชื่อตัวละครนี้ถูกใช้แล้ว");
            using var dupMap = Cmd(c, $"SELECT COUNT(*) FROM {M}charname_1 WHERE charname=@n AND charpropid<>@id", tx, P("@n", newName, SqlDbType.NVarChar, 20), P("@id", id, SqlDbType.Int));
            if (Convert.ToInt32(await dupMap.ExecuteScalarAsync()) > 0) throw new ApiError(409, "ชื่อตัวละครนี้ถูกใช้แล้วในตารางสมาชิก");
            using var upd = Cmd(c, $"UPDATE {G}CharInfo SET charName=@n WHERE charPropID=@id", tx, P("@n", newName, SqlDbType.NVarChar, 20), P("@id", id, SqlDbType.Int));
            if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "เปลี่ยนชื่อไม่สำเร็จ");
            using var updMap = Cmd(c, $"UPDATE {M}charname_1 SET charname=@n WHERE charpropid=@id", tx, P("@n", newName, SqlDbType.NVarChar, 20), P("@id", id, SqlDbType.Int));
            int mapRows = await updMap.ExecuteNonQueryAsync();
            if (mapRows != 1) throw new ApiError(409, mapRows == 0 ? "ไม่พบข้อมูลตัวละครในตาราง charname_1 จึงยกเลิกการเปลี่ยนชื่อ" : "พบข้อมูลตัวละครซ้ำในตาราง charname_1 จึงยกเลิกการเปลี่ยนชื่อ");
            var after = await Character(id, c, tx);
            await Audit(c, tx, a, "character.rename", id.ToString(), r.Reason.Trim(), before, after);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }
    public async Task ChangeCharacter(int id, CharacterChange r, Actor a)
    {
        Reason(r.Reason);
        if (string.IsNullOrEmpty(r.Group) || r.Values == null || !Groups.TryGetValue(r.Group, out var allowed) || r.Values.Count == 0 || r.Values.Keys.Any(k => !allowed.Contains(k))) throw new ApiError(400, "พบช่องข้อมูลที่ไม่ได้รับอนุญาต");
        var values = new Dictionary<string, object?>();
        foreach (var kv in r.Values)
        {
            var lim = Limits[kv.Key];
            if (!long.TryParse(kv.Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out long n) || n < lim.min || n > lim.max) throw new ApiError(400, "ค่า " + kv.Key + " อยู่นอกช่วงที่อนุญาต");
            values[kv.Key] = lim.type switch { SqlDbType.BigInt => n, SqlDbType.TinyInt => (object)(byte)n, SqlDbType.SmallInt => (short)n, _ => (int)n };
        }
        if (r.Group == "location" && allowed.Any(x => !r.Values.ContainsKey(x))) throw new ApiError(400, "การย้ายต้องส่งตำแหน่งครบทั้ง 6 ช่อง");
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            // Serialize against native login inserts while checking offline status.
            using var sessions = Cmd(c, $"SELECT propid FROM {M}LoginTable WITH(TABLOCKX,HOLDLOCK)", tx);
            var online = await Rows(sessions);
            var before = await Character(id, c, tx);
            if (!TokensEqual(Token(before), r.EditToken)) throw new ApiError(409, "ข้อมูลเปลี่ยนแล้ว กรุณาโหลดตัวละครใหม่");
            if (Convert.ToByte(before["used"]) != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
            if (s.GameRunning())
            {
                var ids = await AccountIds(c, tx, id);
                if (ids.Count != 1) throw new ApiError(409, "ยังยืนยันบัญชีเจ้าของไม่ได้ ต้องหยุดเซิร์ฟเวอร์เกมก่อนแก้ตัวละครนี้");
                if (online.Any(x => Convert.ToInt32(x["propid"]) == ids[0])) throw new ApiError(409, "บัญชีนี้ออนไลน์อยู่ ให้ออกจากเกมก่อน");
                // Compare against SQL Server time (same clock that wrote glogout), not the
                // web/GM host clock, so clock skew or timezone differences cannot bypass the guard.
                using var settled = Cmd(c, $"SELECT CASE WHEN glogout IS NOT NULL AND (glogin IS NULL OR glogin<=glogout) AND glogout<=DATEADD(second,-30,GETDATE()) THEN 1 ELSE 0 END FROM {G}CharInfo WHERE charPropID=@id", tx, P("@id", id, SqlDbType.Int));
                if (before["glogout"] is not DateTime || Convert.ToInt32(await settled.ExecuteScalarAsync()) != 1)
                    throw new ApiError(409, "ต้องออกจากเกมและรออย่างน้อย 30 วินาที หรือหยุดเซิร์ฟเวอร์ก่อนแก้");
            }
            if (r.Group == "location")
            {
                using var mapq = Cmd(c, $"SELECT COUNT(*) FROM {G}mapprop WHERE mid=@map AND city=@city", tx, P("@map", values["cmap"], SqlDbType.Int), P("@city", values["ccity"], SqlDbType.Int));
                if (Convert.ToInt32(await mapq.ExecuteScalarAsync()) != 1) throw new ApiError(400, "เมืองและแผนที่ไม่ตรงกับ mapprop");
            }
            var ps = new List<SqlParameter> { P("@id", id, SqlDbType.Int) }; var set = new List<string>();
            foreach (var kv in values) { set.Add("[" + kv.Key + "]=@v" + ps.Count); ps.Add(P("@v" + ps.Count, kv.Value, Limits[kv.Key].type)); }
            using var update = Cmd(c, $"UPDATE {G}CharInfo SET " + string.Join(",", set) + " WHERE charPropID=@id", tx, ps.ToArray());
            if (await update.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "จำนวนตัวละครที่แก้ไม่ถูกต้อง");
            var after = await Character(id, c, tx);
            await Audit(c, tx, a, "character." + r.Group, id.ToString(), r.Reason.Trim(), before, after); tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }
    public async Task<List<Dictionary<string, object?>>> Gms(SqlConnection? c = null, SqlTransaction? tx = null)
    {
        bool own = c == null; c ??= await Open();
        try
        {
            using var q = Cmd(c, $"SELECT mindex,mpropid,mlogin_id,ip,port,ac_1,ac_2,ac_3,ac_4,ac_5 FROM {G}manage " + (tx != null ? "WITH(TABLOCKX,HOLDLOCK) " : "") + "ORDER BY mpropid", tx);
            return await Rows(q);
        }
        finally { if (own) c.Dispose(); }
    }
    public async Task ChangeGm(int? id, GmChange r, Actor a, bool delete = false)
    {
        Reason(r.Reason); if (s.GameRunning()) throw new ApiError(409, "หยุดเซิร์ฟเวอร์เกมก่อนเปลี่ยนบัญชี GM แล้วเปิดใหม่เพื่อโหลดสิทธิ์");
        if (!delete) { GameLogin(r.Login); if (id == null || !string.IsNullOrEmpty(r.Password)) GamePassword(r.Password); }
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            var rows = await Gms(c, tx); Dictionary<string, object?>? before = null;
            if (id != null)
            {
                var matches = rows.Where(x => Convert.ToInt32(x["mpropid"]) == id).ToList();
                if (matches.Count != 1) throw new ApiError(409, "รหัส GM ไม่เป็นเอกลักษณ์หรือไม่พบ"); before = matches[0];
                if (!TokensEqual(Token(before), r.EditToken)) throw new ApiError(409, "ข้อมูล GM เปลี่ยนแล้ว กรุณาโหลดใหม่");
                if (delete && rows.Count <= 1) throw new ApiError(409, "ไม่อนุญาตให้ลบ GM คนสุดท้าย");
            }
            if (delete)
            {
                using var del = Cmd(c, $"DELETE FROM {G}manage WHERE mpropid=@id", tx, P("@id", id, SqlDbType.Int));
                if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "ลบไม่สำเร็จ");
                await Audit(c, tx, a, "gm.delete", id.ToString()!, r.Reason, before, null);
            }
            else
            {
                if (rows.Any(x => Convert.ToInt32(x["mpropid"]) != id && string.Equals((string?)x["mlogin_id"], r.Login, StringComparison.OrdinalIgnoreCase))) throw new ApiError(409, "ชื่อ GM นี้ถูกใช้แล้ว");
                Dictionary<string, object?>? template = null;
                if (id == null)
                {
                    var templates = rows.Where(x => Convert.ToInt32(x["mpropid"]) == r.TemplateId).ToList();
                    if (templates.Count > 1) throw new ApiError(409, "GM ต้นแบบมีรหัสซ้ำ กรุณาเลือกต้นแบบอื่น");
                    template = templates.Count == 1 ? templates[0] : null;
                    if (template == null) throw new ApiError(400, "ต้องเลือก GM ต้นแบบที่มีอยู่จริง เพื่อไม่เดาค่าสิทธิ์");
                    var occupied = rows.Select(x => Convert.ToInt32(x["mpropid"])).ToHashSet();
                    var validIds = occupied.Where(x => x > 0 && x < 100000).ToArray();
                    int next = validIds.Length == 0 ? 10000 : validIds.Max() + 1;
                    if (next >= 100000) next = Enumerable.Range(10000, 90000).FirstOrDefault(x => !occupied.Contains(x));
                    if (next <= 0 || occupied.Contains(next)) throw new ApiError(409, "ช่วงรหัส GM เต็มหรือไม่ตรงกับ native client");
                    id = next;
                    using var ins = Cmd(c, $"INSERT {G}manage(mindex,mpropid,mlogin_id,mlogin_pw,ip,port,ac_1,ac_2,ac_3,ac_4,ac_5) SELECT @index,@id,@login,@password,ip,port,ac_1,ac_2,ac_3,ac_4,ac_5 FROM {G}manage WHERE mpropid=@template", tx,
                        P("@index", rows.Max(x => Convert.ToInt32(x["mindex"])) + 1, SqlDbType.Int), P("@id", id, SqlDbType.Int), P("@login", r.Login, SqlDbType.VarChar, 15), P("@password", r.Password, SqlDbType.VarChar, 15), P("@template", r.TemplateId, SqlDbType.Int));
                    if (await ins.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "GM ต้นแบบมีรหัสซ้ำ");
                }
                else
                {
                    using var update = Cmd(c, $"UPDATE {G}manage SET mlogin_id=@login" + (!string.IsNullOrEmpty(r.Password) ? ",mlogin_pw=@password" : "") + " WHERE mpropid=@id", tx,
                        P("@id", id, SqlDbType.Int), P("@login", r.Login, SqlDbType.VarChar, 15), P("@password", r.Password, SqlDbType.VarChar, 15));
                    if (await update.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "แก้ GM ไม่สำเร็จ");
                }
                var afterRows = (await Gms(c, tx)).Where(x => Convert.ToInt32(x["mpropid"]) == id).ToList();
                if (afterRows.Count != 1) throw new ApiError(409, "รหัส GM ไม่เป็นเอกลักษณ์หลังบันทึก จึงยกเลิกการเปลี่ยน");
                var after = afterRows[0];
                await Audit(c, tx, a, before == null ? "gm.create" : "gm.update", id.ToString()!, r.Reason, before, new { account = after, passwordChanged = !string.IsNullOrEmpty(r.Password), template = template?["mpropid"] });
            }
            if (s.GameRunning()) throw new ApiError(409, "เกมเริ่มทำงานระหว่างแก้ GM จึงยกเลิกการเปลี่ยน");
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }
}
