using System.Data;
using System.Security.Claims;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading.RateLimiting;
using Microsoft.AspNetCore.Authentication;
using Microsoft.AspNetCore.Authentication.Cookies;
using Microsoft.AspNetCore.Antiforgery;
using Microsoft.AspNetCore.DataProtection;
using Microsoft.AspNetCore.Identity;
using Microsoft.AspNetCore.RateLimiting;
using Microsoft.Extensions.Options;

namespace NageWeb;
public static class Bootstrap
{
    public static async Task<WebApplication?> Create(string[] args)
    {
        string Option(string key, string fallback="") { var i=Array.IndexOf(args,key);return i>=0&&i+1<args.Length?args[i+1]:fallback; }
        string root=AppContext.BaseDirectory;
        var path=Path.GetFullPath(Option("--config",Path.Combine(root,"settings.json")));
        var s=File.Exists(path)?JsonSerializer.Deserialize<WebSettings>(File.ReadAllText(path),new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!:new WebSettings();s.Validate();
        var db=new Db(s);var hasher=new PasswordHasher<AdminUser>(Options.Create(new PasswordHasherOptions{IterationCount=600000}));
        if(args.Contains("--check-db")){await db.Check();Console.WriteLine("Database/schema: PASS");return null;}
        if(args.Contains("--create-admin")||args.Contains("--reset-admin"))
        {
            var user=Option("--admin-name");if(user==""){Console.Write("Admin username: ");user=Console.ReadLine()??"";}
            if(!Regex.IsMatch(user,@"\A[A-Za-z0-9_]{3,32}\z"))throw new Exception("Admin name: 3-32 ASCII letters/digits/underscore.");
            string Password(string prompt){Console.Write(prompt);if(Console.IsInputRedirected)return (Console.ReadLine()??"").TrimStart('\uFEFF');var b=new StringBuilder();while(true){var k=Console.ReadKey(true);if(k.Key==ConsoleKey.Enter)break;if(k.Key==ConsoleKey.Backspace){if(b.Length>0)b.Length--;}else if(!char.IsControl(k.KeyChar)&&b.Length<128)b.Append(k.KeyChar);}Console.WriteLine();return b.ToString();}
            var pw=Password("Admin password (12-128 characters, hidden): ");if(pw.Length<12||pw.Length>128||pw!=Password("Confirm password: "))throw new Exception("Password length/confirmation invalid.");
            using var c=await db.Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
            try
            {
                using var count=Db.Cmd(c,$"SELECT COUNT(*) FROM {db.W}AdminUsers WITH(TABLOCKX,HOLDLOCK)",tx);
                if(args.Contains("--create-admin")&&Convert.ToInt32(await count.ExecuteScalarAsync())>0)throw new Exception("An administrator already exists. Use the owner UI or --reset-admin.");
                using var q=Db.Cmd(c,args.Contains("--reset-admin")?$"UPDATE {db.W}AdminUsers SET PasswordHash=@hash,SecurityStamp=@stamp,Enabled=1,FailedLogins=0,LockedUntil=NULL WHERE UserName=@user AND Role='owner'":$"INSERT {db.W}AdminUsers(UserName,PasswordHash,Role,Enabled,SecurityStamp) VALUES(@user,@hash,'owner',1,@stamp)",tx,Db.P("@user",user,SqlDbType.VarChar,32),Db.P("@hash",hasher.HashPassword(null!,pw),SqlDbType.NVarChar,512),Db.P("@stamp",Guid.NewGuid().ToString("N"),SqlDbType.VarChar,64));
                if(await q.ExecuteNonQueryAsync()!=1)throw new Exception("Owner not found.");
                await db.Audit(c,tx,new Actor(0,"windows-setup","owner","local"),"webadmin.bootstrap",user,"Local Windows owner setup/reset",null,new{user,passwordChanged=true});tx.Commit();Console.WriteLine("Administrator saved. Password not logged.");return null;
            }catch{try{tx.Rollback();}catch{}throw;}
        }
        var bld=WebApplication.CreateBuilder(new WebApplicationOptions{Args=[],ContentRootPath=root,WebRootPath=Path.Combine(root,"wwwroot")});
        bld.Host.UseWindowsService(o=>o.ServiceName="Nage9WebAdmin");bld.WebHost.UseUrls(s.ListenUrl);
        bld.WebHost.ConfigureKestrel(k=>{k.Limits.MaxRequestBodySize=32768;k.Limits.RequestHeadersTimeout=TimeSpan.FromSeconds(15);if(s.ListenUrl.StartsWith("https:",StringComparison.OrdinalIgnoreCase)){using var store=new X509Store(StoreName.My,s.CertificateStoreName=="CurrentUser"?StoreLocation.CurrentUser:StoreLocation.LocalMachine);store.Open(OpenFlags.ReadOnly);var found=store.Certificates.Find(X509FindType.FindByThumbprint,s.CertificateThumbprint,false);if(found.Count!=1||!found[0].HasPrivateKey||found[0].NotAfter<=DateTime.Now)throw new Exception("HTTPS certificate/private key missing or expired. Run setup on the server.");var cert=found[0];k.ConfigureHttpsDefaults(h=>h.ServerCertificate=cert);}});
        bld.Services.AddSingleton(s);bld.Services.AddSingleton(db);bld.Services.AddSingleton(hasher);
        var dataRoot=Path.Combine(Path.GetDirectoryName(path)!,"data");
        var keys=Path.Combine(dataRoot,"keys");Directory.CreateDirectory(keys);
        var slips=Path.Combine(dataRoot,"slips");Directory.CreateDirectory(slips);
        bld.Services.AddSingleton(new ShopStorage(slips));
        var patches=Path.Combine(Path.GetDirectoryName(path)!,"patches");Directory.CreateDirectory(Path.Combine(patches,"files"));
        bld.Services.AddSingleton(new PatchStorage(patches));
        bld.Services.AddSingleton(new ItemIconService(Path.Combine(root,"wwwroot","assets","item-sheets")));
        bld.Services.AddDataProtection().SetApplicationName("Nage9WebAdmin").PersistKeysToFileSystem(new DirectoryInfo(keys)).ProtectKeysWithDpapi(true);
        bool useSecureCookies=s.ListenUrl.StartsWith("https://",StringComparison.OrdinalIgnoreCase)||s.PublicOrigin.StartsWith("https://",StringComparison.OrdinalIgnoreCase);
        var cookieSecure=useSecureCookies?CookieSecurePolicy.Always:CookieSecurePolicy.SameAsRequest;
        bld.Services.AddAntiforgery(o=>{o.HeaderName="X-CSRF-TOKEN";o.Cookie.Name="NageWeb.Csrf";o.Cookie.SameSite=SameSiteMode.Strict;o.Cookie.SecurePolicy=cookieSecure;});
        bld.Services.AddAuthentication(CookieAuthenticationDefaults.AuthenticationScheme).AddCookie(o=>
        {
            o.Cookie.Name="NageWeb.Admin";o.Cookie.HttpOnly=true;o.Cookie.SameSite=SameSiteMode.Strict;o.Cookie.SecurePolicy=cookieSecure;o.LoginPath="/admin/login";o.ExpireTimeSpan=TimeSpan.FromMinutes(30);o.SlidingExpiration=true;
            o.Events.OnRedirectToLogin=c=>{if(c.Request.Path.StartsWithSegments("/api"))c.Response.StatusCode=401;else c.Response.Redirect(c.RedirectUri);return Task.CompletedTask;};
            o.Events.OnRedirectToAccessDenied=c=>{c.Response.StatusCode=403;return Task.CompletedTask;};
            o.Events.OnValidatePrincipal=async c=>{if(!int.TryParse(c.Principal?.FindFirstValue(ClaimTypes.NameIdentifier),out int id)){c.RejectPrincipal();return;}var u=await db.FindAdmin(id:id);if(u==null||!u.Enabled||u.Stamp!=c.Principal!.FindFirstValue("stamp")||u.Role!=c.Principal.FindFirstValue(ClaimTypes.Role)||!long.TryParse(c.Principal.FindFirstValue("issued"),out var sec)||DateTimeOffset.UtcNow.ToUnixTimeSeconds()-sec>8*3600){c.RejectPrincipal();await c.HttpContext.SignOutAsync();}};
        }).AddCookie(ShopWebApi.PlayerScheme,o=>
        {
            o.Cookie.Name="NageWeb.Player";o.Cookie.HttpOnly=true;o.Cookie.SameSite=SameSiteMode.Strict;o.Cookie.SecurePolicy=cookieSecure;o.ExpireTimeSpan=TimeSpan.FromHours(6);o.SlidingExpiration=true;
            o.Events.OnRedirectToLogin=c=>{c.Response.StatusCode=401;return Task.CompletedTask;};
            o.Events.OnRedirectToAccessDenied=c=>{c.Response.StatusCode=403;return Task.CompletedTask;};
            o.Events.OnValidatePrincipal=async c=>
            {
                if(!int.TryParse(c.Principal?.FindFirstValue(ClaimTypes.NameIdentifier),out int id)||
                   !long.TryParse(c.Principal?.FindFirstValue("issued"),out var sec)||
                   DateTimeOffset.UtcNow.ToUnixTimeSeconds()-sec>24*3600)
                {
                    c.RejectPrincipal();await c.HttpContext.SignOutAsync(ShopWebApi.PlayerScheme);return;
                }
                var claimStamp=c.Principal?.FindFirstValue("stamp");
                var dbStamp=await db.GetPlayerSessionStamp(id);
                if(string.IsNullOrEmpty(claimStamp)||string.IsNullOrEmpty(dbStamp)||
                   !CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(dbStamp),Encoding.UTF8.GetBytes(claimStamp)))
                {
                    c.RejectPrincipal();await c.HttpContext.SignOutAsync(ShopWebApi.PlayerScheme);
                }
            };
        });
        bld.Services.AddAuthorization();bld.Services.AddRateLimiter(o=>{o.RejectionStatusCode=429;
            o.AddPolicy("register",c=>RateLimitPartition.GetFixedWindowLimiter(c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=5,Window=TimeSpan.FromMinutes(15),QueueLimit=0}));
            o.AddPolicy("login",c=>RateLimitPartition.GetFixedWindowLimiter(c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=10,Window=TimeSpan.FromMinutes(15),QueueLimit=0}));
            o.AddPolicy("topup",c=>RateLimitPartition.GetFixedWindowLimiter(c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=5,Window=TimeSpan.FromMinutes(10),QueueLimit=0}));
            o.AddPolicy("deliver",c=>RateLimitPartition.GetFixedWindowLimiter(c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=10,Window=TimeSpan.FromMinutes(1),QueueLimit=0}));
            o.AddPolicy("read",c=>RateLimitPartition.GetFixedWindowLimiter(c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=120,Window=TimeSpan.FromMinutes(1),QueueLimit=0}));
            o.AddPolicy("write",c=>RateLimitPartition.GetFixedWindowLimiter(c.User.FindFirstValue(ClaimTypes.NameIdentifier)??c.Connection.RemoteIpAddress?.ToString()??"unknown",_=>new FixedWindowRateLimiterOptions{PermitLimit=60,Window=TimeSpan.FromMinutes(1),QueueLimit=0}));});
        var app=bld.Build();
        db.SetDataProtector(app.Services.GetRequiredService<IDataProtectionProvider>().CreateProtector("Nage9WebAdmin.ShopSettings.SlipVerifyApiKey.v1"));
        app.Use(async(c,next)=>{c.Response.Headers["X-Content-Type-Options"]="nosniff";c.Response.Headers["Referrer-Policy"]="same-origin";c.Response.Headers["Content-Security-Policy"]="default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; form-action 'self'; base-uri 'none'";c.Response.Headers["X-Frame-Options"]="DENY";if(c.Request.IsHttps)c.Response.Headers["Strict-Transport-Security"]="max-age=86400";if(c.Request.Path.StartsWithSegments("/api")||c.Request.Path.StartsWithSegments("/admin"))c.Response.Headers.CacheControl="no-store";
            try{await next();}catch(ApiError e){c.Response.StatusCode=e.Status;await c.Response.WriteAsJsonAsync(new{error=e.Message,requestId=c.TraceIdentifier});}catch(AntiforgeryValidationException){c.Response.StatusCode=400;await c.Response.WriteAsJsonAsync(new{error="แบบฟอร์มหมดอายุ กรุณาโหลดหน้าใหม่",code="csrf",requestId=c.TraceIdentifier});}catch(BadHttpRequestException e){c.Response.StatusCode=e.StatusCode;await c.Response.WriteAsJsonAsync(new{error="รูปแบบข้อมูลไม่ถูกต้อง",requestId=c.TraceIdentifier});}catch(Exception e){app.Logger.LogError("Request {Id} failed: {Type}",c.TraceIdentifier,e.GetType().Name);c.Response.StatusCode=503;await c.Response.WriteAsJsonAsync(new{error=s.Testing?e.Message:"เชื่อมข้อมูลไม่สำเร็จ กรุณาติดต่อผู้ดูแลพร้อมหมายเลขรายการ",requestId=c.TraceIdentifier});}});
        app.UseStaticFiles();app.UseAuthentication();app.UseAuthorization();app.UseRateLimiter();return app;
    }
}
