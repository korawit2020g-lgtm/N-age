using System.Data;
using System.Data.SqlClient;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Identity;
using NageWeb;

namespace NageGmTool;

sealed class DirectSqlSession : IDisposable
{
    readonly ConnectionProfile profile;
    string sqlPassword, windowsPassword;
    readonly WebSettings? testSettings;
    // Session state is read by concurrent ApiClient.Send calls (Task.Run); every
    // access goes through stateLock and each request works on captured locals.
    Db? db;
    GameProcessGuard? guard;
    AdminUser? user;
    DateTime issued, lastUse;
    readonly object stateLock = new();
    readonly Queue<DateTime> writes = new();
    readonly object rateLock = new();
    static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);
    // One PBKDF2 verification is always performed, even for unknown, disabled or locked accounts.
    static readonly Lazy<string> DummyHash = new(() => SqlConnectionService.Hasher.HashPassword(null!, "unavailable-account-" + Guid.NewGuid().ToString("N")));
    const string Expired = "การเข้าสู่ระบบหมดอายุ กรุณาเข้าสู่ระบบใหม่";
    public string UserName { get { lock (stateLock) return user?.UserName ?? ""; } }
    public string Role { get { lock (stateLock) return user?.Role ?? ""; } }
    public bool Testing => testSettings?.Testing == true;
    public DirectSqlSession(ConnectionProfile p, string password, string windowsPassword)
    { profile = p with { }; profile.Validate(); sqlPassword = password; this.windowsPassword = windowsPassword; }
    internal DirectSqlSession(WebSettings settings)
    {
        settings.Validate(); if (!settings.Testing) throw new ArgumentException("Only isolated QA settings are accepted");
        testSettings = settings; profile = new() { Host = "localhost", GameDatabase = settings.GameDatabase, MemberDatabase = settings.MemberDatabase, AdminDatabase = settings.AdminDatabase, Authentication = "Windows" }; sqlPassword = windowsPassword = "";
    }
    public async Task Login(string name, string password)
    {
        lock (stateLock) user = null;
        try
        {
            Db d; GameProcessGuard? g = null;
            if (testSettings != null) { d = new Db(testSettings); await d.Check(); }
            else { var connected = await SqlConnectionService.Connect(profile, sqlPassword, windowsPassword); d = connected.db; g = connected.guard; }
            lock (stateLock) { db = d; guard = g; }
            if (name.Length > 32 || password.Length > 128) throw new ApiError(400, "ชื่อหรือรหัสไม่ถูกต้อง");
            var candidate = await d.FindAdmin(name);
            using var c = await d.Open();
            // Lock state is evaluated with the SQL Server clock, not the workstation clock.
            bool locked = false;
            if (candidate != null)
            {
                using var state = Db.Cmd(c, $"SELECT CASE WHEN LockedUntil>GETUTCDATE() THEN 1 ELSE 0 END FROM {d.W}AdminUsers WHERE Id=@id", null, Db.P("@id", candidate.Id, SqlDbType.Int));
                locked = Convert.ToInt32(await state.ExecuteScalarAsync() ?? 0) == 1;
            }
            bool eligible = candidate is { Enabled: true } && !locked;
            bool valid;
            if (eligible) valid = SqlConnectionService.Hasher.VerifyHashedPassword(candidate!, candidate!.PasswordHash, password) != PasswordVerificationResult.Failed;
            else { _ = SqlConnectionService.Hasher.VerifyHashedPassword(null!, DummyHash.Value, password); valid = false; }
            if (!valid)
            {
                if (candidate != null)
                {
                    // Atomic: an expired lock restarts the counter, an active lock is never extended.
                    using var fail = Db.Cmd(c, $"UPDATE {d.W}AdminUsers SET " +
                        "FailedLogins=CASE WHEN LockedUntil IS NOT NULL AND LockedUntil<=GETUTCDATE() THEN 1 ELSE FailedLogins+1 END," +
                        "LockedUntil=CASE WHEN LockedUntil IS NOT NULL AND LockedUntil<=GETUTCDATE() THEN NULL WHEN FailedLogins+1>=5 THEN DATEADD(minute,15,GETUTCDATE()) ELSE LockedUntil END " +
                        "WHERE Id=@id AND (LockedUntil IS NULL OR LockedUntil<=GETUTCDATE())", null, Db.P("@id", candidate.Id, SqlDbType.Int));
                    await fail.ExecuteNonQueryAsync();
                }
                throw new ApiError(401, "ชื่อหรือรหัสผู้ดูแล GMTool ไม่ถูกต้อง หรือบัญชีถูกพักชั่วคราว (คนละบัญชีกับ SQL Login)");
            }
            using (var ok = Db.Cmd(c, $"UPDATE {d.W}AdminUsers SET FailedLogins=0,LockedUntil=NULL WHERE Id=@id", null, Db.P("@id", candidate!.Id, SqlDbType.Int))) await ok.ExecuteNonQueryAsync();
            lock (stateLock) { user = candidate; issued = lastUse = DateTime.UtcNow; }
        }
        catch (ApiError e) { throw new ApiException(e.Status, e.Message); }
        catch (SqlException e) { throw new ApiException(503, SqlConnectionService.Error(e)); }
    }
    async Task<(Actor actor, Db db)> Current()
    {
        Db d; AdminUser u;
        lock (stateLock)
        {
            if (db == null || user == null || DateTime.UtcNow - issued > TimeSpan.FromHours(8) || DateTime.UtcNow - lastUse > TimeSpan.FromMinutes(30)) throw new ApiError(401, Expired);
            d = db; u = user;
        }
        var fresh = await d.FindAdmin(id: u.Id);
        lock (stateLock)
        {
            // Logout or another request may have ended the session while the query ran.
            if (user == null || !ReferenceEquals(db, d) || user.Id != u.Id) throw new ApiError(401, Expired);
            if (fresh == null || !fresh.Enabled || fresh.Stamp != u.Stamp || fresh.Role is not ("owner" or "editor" or "viewer")) { user = null; throw new ApiError(401, "บัญชีหรือสิทธิ์เปลี่ยนแล้ว กรุณาเข้าสู่ระบบใหม่"); }
            user = fresh; lastUse = DateTime.UtcNow;
        }
        return (new(fresh.Id, fresh.UserName, fresh.Role, "sql-direct:" + Environment.MachineName[..Math.Min(Environment.MachineName.Length, 48)]), d);
    }
    static void RequireRole(Actor actor, params string[] roles) { if (!roles.Contains(actor.Role)) throw new ApiError(403, "บัญชีนี้ไม่มีสิทธิ์ทำรายการ"); }
    void RequireStopped()
    {
        GameProcessGuard? g; lock (stateLock) g = guard;
        if (g != null) g.RequireStopped();
        else if (testSettings?.GameRunning() != false) throw new ApiError(409, "หยุดโปรแกรมเกมทั้งหมดก่อนแก้ข้อมูลนี้");
    }
    static T Body<T>(object? body) => JsonSerializer.Deserialize<T>(JsonSerializer.Serialize(body), Json) ?? throw new ApiError(400, "ข้อมูลไม่ครบ");
    static string Search(Dictionary<string, string> query) => query.GetValueOrDefault("q", "")[..Math.Min(query.GetValueOrDefault("q", "").Length, 64)];
    public async Task<JsonNode> Send(string path, string method, object? body)
    {
        try
        {
            if (path.Length > 1024 || !path.StartsWith("/api/", StringComparison.Ordinal) || path.Contains('#')) throw new ApiError(400, "คำขอไม่ถูกต้อง");
            int split = path.IndexOf('?'); string route = split < 0 ? path : path[..split];
            var query = new Dictionary<string, string>(StringComparer.Ordinal);
            if (split >= 0) foreach (string pair in path[(split + 1)..].Split('&', StringSplitOptions.RemoveEmptyEntries))
            { var kv = pair.Split('=', 2); if (!query.TryAdd(Uri.UnescapeDataString(kv[0]), Uri.UnescapeDataString(kv.Length == 2 ? kv[1].Replace('+', ' ') : ""))) throw new ApiError(400, "พารามิเตอร์ซ้ำ"); }
            if (route == "/api/public/info" && method == "GET") return JsonSerializer.SerializeToNode(new { testing = Testing }, Json)!;
            var (actor, d) = await Current();
            void Require(params string[] roles) => RequireRole(actor, roles);
            if (method != "GET")
            {
                lock (rateLock)
                {
                    var now = DateTime.UtcNow; while (writes.TryPeek(out var first) && now - first > TimeSpan.FromMinutes(1)) writes.Dequeue();
                    if (writes.Count >= 60) throw new ApiError(429, "ทำรายการถี่เกินไป กรุณารอสักครู่"); writes.Enqueue(now);
                }
            }
            object result;
            if (route == "/api/admin/me" && method == "GET") result = new { name = actor.Name, role = actor.Role, testing = Testing };
            else if (route == "/api/admin/capabilities" && method == "GET") result = new { version = 2, inventory = true, itemGrant = true, skills = true, packedRestore = true, directSql = true, contentEditor = true, worldEditor = true };
            else if (route == "/api/admin/status" && method == "GET")
            {
                var counts = await d.Query($"SELECT (SELECT COUNT(propid) FROM {d.M}chr_log_info) AS accounts,(SELECT COUNT(charPropID) FROM {d.G}CharInfo WHERE used=1) AS characters,(SELECT COUNT(mpropid) FROM {d.G}manage) AS gms,(SELECT COUNT(Id) FROM {d.W}AdminAuditLog) AS audits");
                GameProcessGuard? g; lock (stateLock) g = guard;
                var state = g?.Check() ?? new GameState(true, testSettings!.GameRunning(), "ฐานทดสอบแยก");
                result = new { counts = counts[0], gameRunning = state.Running, gameStateKnown = state.Known, gameStatus = state.Message, warning = "SQL Direct · SetChrValue เดิมอาจปรับทั้งตารางและล้าง EXP เมื่อ Lv>300 เครื่องมือนี้ไม่เรียก procedure ดังกล่าว" };
            }
            else if (route == "/api/admin/accounts" && method == "GET") result = await d.Query($"SELECT TOP 50 propid,id_loginid,sta_num,id_eday,type_num,id_lev FROM {d.M}chr_log_info WHERE id_loginid LIKE @q ESCAPE '~' ORDER BY propid DESC", Db.P("@q", Db.Like(Search(query)), SqlDbType.VarChar, 150));
            else if (route == "/api/admin/characters" && method == "GET") result = await d.Query($"SELECT TOP 50 charPropID,charName,Lv,used,money,bankmoney,ccity,cmap FROM {d.G}CharInfo WHERE charName LIKE @q ESCAPE '~' OR CONVERT(varchar(16),charPropID)=@id ORDER BY charPropID", Db.P("@q", Db.Like(Search(query)), SqlDbType.NVarChar, 150), Db.P("@id", Search(query), SqlDbType.VarChar, 64));
            else if (route == "/api/admin/maps" && method == "GET") result = await d.Query($"SELECT mid,mapname,city,px,pz,logx,logz FROM {d.G}mapprop ORDER BY mid");
            else if (route == "/api/admin/items" && method == "GET") result = await d.ItemCatalog(Search(query));
            else if (route == "/api/admin/items/batch" && method == "GET") result = await ItemBatch(d, query.GetValueOrDefault("ids", ""));
            else if (route is "/api/admin/content/items" or "/api/admin/content/npcs" or "/api/admin/content/spawns" or "/api/admin/content/shops" && method == "GET")
                result=await d.ContentCatalog(route[(route.LastIndexOf('/')+1)..],Search(query));
            else if (route == "/api/admin/content/backups" && method == "GET")
            {
                Require("owner");
                if(!int.TryParse(query.GetValueOrDefault("id"),out int contentId)||contentId<1)throw new ApiError(400,"รหัสต้นแบบไม่ถูกต้อง");
                result=await d.ContentBackups(query.GetValueOrDefault("resource", ""),contentId,actor);
            }
            else if (Regex.Match(route,@"^/api/admin/content/backups/([A-Fa-f0-9]{32})$") is { Success:true } contentBackup && method == "GET")
            { Require("owner");result=await d.ContentBackup(contentBackup.Groups[1].Value,actor); }
            else if (route == "/api/admin/content/restore" && method == "POST")
            { Require("owner");RequireStopped();result=new{message="คืนค่าต้นแบบและสำรองก่อนคืนแล้ว",backupId=await d.RestoreContent(Body<ContentRestore>(body),actor)}; }
            else if (Regex.Match(route,@"^/api/admin/content/(items|npcs|spawns|shops)/([1-9][0-9]*)$") is { Success:true } content && int.TryParse(content.Groups[2].Value,out int contentRecordId))
            {
                string resource=content.Groups[1].Value;
                if(method=="GET")result=await d.ContentDefinition(resource,contentRecordId);
                else if(method=="PATCH")
                { Require("owner");RequireStopped();result=new{message="บันทึกต้นแบบและสำรองแล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดค่า",backupId=await d.ChangeContent(resource,contentRecordId,Body<ContentChange>(body),actor)}; }
                else throw new ApiError(404,"ไม่รองรับคำขอนี้");
            }
            else if (Regex.Match(route, @"^/api/admin/characters/([1-9][0-9]*)(?:/(inventory|skills|packed-backups|packed-restore))?$") is { Success: true } chr && int.TryParse(chr.Groups[1].Value, out int id))
            {
                string action = chr.Groups[2].Value;
                if (action == "" && method == "GET") { var row = await d.Character(id); row["editToken"] = Db.Token(row); result = row; }
                else if (action == "" && method == "PATCH") { Require("owner", "editor"); await d.ChangeCharacter(id, Body<CharacterChange>(body), actor); result = new { message = "บันทึกตัวละครและประวัติแล้ว" }; }
                else if (action == "inventory" && method == "GET") result = await d.Inventory(id);
                else if (action == "inventory" && method == "POST") { Require("owner"); RequireStopped(); result = new { message = "บันทึกไอเทมและสำรองแล้ว", backupId = await d.ChangeInventory(id, Body<InventoryChange>(body), actor) }; }
                else if (action == "skills" && method == "GET") result = await d.Skills(id);
                else if (action == "skills" && method == "PATCH") { Require("owner"); RequireStopped(); result = new { message = "บันทึกสกิลและสำรองแล้ว", backupId = await d.ChangeSkills(id, Body<SkillChange>(body), actor) }; }
                else if (action == "packed-backups" && method == "GET") { Require("owner"); result = await d.PackedBackups(id, query.GetValueOrDefault("scope")); }
                else if (action == "packed-restore" && method == "POST") { Require("owner"); RequireStopped(); result = new { message = "คืนข้อมูลพร้อมสำรองก่อนคืนแล้ว", backupId = await d.RestorePacked(id, Body<PackedRestore>(body), actor) }; }
                else throw new ApiError(404, "ไม่รองรับคำขอนี้");
            }
            else if (route == "/api/admin/gms" && method == "GET") { Require("owner"); var rows = await d.Gms(); foreach (var row in rows) row["editToken"] = Db.Token(row); result = rows; }
            else if (route == "/api/admin/gms" && method == "POST") { Require("owner"); RequireStopped(); await d.ChangeGm(null, Body<GmChange>(body), actor); result = new { message = "สร้าง GM แล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดบัญชี" }; }
            else if (Regex.Match(route, @"^/api/admin/gms/([1-9][0-9]*)$") is { Success: true } gm && int.TryParse(gm.Groups[1].Value, out int gmId) && method is "PATCH" or "DELETE")
            { Require("owner"); RequireStopped(); await d.ChangeGm(gmId, Body<GmChange>(body), actor, method == "DELETE"); result = new { message = "บันทึกบัญชี GM แล้ว" }; }
            else if (route == "/api/admin/audit" && method == "GET") { Require("owner"); result = await d.Query($"SELECT TOP 100 Id,Actor,Action,Target,Reason,BeforeJson,AfterJson,Ip,CreatedUtc FROM {d.W}AdminAuditLog ORDER BY Id DESC"); }
            else if (route == "/api/admin/users" && method == "GET") { Require("owner"); result = await d.Query($"SELECT Id,UserName,Role,Enabled,CreatedUtc FROM {d.W}AdminUsers ORDER BY Id"); }
            else if (route == "/api/admin/users" && method == "POST") { Require("owner"); await SaveAdmin(d, null, Body<AdminChange>(body), actor); result = new { message = "สร้างผู้ดูแล GMTool แล้ว" }; }
            else if (Regex.Match(route, @"^/api/admin/users/([1-9][0-9]*)$") is { Success: true } admin && int.TryParse(admin.Groups[1].Value, out int adminId) && method == "PATCH")
            { Require("owner"); await SaveAdmin(d, adminId, Body<AdminChange>(body), actor); result = new { message = "แก้ผู้ดูแลและยกเลิก session เก่าแล้ว" }; }
            else throw new ApiError(404, "ไม่รองรับคำขอนี้");
            return JsonSerializer.SerializeToNode(result, Json)!;
        }
        catch (ApiError e) { if (e.Status == 401) lock (stateLock) user = null; throw new ApiException(e.Status, e.Message); }
        catch (SqlException e) { throw new ApiException(503, SqlConnectionService.Error(e)); }
    }
    // SQL Direct only: resolves up to 100 exact ItemIDs (Thai-name search) in one query
    // instead of one connection per id.
    static async Task<List<Dictionary<string, object?>>> ItemBatch(Db d, string text)
    {
        var ids = new List<int>();
        foreach (string part in text.Split(',', StringSplitOptions.RemoveEmptyEntries))
            if (!int.TryParse(part, System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out int id) || id < 1 || id > 65535) throw new ApiError(400, "รหัสไอเทมไม่ถูกต้อง");
            else if (!ids.Contains(id)) ids.Add(id);
        if (ids.Count == 0) return [];
        if (ids.Count > 100) throw new ApiError(400, "ค้นหาได้ครั้งละไม่เกิน 100 รหัส");
        var ps = ids.Select((id, n) => Db.P("@i" + n, id, SqlDbType.Int)).ToArray();
        return await d.Query($"SELECT ItemID,ItemName,durability,maxcount,item_part,catag FROM {d.G}iteminfo WHERE ItemID IN (" + string.Join(',', ps.Select(p => p.ParameterName)) + ") ORDER BY ItemID", ps);
    }
    async Task SaveAdmin(Db d, int? id, AdminChange r, Actor actor)
    {
        Db.Reason(r.Reason);
        if (!Regex.IsMatch(r.UserName ?? "", @"^[A-Za-z0-9_]{3,32}$") || r.Role is not ("owner" or "editor" or "viewer")) throw new ApiError(400, "ชื่อหรือสิทธิ์ผู้ดูแลไม่ถูกต้อง");
        if (id == null || !string.IsNullOrEmpty(r.Password)) if (r.Password == null || r.Password.Length < 12 || r.Password.Length > 128) throw new ApiError(400, "รหัสผู้ดูแลต้องยาว 12–128 ตัว");
        using var c = await d.Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var gate = Db.Cmd(c, $"SELECT Id FROM {d.W}AdminUsers WITH(TABLOCKX,HOLDLOCK)", tx); await Db.Rows(gate);
            var before = id != null ? await d.FindAdmin(id: id, c: c, tx: tx) : null;
            if (id != null && before == null) throw new ApiError(404, "ไม่พบผู้ดูแล");
            if (before?.Id == actor.Id && (!r.Enabled || r.Role != "owner")) throw new ApiError(409, "ไม่ให้ปิดหรือลดสิทธิ์บัญชีที่กำลังใช้งาน");
            using var owners = Db.Cmd(c, $"SELECT COUNT(*) FROM {d.W}AdminUsers WHERE Enabled=1 AND Role='owner'", tx);
            if (before is { Enabled: true, Role: "owner" } && (!r.Enabled || r.Role != "owner") && Convert.ToInt32(await owners.ExecuteScalarAsync()) <= 1) throw new ApiError(409, "ต้องเหลือ owner อย่างน้อยหนึ่งบัญชี");
            using var exists = Db.Cmd(c, $"SELECT COUNT(*) FROM {d.W}AdminUsers WHERE UserName=@name AND Id<>@id", tx, Db.P("@name", r.UserName, SqlDbType.VarChar, 32), Db.P("@id", id ?? 0, SqlDbType.Int));
            if (Convert.ToInt32(await exists.ExecuteScalarAsync()) > 0) throw new ApiError(409, "ชื่อผู้ดูแลถูกใช้แล้ว");
            var hash = string.IsNullOrEmpty(r.Password) ? before!.PasswordHash : SqlConnectionService.Hasher.HashPassword(null!, r.Password);
            using var save = Db.Cmd(c, id == null ? $"INSERT {d.W}AdminUsers(UserName,PasswordHash,Role,Enabled,SecurityStamp) VALUES(@name,@hash,@role,@enabled,@stamp)" : $"UPDATE {d.W}AdminUsers SET UserName=@name,PasswordHash=@hash,Role=@role,Enabled=@enabled,SecurityStamp=@stamp,FailedLogins=0,LockedUntil=NULL WHERE Id=@id", tx,
                Db.P("@id", id ?? 0, SqlDbType.Int), Db.P("@name", r.UserName, SqlDbType.VarChar, 32), Db.P("@hash", hash, SqlDbType.NVarChar, 512), Db.P("@role", r.Role, SqlDbType.VarChar, 16), Db.P("@enabled", r.Enabled, SqlDbType.Bit), Db.P("@stamp", Guid.NewGuid().ToString("N"), SqlDbType.VarChar, 64));
            await save.ExecuteNonQueryAsync();
            await d.Audit(c, tx, actor, id == null ? "webadmin.create" : "webadmin.update", r.UserName!, r.Reason, before == null ? null : new { before.Id, before.UserName, before.Role, before.Enabled }, new { r.UserName, r.Role, r.Enabled, passwordChanged = !string.IsNullOrEmpty(r.Password) }); tx.Commit();
        }
        catch { try { tx.Rollback(); } catch (Exception) { /* keep the original failure */ } throw; }
    }
    public void Logout() { lock (stateLock) { user = null; issued = lastUse = default; } }
    public void Dispose()
    {
        Logout();
        if (testSettings == null)
        {
            // Pooled connections must not keep credentials alive after the session ends.
            foreach (string database in new[] { "master", profile.AdminDatabase })
                try { using var c = new SqlConnection(profile.ConnectionString(sqlPassword, database)); SqlConnection.ClearPool(c); } catch (Exception) { }
        }
        lock (stateLock) { sqlPassword = windowsPassword = ""; db = null; guard = null; }
    }
}
