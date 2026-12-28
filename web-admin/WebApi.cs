using System.Data;
using System.Security.Claims;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Antiforgery;
using Microsoft.AspNetCore.Authentication;
using Microsoft.AspNetCore.Authentication.Cookies;
using Microsoft.AspNetCore.Identity;
using Microsoft.AspNetCore.Mvc;

namespace NageWeb;
public static class WebApi
{
    public static Actor Current(HttpContext c)=>new(int.Parse(c.User.FindFirstValue(ClaimTypes.NameIdentifier)!),c.User.Identity!.Name!,c.User.FindFirstValue(ClaimTypes.Role)!,c.Connection.RemoteIpAddress?.ToString()??"unknown");
    public static bool IsAllowedOrigin(HttpContext c)
    {
        var origin = c.Request.Headers.Origin.ToString().TrimEnd('/');
        if (string.IsNullOrWhiteSpace(origin)) return false;
        var s = c.RequestServices.GetRequiredService<WebSettings>();
        var pub = (s.PublicOrigin ?? "").TrimEnd('/');
        var reqOrigin = (c.Request.Scheme + "://" + c.Request.Host.Value).TrimEnd('/');
        if (!string.IsNullOrWhiteSpace(pub))
        {
            if (string.Equals(origin, pub, StringComparison.OrdinalIgnoreCase)) return true;
            if (Uri.TryCreate(origin, UriKind.Absolute, out var ou) && ou.IsLoopback &&
                string.Equals(origin, reqOrigin, StringComparison.OrdinalIgnoreCase))
                return true;
            return false;
        }
        return string.Equals(origin, reqOrigin, StringComparison.OrdinalIgnoreCase);
    }
    public static async ValueTask<object?> Csrf(EndpointFilterInvocationContext f,EndpointFilterDelegate next)
    {
        var c=f.HttpContext;
        if(!c.Request.HasJsonContentType())throw new ApiError(415,"กรุณาส่งข้อมูลแบบ JSON");
        if(!IsAllowedOrigin(c))throw new ApiError(403,"Origin ไม่ตรงกับเว็บไซต์");
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);return await next(f);
    }
    // Every game client polls this, so the count is read from SQL at most once per 20 seconds.
    private const long OnlineCacheMs=20000;
    private static readonly SemaphoreSlim OnlineGate=new(1,1);
    private static int onlineCached;
    private static long onlineCachedTick=-OnlineCacheMs;
    // Written by ops/Restart-GameServersSafely.ps1: the planned restart time in Unix seconds. Null = nothing planned.
    private static long? RestartInSec(WebSettings s)
    {
        try
        {
            var file=Path.GetFullPath(Path.Combine(s.ServerRoot,"..","restart-notice.txt"));
            if(!File.Exists(file)||!long.TryParse(File.ReadAllText(file).Trim(),out var at))return null;
            long left=at-DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            return left is >= -60 and <= 7200?left:null;
        }
        catch(Exception e) when(e is IOException or UnauthorizedAccessException or ArgumentException){return null;}
    }
    private static async Task<int> OnlineCount(Db db)
    {
        await OnlineGate.WaitAsync();
        try
        {
            long now=Environment.TickCount64;
            if(now-onlineCachedTick>=OnlineCacheMs)
            {
                var rows=await db.Query($"SELECT COUNT(DISTINCT propid) AS n FROM {db.M}LoginTable WITH(NOLOCK)");
                onlineCached=Convert.ToInt32(rows[0]["n"]);
                onlineCachedTick=now;
            }
            return onlineCached;
        }
        finally{OnlineGate.Release();}
    }
    public static void Map(WebApplication app)
    {
        var db=app.Services.GetRequiredService<Db>();var s=app.Services.GetRequiredService<WebSettings>();var hasher=app.Services.GetRequiredService<PasswordHasher<AdminUser>>();
        var root=Path.Combine(AppContext.BaseDirectory,"pages");
        // One precomputed dummy hash: every non-verifying branch runs exactly one PBKDF2 verify.
        var dummyHash=hasher.HashPassword(null!,"unavailable-account-"+Guid.NewGuid().ToString("N"));
        ContentWebApi.Map(app,db);
        ShopWebApi.Map(app,db);
        PatchWebApi.Map(app);
        DatabaseWebApi.Map(app,db);
        app.MapGet("/",async c=>{c.Response.ContentType="text/html; charset=utf-8";await c.Response.SendFileAsync(Path.Combine(root,"register.html"));});
        app.MapGet("/admin/login",async c=>{c.Response.ContentType="text/html; charset=utf-8";await c.Response.SendFileAsync(Path.Combine(root,"login.html"));});
        app.MapGet("/admin",async c=>{c.Response.ContentType="text/html; charset=utf-8";await c.Response.SendFileAsync(Path.Combine(root,"admin.html"));}).RequireAuthorization();
        app.MapGet("/health",()=>Results.Ok(new{status="ok"}));
        app.MapGet("/api/csrf",(HttpContext c,IAntiforgery af)=>{c.Response.Headers.CacheControl="no-store";return Results.Ok(new{token=af.GetAndStoreTokens(c).RequestToken});}).RequireRateLimiting("read");
        app.MapPost("/api/register",async(RegisterRequest r,HttpContext c)=>{await db.Register(r,c.Connection.RemoteIpAddress?.ToString());return Results.Ok(new{message="สมัครสำเร็จ ใช้บัญชีเข้าเกมและหน้าสมาชิกได้เลย"});}).AddEndpointFilter(Csrf).RequireRateLimiting("register");
        app.MapPost("/api/admin/login",async(LoginRequest r,HttpContext c)=>
        {
            var ip=c.Connection.RemoteIpAddress?.ToString()??"unknown";
            if(r.UserName==null||r.UserName.Length>32||r.Password==null||r.Password.Length>128)throw new ApiError(400,"ชื่อหรือรหัสไม่ถูกต้อง");
            using var con=await db.Open();
            var u=await db.FindAdmin(r.UserName,c:con);bool locked=false;
            if(u!=null){using var lq=Db.Cmd(con,$"SELECT CASE WHEN LockedUntil>GETUTCDATE() THEN 1 ELSE 0 END FROM {db.W}AdminUsers WHERE Id=@id",null,Db.P("@id",u.Id,SqlDbType.Int));locked=Convert.ToInt32(await lq.ExecuteScalarAsync())==1;}
            bool valid=false;
            if(u!=null&&u.Enabled&&!locked)valid=hasher.VerifyHashedPassword(u,u.PasswordHash,r.Password)!=PasswordVerificationResult.Failed;
            else hasher.VerifyHashedPassword(null!,dummyHash,r.Password);
            bool newlyLocked=false;
            if(valid)
            {
                // Atomic success gate: only clears counters if the account is still enabled, unchanged and not locked by a concurrent attempt.
                using var ok=Db.Cmd(con,$"UPDATE {db.W}AdminUsers SET FailedLogins=0,LockedUntil=NULL WHERE Id=@id AND Enabled=1 AND SecurityStamp=@stamp AND (LockedUntil IS NULL OR LockedUntil<=GETUTCDATE())",null,Db.P("@id",u!.Id,SqlDbType.Int),Db.P("@stamp",u.Stamp,SqlDbType.VarChar,64));
                valid=await ok.ExecuteNonQueryAsync()==1;
            }
            else if(u!=null&&!locked)
            {
                // Single atomic UPDATE: never extends/increments while still locked; an expired lock restarts the count at 1.
                using var fail=Db.Cmd(con,$"UPDATE {db.W}AdminUsers SET FailedLogins=CASE WHEN LockedUntil IS NOT NULL THEN 1 ELSE FailedLogins+1 END,LockedUntil=CASE WHEN (CASE WHEN LockedUntil IS NOT NULL THEN 1 ELSE FailedLogins+1 END)>=5 THEN DATEADD(minute,15,GETUTCDATE()) ELSE NULL END WHERE Id=@id AND (LockedUntil IS NULL OR LockedUntil<=GETUTCDATE())",null,Db.P("@id",u.Id,SqlDbType.Int));
                await fail.ExecuteNonQueryAsync();
                using var chk=Db.Cmd(con,$"SELECT CASE WHEN LockedUntil>GETUTCDATE() THEN 1 ELSE 0 END FROM {db.W}AdminUsers WHERE Id=@id",null,Db.P("@id",u.Id,SqlDbType.Int));
                newlyLocked=Convert.ToInt32(await chk.ExecuteScalarAsync())==1;
            }
            if(!valid||u==null)
            {
                bool isLocked=locked||newlyLocked;
                string action=isLocked?"admin.login.lockout":"admin.login.failure";
                string reason=locked?"Admin login blocked (account locked)":newlyLocked?"Admin account locked after 5 failed attempts":(u==null?"Admin login failed (unknown user)":(!u.Enabled?"Admin login failed (account disabled)":"Admin login failed (invalid password)"));
                var actor=u!=null?new Actor(u.Id,u.UserName,u.Role,ip):new Actor(0,"anonymous","none",ip);
                var target=(r.UserName??"").Trim();if(target.Length>100)target=target[..100];
                try{await db.Audit(con,null,actor,action,target,reason,null,new{locked=isLocked,userFound=u!=null});}catch{}
                throw new ApiError(401,"ชื่อหรือรหัสไม่ถูกต้อง หรือบัญชีถูกพักการเข้าสู่ระบบชั่วคราว");
            }
            try{await db.Audit(con,null,new Actor(u.Id,u.UserName,u.Role,ip),"admin.login.success",u.UserName,"Admin login succeeded",null,new{userId=u.Id,role=u.Role});}catch{}
            var identity=new ClaimsIdentity(new[]{new Claim(ClaimTypes.NameIdentifier,u.Id.ToString()),new Claim(ClaimTypes.Name,u.UserName),new Claim(ClaimTypes.Role,u.Role),new Claim("stamp",u.Stamp),new Claim("issued",DateTimeOffset.UtcNow.ToUnixTimeSeconds().ToString())},CookieAuthenticationDefaults.AuthenticationScheme);
            await c.SignInAsync(CookieAuthenticationDefaults.AuthenticationScheme,new ClaimsPrincipal(identity),new AuthenticationProperties{IsPersistent=false});return Results.Ok(new{message="เข้าสู่ระบบแล้ว"});
        }).AddEndpointFilter(Csrf).RequireRateLimiting("login");
        app.MapPost("/api/admin/logout",async(HttpContext c)=>
        {
            var actor=Current(c);
            await db.RotateAdminSecurityStamp(actor.Id);
            try{using var con=await db.Open();await db.Audit(con,null,actor,"admin.logout",actor.Name,"Admin logout and session revoked",null,null);}catch{}
            await c.SignOutAsync();
            return Results.Ok(new{message="ออกจากระบบแล้ว"});
        }).RequireAuthorization().AddEndpointFilter(Csrf);
        app.MapGet("/api/public/online",async()=>Results.Ok(new{online=await OnlineCount(db),restartInSec=RestartInSec(s)})).RequireRateLimiting("read");
        app.MapGet("/api/public/info",()=>Results.Ok(new{testing=s.Testing}));
        app.MapGet("/api/admin/me",(HttpContext c)=>Results.Ok(new{name=c.User.Identity!.Name,role=c.User.FindFirstValue(ClaimTypes.Role),testing=s.Testing})).RequireAuthorization();
        app.MapGet("/api/admin/capabilities",()=>Results.Ok(new{version=3,inventory=true,itemGrant=true,itemDeleteOnline=true,skills=true,packedRestore=true,contentEditor=true,worldEditor=true,memberPortal=true,topup=true,webMall=true,craft=true,missions=true,vip=true,office=true,recovery=true})).RequireAuthorization();
        app.MapGet("/api/admin/items",async(string? q)=>Results.Ok(await db.ItemCatalog(q??""))).RequireAuthorization();
        app.MapGet("/api/admin/items/batch",async(string? ids)=>Results.Ok(await db.ItemCatalogBatch(ids??""))).RequireAuthorization();
        app.MapGet("/api/admin/characters/{id:int}/inventory",async(int id)=>Results.Ok(await db.Inventory(id))).RequireAuthorization();
        app.MapPost("/api/admin/characters/{id:int}/inventory",async(int id,InventoryChange r,HttpContext c)=>Results.Ok(new{message="บันทึกไอเทมและสำรองแล้ว",backupId=await db.ChangeInventory(id,r,Current(c))})).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapPost("/api/admin/characters/{id:int}/inventory/delete",async(int id,InventoryDeleteRequest r,HttpContext c)=>Results.Ok(await db.DeleteInventoryItems(id,r,Current(c)))).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapGet("/api/admin/characters/{id:int}/skills",async(int id)=>Results.Ok(await db.Skills(id))).RequireAuthorization();
        app.MapPatch("/api/admin/characters/{id:int}/skills",async(int id,SkillChange r,HttpContext c)=>Results.Ok(new{message="บันทึกสกิลและสำรองแล้ว",backupId=await db.ChangeSkills(id,r,Current(c))})).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapGet("/api/admin/characters/{id:int}/packed-backups",async(int id,string? scope)=>Results.Ok(await db.PackedBackups(id,scope))).RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapPost("/api/admin/characters/{id:int}/packed-restore",async(int id,PackedRestore r,HttpContext c)=>Results.Ok(new{message="คืนข้อมูลพร้อมสำรองก่อนคืนแล้ว",backupId=await db.RestorePacked(id,r,Current(c))})).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapGet("/api/admin/status",async()=>{var counts=await db.Query($"SELECT (SELECT COUNT(propid) FROM {db.M}chr_log_info) AS accounts,(SELECT COUNT(charPropID) FROM {db.G}CharInfo WHERE used=1) AS characters,(SELECT COUNT(mpropid) FROM {db.G}manage) AS gms,(SELECT COUNT(Id) FROM {db.W}AdminAuditLog) AS audits");return Results.Ok(new{counts=counts[0],gameRunning=s.GameRunning(),warning="SetChrValue เดิมมีคำสั่งปรับทั้งตารางและอาจล้าง EXP เมื่อ Lv>300 เว็บนี้ไม่เรียก procedure ดังกล่าว แต่เกมเดิมยังเรียกได้ขณะ save"});}).RequireAuthorization().RequireRateLimiting("read");
        app.MapGet("/api/admin/accounts",async(string? q)=>Results.Ok(await db.Query($"SELECT TOP 50 propid,id_loginid,sta_num,id_eday,type_num,id_lev FROM {db.M}chr_log_info WHERE id_loginid LIKE @q ESCAPE '~' ORDER BY propid DESC",Db.P("@q",Db.Like((q??"")[..Math.Min(64,(q??"").Length)]),SqlDbType.VarChar,150)))).RequireAuthorization();
        app.MapGet("/api/admin/characters",async(string? q)=>Results.Ok(await db.Query($"SELECT TOP 50 charPropID,charName,Lv,used,money,bankmoney,ccity,cmap FROM {db.G}CharInfo WHERE charName LIKE @q ESCAPE '~' OR CONVERT(varchar(16),charPropID)=@id ORDER BY charPropID",Db.P("@q",Db.Like((q??"")[..Math.Min(64,(q??"").Length)]),SqlDbType.NVarChar,150),Db.P("@id",(q??"")[..Math.Min(64,(q??"").Length)],SqlDbType.VarChar,64)))).RequireAuthorization();
        app.MapGet("/api/admin/characters/{id:int}",async(int id)=>{var row=await db.Character(id);row["editToken"]=Db.Token(row);row["owner"]=await db.CharacterOwner(id);return Results.Ok(row);}).RequireAuthorization();
        app.MapPatch("/api/admin/characters/{id:int}",async(int id,CharacterChange r,HttpContext c)=>{await db.ChangeCharacter(id,r,Current(c));return Results.Ok(new{message="บันทึกตัวละครและประวัติแล้ว"});}).RequireAuthorization(p=>p.RequireRole("owner","editor")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapPost("/api/admin/characters/{id:int}/rename",async(int id,RenameCharacterRequest r,HttpContext c)=>{await db.RenameCharacter(id,r,Current(c));return Results.Ok(new{message="เปลี่ยนชื่อตัวละครและบันทึกประวัติแล้ว"});}).RequireAuthorization(p=>p.RequireRole("owner","editor")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapGet("/api/admin/maps",async()=>Results.Ok(await db.Query($"SELECT mid,mapname,city,px,pz,logx,logz FROM {db.G}mapprop ORDER BY mid"))).RequireAuthorization();
        app.MapGet("/api/admin/gms",async()=>{var rows=await db.Gms();foreach(var row in rows)row["editToken"]=Db.Token(row);return Results.Ok(rows);}).RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapPost("/api/admin/gms",async(GmChange r,HttpContext c)=>{await db.ChangeGm(null,r,Current(c));return Results.Ok(new{message="สร้าง GM โดยคัดสิทธิ์จากต้นแบบแล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดบัญชี"});}).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapPatch("/api/admin/gms/{id:int}",async(int id,GmChange r,HttpContext c)=>{await db.ChangeGm(id,r,Current(c));return Results.Ok(new{message="แก้ GM แล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดบัญชี"});}).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapDelete("/api/admin/gms/{id:int}",async(int id,[FromBody] GmChange r,HttpContext c)=>{await db.ChangeGm(id,r,Current(c),true);return Results.Ok(new{message="ลบบัญชี GM แล้ว"});}).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapGet("/api/admin/audit",async()=>Results.Ok(await db.Query($"SELECT TOP 100 Id,Actor,Action,Target,Reason,BeforeJson,AfterJson,Ip,CreatedUtc FROM {db.W}AdminAuditLog ORDER BY Id DESC"))).RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapGet("/api/admin/users",async()=>Results.Ok(await db.Query($"SELECT Id,UserName,Role,Enabled,CreatedUtc FROM {db.W}AdminUsers ORDER BY Id"))).RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapPost("/api/admin/users",async(AdminChange r,HttpContext c)=>{await SaveAdmin(null,r,c,db,hasher);return Results.Ok(new{message="สร้างผู้ดูแลเว็บแล้ว"});}).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
        app.MapPatch("/api/admin/users/{id:int}",async(int id,AdminChange r,HttpContext c)=>{await SaveAdmin(id,r,c,db,hasher);return Results.Ok(new{message="แก้ผู้ดูแลและยกเลิก session เก่าแล้ว"});}).RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(Csrf).RequireRateLimiting("write");
    }
    static async Task SaveAdmin(int? id,AdminChange r,HttpContext ctx,Db db,PasswordHasher<AdminUser> hasher)
    {
        Db.Reason(r.Reason);if(!Regex.IsMatch(r.UserName??"",@"\A[A-Za-z0-9_]{3,32}\z")||r.Role is not("owner" or "editor" or "viewer"))throw new ApiError(400,"ชื่อหรือสิทธิ์แอดมินไม่ถูกต้อง");
        if(id==null||!string.IsNullOrEmpty(r.Password))if(r.Password==null||r.Password.Length<12||r.Password.Length>128)throw new ApiError(400,"รหัสแอดมินต้องยาว 12–128 ตัว");
        using var c=await db.Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var l=Db.Cmd(c,$"SELECT Id FROM {db.W}AdminUsers WITH(TABLOCKX,HOLDLOCK)",tx);await Db.Rows(l);
            var before=id!=null?await db.FindAdmin(id:id,c:c,tx:tx):null;
            if(id!=null&&before==null)throw new ApiError(404,"ไม่พบผู้ดูแล");
            if(before?.Id==Current(ctx).Id&&(!r.Enabled||r.Role!="owner"))throw new ApiError(409,"ไม่ให้ปิดหรือลดสิทธิ์บัญชีที่กำลังใช้งาน");
            using var owners=Db.Cmd(c,$"SELECT COUNT(*) FROM {db.W}AdminUsers WHERE Enabled=1 AND Role='owner'",tx);
            if(before is{Enabled:true,Role:"owner"}&&(!r.Enabled||r.Role!="owner")&&Convert.ToInt32(await owners.ExecuteScalarAsync())<=1)throw new ApiError(409,"ต้องเหลือ owner อย่างน้อยหนึ่งบัญชี");
            using var exists=Db.Cmd(c,$"SELECT COUNT(*) FROM {db.W}AdminUsers WHERE UserName=@name AND Id<>@id",tx,Db.P("@name",r.UserName,SqlDbType.VarChar,32),Db.P("@id",id??0,SqlDbType.Int));
            if(Convert.ToInt32(await exists.ExecuteScalarAsync())>0)throw new ApiError(409,"ชื่อผู้ดูแลถูกใช้แล้ว");
            var hash=string.IsNullOrEmpty(r.Password)?before!.PasswordHash:hasher.HashPassword(null!,r.Password);
            using var save=Db.Cmd(c,id==null?$"INSERT {db.W}AdminUsers(UserName,PasswordHash,Role,Enabled,SecurityStamp) VALUES(@name,@hash,@role,@enabled,@stamp)":$"UPDATE {db.W}AdminUsers SET UserName=@name,PasswordHash=@hash,Role=@role,Enabled=@enabled,SecurityStamp=@stamp,FailedLogins=0,LockedUntil=NULL WHERE Id=@id",tx,Db.P("@id",id??0,SqlDbType.Int),Db.P("@name",r.UserName,SqlDbType.VarChar,32),Db.P("@hash",hash,SqlDbType.NVarChar,512),Db.P("@role",r.Role,SqlDbType.VarChar,16),Db.P("@enabled",r.Enabled,SqlDbType.Bit),Db.P("@stamp",Guid.NewGuid().ToString("N"),SqlDbType.VarChar,64));await save.ExecuteNonQueryAsync();
            await db.Audit(c,tx,Current(ctx),id==null?"webadmin.create":"webadmin.update",r.UserName!,r.Reason,before==null?null:new{before.Id,before.UserName,before.Role,before.Enabled},new{r.UserName,r.Role,r.Enabled,passwordChanged=!string.IsNullOrEmpty(r.Password)});tx.Commit();
        }catch{try{tx.Rollback();}catch{}throw;}
    }
}
