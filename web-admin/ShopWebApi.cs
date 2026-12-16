using System.Net.Http.Headers;
using System.Security.Claims;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Antiforgery;
using Microsoft.AspNetCore.Authentication;
using Microsoft.AspNetCore.Http.Features;

namespace NageWeb;

public static class ShopWebApi
{
    public const string PlayerScheme = "PlayerCookie";
    const long MaxSlipBytes = 3 * 1024 * 1024; // 3 MB

    static (int MemberPropId, string LoginId) CurrentPlayer(HttpContext c)
    {
        var idStr = c.User.FindFirstValue(ClaimTypes.NameIdentifier);
        var login = c.User.Identity?.Name;
        if (!int.TryParse(idStr, out int id) || string.IsNullOrWhiteSpace(login))
            throw new ApiError(401, "กรุณาเข้าสู่ระบบสมาชิกก่อน");
        return (id, login);
    }

    static async Task ResolvePlayerPrincipal(HttpContext c)
    {
        var pr = await c.AuthenticateAsync(PlayerScheme);
        c.User = (pr.Succeeded && pr.Principal != null) ? pr.Principal : new ClaimsPrincipal(new ClaimsIdentity());
    }

    static async ValueTask<object?> CsrfAnyContent(EndpointFilterInvocationContext f, EndpointFilterDelegate next)
    {
        var c = f.HttpContext;
        if (!string.Equals(c.Request.Headers.Origin.ToString(), c.Request.Scheme + "://" + c.Request.Host.Value, StringComparison.OrdinalIgnoreCase))
            throw new ApiError(403, "Origin ไม่ตรงกับเว็บไซต์");
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);
        return await next(f);
    }

    static async ValueTask<object?> PlayerCsrf(EndpointFilterInvocationContext f, EndpointFilterDelegate next)
    {
        var c = f.HttpContext;
        if (!c.Request.HasJsonContentType()) throw new ApiError(415, "กรุณาส่งข้อมูลแบบ JSON");
        if (!string.Equals(c.Request.Headers.Origin.ToString(), c.Request.Scheme + "://" + c.Request.Host.Value, StringComparison.OrdinalIgnoreCase))
            throw new ApiError(403, "Origin ไม่ตรงกับเว็บไซต์");
        await ResolvePlayerPrincipal(c);
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);
        return await next(f);
    }

    static async ValueTask<object?> PlayerCsrfAnyContent(EndpointFilterInvocationContext f, EndpointFilterDelegate next)
    {
        var c = f.HttpContext;
        if (!string.Equals(c.Request.Headers.Origin.ToString(), c.Request.Scheme + "://" + c.Request.Host.Value, StringComparison.OrdinalIgnoreCase))
            throw new ApiError(403, "Origin ไม่ตรงกับเว็บไซต์");
        await ResolvePlayerPrincipal(c);
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);
        return await next(f);
    }

    static string? DetectImageExtension(ReadOnlySpan<byte> bytes)
    {
        if (bytes.Length >= 8 && bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47) return ".png";
        if (bytes.Length >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) return ".jpg";
        if (bytes.Length >= 12 && bytes[0] == 0x52 && bytes[1] == 0x49 && bytes[2] == 0x46 && bytes[3] == 0x46 &&
            bytes[8] == 0x57 && bytes[9] == 0x45 && bytes[10] == 0x42 && bytes[11] == 0x50) return ".webp";
        return null;
    }

    static async Task<(bool AutoApproved, string? ExtractedRef, string? Note)> TryExternalSlipVerifyAsync(
        Dictionary<string, object?> settings, byte[] slipBytes, string ext, int expectedBaht)
    {
        var mode = settings["SlipVerifyMode"]?.ToString() ?? "manual";
        var endpoint = settings["SlipVerifyEndpoint"]?.ToString() ?? "";
        var apiKey = settings.TryGetValue("SlipVerifyApiKey", out var k) ? (k?.ToString() ?? "") : "";
        if (mode == "manual" || string.IsNullOrWhiteSpace(endpoint) || string.IsNullOrWhiteSpace(apiKey))
            return (false, null, null);

        try
        {
            using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
            using var form = new MultipartFormDataContent();
            var fileContent = new ByteArrayContent(slipBytes);
            fileContent.Headers.ContentType = new MediaTypeHeaderValue(ext == ".png" ? "image/png" : ext == ".webp" ? "image/webp" : "image/jpeg");

            if (mode == "slipok")
            {
                http.DefaultRequestHeaders.Add("x-authorization", apiKey);
                form.Add(fileContent, "files", "slip" + ext);
                form.Add(new StringContent("true"), "log");
                form.Add(new StringContent(expectedBaht.ToString()), "amount");
            }
            else if (mode == "easyslip")
            {
                http.DefaultRequestHeaders.Authorization = new AuthenticationHeaderValue("Bearer", apiKey);
                form.Add(fileContent, "file", "slip" + ext);
            }
            else
            {
                http.DefaultRequestHeaders.Authorization = new AuthenticationHeaderValue("Bearer", apiKey);
                form.Add(fileContent, "file", "slip" + ext);
                form.Add(new StringContent(expectedBaht.ToString()), "expectedAmount");
            }

            using var resp = await http.PostAsync(endpoint, form);
            if (!resp.IsSuccessStatusCode) return (false, null, $"API ตรวจสลิป ({mode}) ตอบสถานะ {(int)resp.StatusCode} — ส่งให้แอดมินตรวจแทน");
            var body = await resp.Content.ReadAsStringAsync();
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;

            // Parse SlipOK { success: true, data: { amount: 100, transRef: "..." } }
            // or EasySlip { status: 200, data: { amount: { amount: 100 }, transRef: "..." } }
            bool ok = (root.TryGetProperty("success", out var suc) && suc.ValueKind == JsonValueKind.True)
                   || (root.TryGetProperty("status", out var st) && st.ValueKind == JsonValueKind.Number && st.GetInt32() == 200);
            if (!ok || !root.TryGetProperty("data", out var data)) return (false, null, "ตรวจสลิปอัตโนมัติไม่ผ่าน — ส่งให้แอดมินตรวจ");

            decimal actualAmount = 0;
            if (data.TryGetProperty("amount", out var amt))
            {
                if (amt.ValueKind == JsonValueKind.Number) actualAmount = amt.GetDecimal();
                else if (amt.ValueKind == JsonValueKind.Object && amt.TryGetProperty("amount", out var innerAmt) && innerAmt.ValueKind == JsonValueKind.Number)
                    actualAmount = innerAmt.GetDecimal();
            }
            string? transRef = data.TryGetProperty("transRef", out var tr) && tr.ValueKind == JsonValueKind.String ? tr.GetString() : null;
            if (Math.Abs(actualAmount - expectedBaht) < 0.01m)
                return (true, transRef, $"ยืนยันสลิปอัตโนมัติผ่าน ({mode})");
            return (false, transRef, $"ยอดในสลิป ({actualAmount:N2}) ไม่ตรงกับที่แจ้ง ({expectedBaht:N0}) — ส่งให้แอดมินตรวจ");
        }
        catch
        {
            return (false, null, "เชื่อมต่อ API ตรวจสลิปไม่สำเร็จ — ส่งให้แอดมินตรวจแทน");
        }
    }

    public static void Map(WebApplication app, Db db)
    {
        var storage = app.Services.GetRequiredService<ShopStorage>();
        var icons = app.Services.GetRequiredService<ItemIconService>();
        var pagesRoot = Path.Combine(AppContext.BaseDirectory, "pages");

        // Real in-game item icon PNG endpoint (cached in memory + browser)
        app.MapGet("/api/item-icon/{itemId:int}", async (int itemId, HttpContext c) =>
        {
            var png = await icons.GetIconPngAsync(itemId, db);
            if (png == null) return Results.NotFound();
            c.Response.Headers.CacheControl = "public, max-age=86400";
            return Results.File(png, "image/png");
        });

        // Player Member Portal HTML page
        app.MapGet("/member", async c =>
        {
            c.Response.ContentType = "text/html; charset=utf-8";
            await c.Response.SendFileAsync(Path.Combine(pagesRoot, "member.html"));
        });
        app.MapGet("/admin/shop", async c =>
        {
            c.Response.ContentType = "text/html; charset=utf-8";
            await c.Response.SendFileAsync(Path.Combine(pagesRoot, "admin-shop.html"));
        }).RequireAuthorization(p => p.RequireRole("owner", "editor"));

        // Player Auth & dedicated Player-scoped CSRF (isolated from AdminCookie so both tabs work side-by-side)
        app.MapGet("/api/member/csrf", async (HttpContext c, IAntiforgery af) =>
        {
            await ResolvePlayerPrincipal(c);
            c.Response.Headers.CacheControl = "no-store";
            return Results.Ok(new { token = af.GetAndStoreTokens(c).RequestToken });
        });

        app.MapPost("/api/member/login", async (MemberLoginRequest r, HttpContext c) =>
        {
            var (propId, loginId) = await db.VerifyPlayerLogin(r.Login, r.Password);
            var identity = new ClaimsIdentity(new[]
            {
                new Claim(ClaimTypes.NameIdentifier, propId.ToString()),
                new Claim(ClaimTypes.Name, loginId),
                new Claim(ClaimTypes.Role, "player")
            }, PlayerScheme);
            await c.SignInAsync(PlayerScheme, new ClaimsPrincipal(identity), new AuthenticationProperties { IsPersistent = false });
            return Results.Ok(new { message = "เข้าสู่ระบบสมาชิกแล้ว", loginId, propId });
        }).AddEndpointFilter(PlayerCsrf).RequireRateLimiting("login");

        app.MapPost("/api/member/logout", async (HttpContext c) =>
        {
            await c.SignOutAsync(PlayerScheme);
            return Results.Ok(new { message = "ออกจากระบบสมาชิกแล้ว" });
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser()).AddEndpointFilter(PlayerCsrf);

        app.MapGet("/api/member/me", (HttpContext c) =>
        {
            var (id, login) = CurrentPlayer(c);
            return Results.Ok(new { propId = id, loginId = login });
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser());

        app.MapGet("/api/member/dashboard", async (HttpContext c) =>
        {
            var (id, login) = CurrentPlayer(c);
            return Results.Ok(await db.GetMemberDashboard(id, login));
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser());

        // Top-up with Slip Image Upload (multipart/form-data up to 3 MB)
        app.MapPost("/api/member/topup", async (HttpContext c) =>
        {
            var limitFeature = c.Features.Get<IHttpMaxRequestBodySizeFeature>();
            if (limitFeature is { IsReadOnly: false }) limitFeature.MaxRequestBodySize = MaxSlipBytes + 65536;

            var (memId, login) = CurrentPlayer(c);
            if (!c.Request.HasFormContentType) throw new ApiError(415, "กรุณาส่งแบบฟอร์มพร้อมไฟล์สลิป (multipart/form-data)");
            var form = await c.Request.ReadFormAsync();
            if (!int.TryParse(form["amountBaht"].ToString(), out int amountBaht) || amountBaht <= 0)
                throw new ApiError(400, "กรุณาระบุจำนวนเงิน (บาท) ให้ถูกต้อง");
            string? transferRef = form["transferRef"].ToString();
            string? note = form["note"].ToString();

            var file = form.Files.GetFile("slip");
            if (file == null || file.Length == 0) throw new ApiError(400, "กรุณาแนบไฟล์รูปสลิปโอนเงิน (PNG / JPG / WEBP)");
            if (file.Length > MaxSlipBytes) throw new ApiError(400, "ไฟล์สลิปต้องมีขนาดไม่เกิน 3 MB");

            byte[] bytes;
            using (var ms = new MemoryStream((int)file.Length))
            {
                await file.CopyToAsync(ms);
                bytes = ms.ToArray();
            }
            var ext = DetectImageExtension(bytes) ?? throw new ApiError(400, "รองรับเฉพาะไฟล์ภาพ PNG, JPG หรือ WEBP เท่านั้น");
            var sha = Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();
            var uniq = Convert.ToHexString(RandomNumberGenerator.GetBytes(4)).ToLowerInvariant();
            var stamp = DateTime.UtcNow.ToString("yyyyMMddHHmmss", System.Globalization.CultureInfo.InvariantCulture);
            var safeFileName = $"slip_{stamp}_{memId}_{sha[..10]}_{uniq}{ext}";

            Directory.CreateDirectory(storage.SlipsDirectory);
            var fullSlipPath = Path.Combine(storage.SlipsDirectory, safeFileName);
            await File.WriteAllBytesAsync(fullSlipPath, bytes);

            try
            {
                var settings = await db.GetShopSettings(includeSecret: true);
                var verify = await TryExternalSlipVerifyAsync(settings, bytes, ext, amountBaht);
                var finalRef = !string.IsNullOrWhiteSpace(verify.ExtractedRef) ? verify.ExtractedRef : transferRef;
                var finalNote = string.IsNullOrWhiteSpace(verify.Note) ? note : (string.IsNullOrWhiteSpace(note) ? verify.Note : $"{note} | {verify.Note}");
                var result = await db.CreateTopupOrder(memId, login, amountBaht, finalRef, safeFileName, sha, finalNote, verify.AutoApproved, settings["SlipVerifyMode"]?.ToString());
                result["message"] = verify.AutoApproved
                    ? "ตรวจสลิปอัตโนมัติผ่านแล้ว! พอยต์และยอดสะสมเข้าบัญชีทันที"
                    : "ส่งสลิปแจ้งโอนเรียบร้อยแล้ว รอแอดมินตรวจสอบและอนุมัติ";
                return Results.Ok(result);
            }
            catch
            {
                try { if (File.Exists(fullSlipPath)) File.Delete(fullSlipPath); } catch { }
                throw;
            }
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser())
          .AddEndpointFilter(PlayerCsrfAnyContent)
          .RequireRateLimiting("write");

        app.MapPost("/api/member/tiers/{tierId:int}/claim", async (int tierId, HttpContext c) =>
        {
            var (memId, login) = CurrentPlayer(c);
            return Results.Ok(await db.ClaimTopupTier(memId, login, tierId));
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser())
          .AddEndpointFilter(PlayerCsrf).RequireRateLimiting("write");

        app.MapPost("/api/member/mall/{mallId:int}/buy", async (int mallId, BuyMallRequest r, HttpContext c) =>
        {
            var (memId, login) = CurrentPlayer(c);
            return Results.Ok(await db.BuyMallItem(memId, login, mallId, r.Quantity));
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser())
          .AddEndpointFilter(PlayerCsrf).RequireRateLimiting("write");

        app.MapPost("/api/member/inbox/{inboxId:long}/deliver", async (long inboxId, DeliverInboxRequest r, HttpContext c) =>
        {
            var (memId, login) = CurrentPlayer(c);
            var ip = c.Connection.RemoteIpAddress?.ToString() ?? "unknown";
            return Results.Ok(await db.DeliverInboxToWarehouse(memId, login, inboxId, r.CharPropId, ip));
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser())
          .AddEndpointFilter(PlayerCsrf).RequireRateLimiting("write");

        // Admin Shop / Topup / Promotion Management
        app.MapGet("/api/admin/shop/overview", async () => Results.Ok(await db.GetAdminShopOverview()))
          .RequireAuthorization(p => p.RequireRole("owner", "editor"));

        app.MapPut("/api/admin/shop/settings", async (ShopSettingsUpdate r, HttpContext c) =>
        {
            await db.SaveShopSettings(r, WebApi.Current(c));
            return Results.Ok(new { message = "บันทึกการตั้งค่าเติมเงินและโปรโมชั่นแล้ว" });
        }).RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapPost("/api/admin/shop/topups/{orderId}/review", async (string orderId, TopupReviewRequest r, HttpContext c) =>
            Results.Ok(await db.ReviewTopupOrder(orderId, r, WebApi.Current(c))))
          .RequireAuthorization(p => p.RequireRole("owner", "editor")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapGet("/api/admin/shop/slips/{fileName}", (string fileName) =>
        {
            if (string.IsNullOrEmpty(fileName) || !Regex.IsMatch(fileName, @"\Aslip_[0-9A-Za-z_]+\.(png|jpg|webp)\z"))
                throw new ApiError(400, "ชื่อไฟล์สลิปไม่ถูกต้อง");
            var full = Path.Combine(storage.SlipsDirectory, fileName);
            if (!File.Exists(full)) throw new ApiError(404, "ไม่พบไฟล์สลิป");
            var ct = fileName.EndsWith(".png", StringComparison.OrdinalIgnoreCase) ? "image/png"
                   : fileName.EndsWith(".webp", StringComparison.OrdinalIgnoreCase) ? "image/webp"
                   : "image/jpeg";
            return Results.File(full, ct);
        }).RequireAuthorization(p => p.RequireRole("owner", "editor"));

        app.MapPost("/api/admin/shop/wallets/adjust", async (WalletAdjustRequest r, HttpContext c) =>
            Results.Ok(await db.AdminAdjustWallet(r, WebApi.Current(c))))
          .RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapPost("/api/admin/shop/mall", async (MallItemUpsert r, HttpContext c) =>
            Results.Ok(new { mallId = await db.SaveMallItem(r, WebApi.Current(c)), message = "บันทึกสินค้าเว็บมอลล์แล้ว" }))
          .RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapDelete("/api/admin/shop/mall/{mallId:int}", async (int mallId, string reason, HttpContext c) =>
        {
            await db.DeleteMallItem(mallId, reason, WebApi.Current(c));
            return Results.Ok(new { message = "ลบสินค้าแล้ว" });
        }).RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(CsrfAnyContent).RequireRateLimiting("write");

        app.MapPost("/api/admin/shop/tiers", async (TopupTierUpsert r, HttpContext c) =>
            Results.Ok(new { tierId = await db.SaveTopupTier(r, WebApi.Current(c)), message = "บันทึกขั้นโปรโมชั่นสะสมแล้ว" }))
          .RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapDelete("/api/admin/shop/tiers/{tierId:int}", async (int tierId, string reason, HttpContext c) =>
        {
            await db.DeleteTopupTier(tierId, reason, WebApi.Current(c));
            return Results.Ok(new { message = "ลบขั้นโปรโมชั่นแล้ว" });
        }).RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(CsrfAnyContent).RequireRateLimiting("write");
    }
}
