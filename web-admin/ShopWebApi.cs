using System.Globalization;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Claims;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Antiforgery;
using Microsoft.AspNetCore.Authentication;
using Microsoft.AspNetCore.DataProtection;
using Microsoft.AspNetCore.Http.Features;

namespace NageWeb;

public static class ShopWebApi
{
    public const string PlayerScheme = "PlayerCookie";
    const long MaxSlipBytes = 3 * 1024 * 1024; // 3 MB
    const long MaxSlipsDirectoryBytes = 500L * 1024 * 1024; // 500 MB
    const int MaxSlipApiResponseBytes = 65536; // 64 KB
    static readonly Regex SlipFileNameRx = new(@"\Aslip_[0-9A-Za-z_]+\.(png|jpg|webp)\z", RegexOptions.Compiled);
    static readonly Regex HonorificPrefixRx = new(@"\A(?:(?:นางสาว|นาย|นาง|ด\.ช\.|ด\.ญ\.|MRS\.|MR\.|MS\.)\s*|(?:MISS|MRS|MR|MS)\s+)", RegexOptions.Compiled | RegexOptions.IgnoreCase);

    static readonly HttpClient SlipHttp = new(new SocketsHttpHandler
    {
        PooledConnectionLifetime = TimeSpan.FromMinutes(2),
        AllowAutoRedirect = false,
        SslOptions = new SslClientAuthenticationOptions
        {
            EnabledSslProtocols = SslProtocols.Tls12 | SslProtocols.Tls13
        },
        ConnectCallback = async (ctx, ct) =>
        {
            var addrs = await Dns.GetHostAddressesAsync(ctx.DnsEndPoint.Host, ct);
            if (addrs.Length == 0 || addrs.Any(Db.IsDisallowedOutboundIp))
                throw new InvalidOperationException("Blocked non-public slip verification endpoint.");
            var target = addrs[0];
            var sock = new Socket(target.AddressFamily, SocketType.Stream, ProtocolType.Tcp) { NoDelay = true };
            try
            {
                await sock.ConnectAsync(target, ctx.DnsEndPoint.Port, ct);
                return new NetworkStream(sock, ownsSocket: true);
            }
            catch
            {
                sock.Dispose();
                throw;
            }
        }
    })
    {
        Timeout = TimeSpan.FromSeconds(15)
    };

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
        if (!WebApi.IsAllowedOrigin(c))
            throw new ApiError(403, "Origin ไม่ตรงกับเว็บไซต์");
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);
        return await next(f);
    }

    static async ValueTask<object?> PlayerCsrf(EndpointFilterInvocationContext f, EndpointFilterDelegate next)
    {
        var c = f.HttpContext;
        if (!c.Request.HasJsonContentType()) throw new ApiError(415, "กรุณาส่งข้อมูลแบบ JSON");
        if (!WebApi.IsAllowedOrigin(c))
            throw new ApiError(403, "Origin ไม่ตรงกับเว็บไซต์");
        await ResolvePlayerPrincipal(c);
        await c.RequestServices.GetRequiredService<IAntiforgery>().ValidateRequestAsync(c);
        return await next(f);
    }

    static async ValueTask<object?> PlayerCsrfAnyContent(EndpointFilterInvocationContext f, EndpointFilterDelegate next)
    {
        var c = f.HttpContext;
        if (!WebApi.IsAllowedOrigin(c))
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

    static string DigitsOnly(string? s)
    {
        if (string.IsNullOrEmpty(s)) return "";
        var chars = new char[s.Length];
        int n = 0;
        foreach (char ch in s)
            if (ch is >= '0' and <= '9') chars[n++] = ch;
        return new string(chars, 0, n);
    }

    static string NormalizeName(string? s)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        var t = Regex.Replace(s.Trim(), @"\s+", " ");
        while (true)
        {
            var stripped = HonorificPrefixRx.Replace(t, "").TrimStart();
            if (stripped.Length == t.Length) break;
            t = stripped;
        }
        return Regex.Replace(t.Trim(), @"\s+", " ");
    }

    static bool ReceiverAccountMatches(string expectedDigits, string rawAccount)
    {
        if (expectedDigits.Length < 9 || string.IsNullOrWhiteSpace(rawAccount)) return false;
        var compact = Regex.Replace(rawAccount.Trim(), @"[\s\-]", "");
        if (compact.Length == 0) return false;

        bool hasMask = compact.IndexOfAny(['x', 'X', '*']) >= 0;
        if (!hasMask)
        {
            var recDigits = DigitsOnly(compact);
            return recDigits.Length == compact.Length &&
                   string.Equals(recDigits, expectedDigits, StringComparison.Ordinal);
        }

        // Positional masked match: every unmasked digit must match at the exact index with >= 4 digits visible
        if (compact.Length != expectedDigits.Length) return false;
        int matched = 0;
        for (int i = 0; i < compact.Length; i++)
        {
            char ch = compact[i];
            if (ch is >= '0' and <= '9')
            {
                if (ch != expectedDigits[i]) return false;
                matched++;
            }
            else if (ch is not ('x' or 'X' or '*'))
            {
                return false;
            }
        }
        return matched >= 4;
    }

    static bool ReceiverNameMatches(string expectedName, string rawName)
    {
        var exp = NormalizeName(expectedName);
        var rec = NormalizeName(rawName);
        if (exp.Length < 2 || rec.Length < 2) return false;
        if (string.Equals(exp, rec, StringComparison.OrdinalIgnoreCase)) return true;

        var expTokens = Regex.Split(exp, @"[\s,./()\-]+")
            .Where(t => t.Length >= 3)
            .ToHashSet(StringComparer.OrdinalIgnoreCase);
        if (expTokens.Count < 2) return false;

        var recTokens = Regex.Split(rec, @"[\s,./()\-]+")
            .Where(t => t.Length >= 3)
            .ToHashSet(StringComparer.OrdinalIgnoreCase);

        int matchedDistinct = 0;
        foreach (var tok in expTokens)
        {
            if (recTokens.Contains(tok))
            {
                matchedDistinct++;
                if (matchedDistinct >= 2) return true;
            }
        }
        return false;
    }

    static async Task<string?> ReadBodyCappedAsync(HttpContent content, int maxBytes)
    {
        if (content.Headers.ContentLength is long cl && cl > maxBytes)
            return null;
        using var stream = await content.ReadAsStreamAsync();
        using var ms = new MemoryStream(Math.Min(maxBytes, 8192));
        var buf = new byte[4096];
        int total = 0;
        while (true)
        {
            int n = await stream.ReadAsync(buf, 0, Math.Min(buf.Length, maxBytes - total + 1));
            if (n == 0) break;
            total += n;
            if (total > maxBytes) return null;
            ms.Write(buf, 0, n);
        }
        return Encoding.UTF8.GetString(ms.ToArray());
    }

    static long GetDirectorySizeBytes(string dir)
    {
        if (!Directory.Exists(dir)) return 0;
        long total = 0;
        foreach (var fi in new DirectoryInfo(dir).EnumerateFiles("*", SearchOption.TopDirectoryOnly))
        {
            try { total += fi.Length; } catch { }
        }
        return total;
    }

    static void TryDeleteSlipFile(string slipsDir, string? fileName)
    {
        if (string.IsNullOrEmpty(fileName) || !SlipFileNameRx.IsMatch(fileName)) return;
        try
        {
            var root = Path.GetFullPath(slipsDir).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar) + Path.DirectorySeparatorChar;
            var full = Path.GetFullPath(Path.Combine(slipsDir, fileName));
            if (full.StartsWith(root, StringComparison.OrdinalIgnoreCase) && File.Exists(full))
                File.Delete(full);
        }
        catch { }
    }

    static void CollectString(JsonElement parent, string prop, List<string> target)
    {
        if (parent.ValueKind == JsonValueKind.Object && parent.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.String)
        {
            var val = el.GetString();
            if (!string.IsNullOrWhiteSpace(val)) target.Add(val.Trim());
        }
    }

    static (List<string> Accounts, List<string> Names) ExtractReceiverDetails(JsonElement data)
    {
        var accounts = new List<string>();
        var names = new List<string>();
        if (!data.TryGetProperty("receiver", out var rec) || rec.ValueKind != JsonValueKind.Object)
            return (accounts, names);

        CollectString(rec, "displayName", names);
        CollectString(rec, "name", names);
        if (rec.TryGetProperty("name", out var recNameObj) && recNameObj.ValueKind == JsonValueKind.Object)
        {
            CollectString(recNameObj, "th", names);
            CollectString(recNameObj, "en", names);
        }

        if (rec.TryGetProperty("proxy", out var proxy) && proxy.ValueKind == JsonValueKind.Object)
        {
            CollectString(proxy, "value", accounts);
            CollectString(proxy, "account", accounts);
        }
        if (rec.TryGetProperty("bank", out var bank) && bank.ValueKind == JsonValueKind.Object)
        {
            CollectString(bank, "account", accounts);
            CollectString(bank, "value", accounts);
        }
        if (rec.TryGetProperty("account", out var acc) && acc.ValueKind == JsonValueKind.Object)
        {
            CollectString(acc, "value", accounts);
            CollectString(acc, "displayName", names);
            CollectString(acc, "name", names);
            if (acc.TryGetProperty("name", out var accNameObj) && accNameObj.ValueKind == JsonValueKind.Object)
            {
                CollectString(accNameObj, "th", names);
                CollectString(accNameObj, "en", names);
            }
            if (acc.TryGetProperty("proxy", out var accProxy) && accProxy.ValueKind == JsonValueKind.Object)
            {
                CollectString(accProxy, "value", accounts);
                CollectString(accProxy, "account", accounts);
            }
            if (acc.TryGetProperty("bank", out var accBank) && accBank.ValueKind == JsonValueKind.Object)
            {
                CollectString(accBank, "account", accounts);
                CollectString(accBank, "value", accounts);
            }
        }
        return (accounts, names);
    }

    static bool TryParseSlipTimestampUtc(JsonElement data, out DateTimeOffset utc)
    {
        utc = default;
        var thaiOffset = TimeSpan.FromHours(7);

        // 1. ISO timestamp fields (transTimestamp, date)
        foreach (var field in new[] { "transTimestamp", "date" })
        {
            if (data.TryGetProperty(field, out var el) && el.ValueKind == JsonValueKind.String)
            {
                var raw = el.GetString()?.Trim();
                if (!string.IsNullOrEmpty(raw))
                {
                    if (DateTimeOffset.TryParse(raw, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var parsed))
                    {
                        // If raw had no explicit offset/Z, treat local Thai time (+07:00)
                        if (!raw.EndsWith("Z", StringComparison.OrdinalIgnoreCase) && !Regex.IsMatch(raw, @"[+-]\d{2}:?\d{2}\z") &&
                            DateTime.TryParse(raw, CultureInfo.InvariantCulture, DateTimeStyles.None, out var localDt))
                        {
                            utc = new DateTimeOffset(localDt, thaiOffset).ToUniversalTime();
                            return true;
                        }
                        utc = parsed.ToUniversalTime();
                        return true;
                    }
                }
            }
        }

        // 2. SlipOK transDate (yyyyMMdd or ISO) + optional transTime (HH:mm:ss)
        if (data.TryGetProperty("transDate", out var tdEl) && tdEl.ValueKind == JsonValueKind.String)
        {
            var td = tdEl.GetString()?.Trim();
            if (!string.IsNullOrEmpty(td))
            {
                string? tt = data.TryGetProperty("transTime", out var ttEl) && ttEl.ValueKind == JsonValueKind.String ? ttEl.GetString()?.Trim() : null;
                if (DateTime.TryParseExact(td, "yyyyMMdd", CultureInfo.InvariantCulture, DateTimeStyles.None, out var dOnly))
                {
                    if (!string.IsNullOrEmpty(tt) && TimeSpan.TryParse(tt, CultureInfo.InvariantCulture, out var ts))
                        dOnly = dOnly.Add(ts);
                    else
                        dOnly = dOnly.AddHours(12); // date-only precision fallback
                    utc = new DateTimeOffset(dOnly, thaiOffset).ToUniversalTime();
                    return true;
                }
                if (DateTimeOffset.TryParse(td, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var parsedTd))
                {
                    utc = parsedTd.ToUniversalTime();
                    return true;
                }
            }
        }

        return false;
    }

    static async Task<(bool AutoApproved, string? ExtractedRef, string? Note)> TryExternalSlipVerifyAsync(
        Dictionary<string, object?> settings, byte[] slipBytes, string ext, int expectedBaht)
    {
        var mode = settings["SlipVerifyMode"]?.ToString() ?? "manual";
        var endpoint = settings["SlipVerifyEndpoint"]?.ToString() ?? "";
        var apiKey = settings.TryGetValue("SlipVerifyApiKey", out var k) ? (k?.ToString() ?? "") : "";
        if (mode == "manual" || string.IsNullOrWhiteSpace(endpoint) || string.IsNullOrWhiteSpace(apiKey))
            return (false, null, null);

        var expectedDigits = DigitsOnly(settings.TryGetValue("PromptPayNumber", out var ppn) ? ppn?.ToString() : null);
        var expectedName = NormalizeName(settings.TryGetValue("PromptPayName", out var ppName) ? ppName?.ToString() : null);
        if (expectedDigits.Length < 9 || expectedName.Length < 2)
            return (false, null, "ยังไม่ได้ตั้งค่าบัญชีรับโอนให้ครบถ้วน — ส่งให้แอดมินตรวจ");

        try
        {
            await Db.ValidateSlipVerifyEndpointAsync(endpoint, requireDnsResolution: true);

            using var form = new MultipartFormDataContent();
            var fileContent = new ByteArrayContent(slipBytes);
            fileContent.Headers.ContentType = new MediaTypeHeaderValue(ext == ".png" ? "image/png" : ext == ".webp" ? "image/webp" : "image/jpeg");

            using var req = new HttpRequestMessage(HttpMethod.Post, endpoint.Trim()) { Content = form };
            if (mode == "slipok")
            {
                req.Headers.Add("x-authorization", apiKey);
                form.Add(fileContent, "files", "slip" + ext);
                form.Add(new StringContent("true"), "log");
                form.Add(new StringContent(expectedBaht.ToString(CultureInfo.InvariantCulture)), "amount");
            }
            else if (mode == "easyslip")
            {
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", apiKey);
                form.Add(fileContent, "file", "slip" + ext);
            }
            else
            {
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", apiKey);
                form.Add(fileContent, "file", "slip" + ext);
                form.Add(new StringContent(expectedBaht.ToString(CultureInfo.InvariantCulture)), "expectedAmount");
            }

            using var resp = await SlipHttp.SendAsync(req, HttpCompletionOption.ResponseHeadersRead);
            if (!resp.IsSuccessStatusCode) return (false, null, $"API ตรวจสลิป ({mode}) ตอบสถานะ {(int)resp.StatusCode} — ส่งให้แอดมินตรวจแทน");
            var body = await ReadBodyCappedAsync(resp.Content, MaxSlipApiResponseBytes);
            if (body == null) return (false, null, "ข้อมูลตอบกลับจาก API ตรวจสลิปมีขนาดใหญ่เกินกำหนด — ส่งให้แอดมินตรวจ");
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;

            // Parse SlipOK { success: true, data: { amount: 100, transRef: "...", transDate: "...", receiver: {...} } }
            // or EasySlip { status: 200, data: { amount: { amount: 100 }, transRef: "...", date: "...", receiver: {...} } }
            bool ok = (root.TryGetProperty("success", out var suc) && suc.ValueKind == JsonValueKind.True)
                   || (root.TryGetProperty("status", out var st) && st.ValueKind == JsonValueKind.Number && st.GetInt32() == 200);
            if (!ok || !root.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Object)
                return (false, null, "ตรวจสลิปอัตโนมัติไม่ผ่าน — ส่งให้แอดมินตรวจ");

            string? transRef = data.TryGetProperty("transRef", out var tr) && tr.ValueKind == JsonValueKind.String ? tr.GetString()?.Trim() : null;
            if (string.IsNullOrWhiteSpace(transRef))
                return (false, null, "ไม่พบเลขอ้างอิงสลิป (transRef) จาก API — ส่งให้แอดมินตรวจ");

            if (!TryParseSlipTimestampUtc(data, out var slipUtc))
                return (false, transRef, "ไม่พบวันที่/เวลาสลิปจาก API — ส่งให้แอดมินตรวจ");

            var nowUtc = DateTimeOffset.UtcNow;
            if (slipUtc < nowUtc.AddHours(-72) || slipUtc > nowUtc.AddHours(24))
                return (false, transRef, "วันที่สลิปเกิน 72 ชั่วโมงหรือไม่ถูกต้อง — ส่งให้แอดมินตรวจ");

            var (recAccounts, recNames) = ExtractReceiverDetails(data);
            bool hasRecAcc = recAccounts.Count > 0;
            bool hasRecName = recNames.Count > 0;
            if (!hasRecAcc && !hasRecName)
                return (false, transRef, "ไม่พบข้อมูลบัญชีหรือชื่อผู้รับในสลิปจาก API — ส่งให้แอดมินตรวจ");

            bool accountOk = hasRecAcc && recAccounts.Any(a => ReceiverAccountMatches(expectedDigits, a));
            bool nameOk = hasRecName && recNames.Any(n => ReceiverNameMatches(expectedName, n));
            if (hasRecAcc && hasRecName)
            {
                if (!accountOk || !nameOk)
                    return (false, transRef, "บัญชีหรือชื่อผู้รับในสลิปไม่ตรงกับบัญชีรับโอนของร้าน — ส่งให้แอดมินตรวจ");
            }
            else if (hasRecAcc)
            {
                if (!accountOk)
                    return (false, transRef, "บัญชีผู้รับในสลิปไม่ตรงกับบัญชีรับโอนของร้าน — ส่งให้แอดมินตรวจ");
            }
            else if (!nameOk)
            {
                return (false, transRef, "ชื่อผู้รับในสลิปไม่ตรงกับบัญชีรับโอนของร้าน — ส่งให้แอดมินตรวจ");
            }

            decimal actualAmount = 0;
            if (data.TryGetProperty("amount", out var amt))
            {
                if (amt.ValueKind == JsonValueKind.Number) actualAmount = amt.GetDecimal();
                else if (amt.ValueKind == JsonValueKind.Object && amt.TryGetProperty("amount", out var innerAmt) && innerAmt.ValueKind == JsonValueKind.Number)
                    actualAmount = innerAmt.GetDecimal();
            }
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
        var tokenProtector = app.Services.GetRequiredService<IDataProtectionProvider>().CreateProtector("NageWeb.InGameShopToken.v1");
        var pagesRoot = Path.Combine(AppContext.BaseDirectory, "pages");

        string IssueShopToken(int propId, string loginId, string stamp)
        {
            long exp = DateTimeOffset.UtcNow.AddHours(4).ToUnixTimeSeconds();
            var json = JsonSerializer.Serialize(new { p = propId, l = loginId, s = stamp, e = exp });
            return tokenProtector.Protect(json);
        }

        async Task<(int PropId, string LoginId)> VerifyShopToken(HttpContext c)
        {
            var raw = c.Request.Headers["X-Shop-Token"].ToString();
            if (string.IsNullOrWhiteSpace(raw)) throw new ApiError(401, "กรุณาเข้าสู่ระบบร้านค้าก่อน");
            try
            {
                var json = tokenProtector.Unprotect(raw);
                using var doc = JsonDocument.Parse(json);
                var root = doc.RootElement;
                int propId = root.GetProperty("p").GetInt32();
                string loginId = root.GetProperty("l").GetString() ?? "";
                string stamp = root.GetProperty("s").GetString() ?? "";
                long exp = root.GetProperty("e").GetInt64();
                if (exp < DateTimeOffset.UtcNow.ToUnixTimeSeconds() || string.IsNullOrWhiteSpace(loginId) || string.IsNullOrWhiteSpace(stamp))
                    throw new ApiError(401, "เซสชันร้านค้าหมดอายุ กรุณาเข้าสู่ระบบใหม่");
                var liveStamp = await db.GetActivePlayerSessionStamp(propId);
                if (string.IsNullOrEmpty(liveStamp) ||
                    !CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(liveStamp), Encoding.UTF8.GetBytes(stamp)))
                    throw new ApiError(401, "เซสชันร้านค้าถูกยกเลิกหรือบัญชีถูกระงับ กรุณาเข้าสู่ระบบใหม่");
                return (propId, loginId);
            }
            catch (ApiError) { throw; }
            catch { throw new ApiError(401, "โทเคนร้านค้าไม่ถูกต้อง กรุณาเข้าสู่ระบบใหม่"); }
        }

        // In-Game Point Shop API (WinHTTP / Native Client Overlay)
        app.MapGet("/api/ingame-shop/catalog", async () => Results.Ok(await db.GetPublicMallCatalog()))
           .RequireRateLimiting("read");

        app.MapPost("/api/ingame-shop/login", async (MemberLoginRequest r) =>
        {
            var (propId, loginId, stamp) = await db.VerifyPlayerLogin(r.Login, r.Password);
            var token = IssueShopToken(propId, loginId, stamp);
            var state = await db.GetInGameShopPlayerState(propId, loginId);
            return Results.Ok(new { token, state, message = "เข้าสู่ระบบร้านค้าแล้ว" });
        }).RequireRateLimiting("login");

        app.MapPost("/api/ingame-shop/logout", async (HttpContext c) =>
        {
            var (propId, loginId) = await VerifyShopToken(c);
            await db.RotatePlayerSessionStamp(propId, loginId);
            return Results.Ok(new { message = "ออกจากระบบร้านค้าแล้ว" });
        }).RequireRateLimiting("read");

        app.MapGet("/api/ingame-shop/me", async (HttpContext c) =>
        {
            var (propId, loginId) = await VerifyShopToken(c);
            return Results.Ok(await db.GetInGameShopPlayerState(propId, loginId));
        }).RequireRateLimiting("read");

        app.MapPost("/api/ingame-shop/buy", async (InGameShopBuyRequest r, HttpContext c) =>
        {
            var (propId, loginId) = await VerifyShopToken(c);
            return Results.Ok(await db.BuyMallItem(propId, loginId, r.MallId, r.Quantity));
        }).RequireRateLimiting("write");

        app.MapPost("/api/ingame-shop/deliver", async (InGameShopDeliverRequest r, HttpContext c) =>
        {
            var (propId, loginId) = await VerifyShopToken(c);
            var ip = c.Connection.RemoteIpAddress?.ToString() ?? "unknown";
            return Results.Ok(await db.DeliverInboxToWarehouse(propId, loginId, r.InboxId, r.CharPropId, ip, preferOnline: true));
        }).RequireRateLimiting("deliver");

        app.MapGet("/api/ingame-shop/pending-mileage", async (int charPropId, HttpContext c) =>
        {
            var (propId, _) = await VerifyShopToken(c);
            return Results.Ok(await db.GetPendingMileageItems(propId, charPropId));
        }).RequireRateLimiting("read");

        // Real in-game item icon PNG endpoint (cached in memory + browser)
        app.MapGet("/api/item-icon/{itemId:int}", async (int itemId, HttpContext c) =>
        {
            var png = await icons.GetIconPngAsync(itemId, db);
            if (png == null) return Results.NotFound();
            c.Response.Headers.CacheControl = "public, max-age=86400";
            return Results.File(png, "image/png");
        }).RequireRateLimiting("read");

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
        }).RequireRateLimiting("read");

        app.MapPost("/api/member/login", async (MemberLoginRequest r, HttpContext c) =>
        {
            var (propId, loginId, sessionStamp) = await db.VerifyPlayerLogin(r.Login, r.Password);
            var identity = new ClaimsIdentity(new[]
            {
                new Claim(ClaimTypes.NameIdentifier, propId.ToString()),
                new Claim(ClaimTypes.Name, loginId),
                new Claim(ClaimTypes.Role, "player"),
                new Claim("stamp", sessionStamp),
                new Claim("issued", DateTimeOffset.UtcNow.ToUnixTimeSeconds().ToString())
            }, PlayerScheme);
            await c.SignInAsync(PlayerScheme, new ClaimsPrincipal(identity), new AuthenticationProperties { IsPersistent = false });
            return Results.Ok(new { message = "เข้าสู่ระบบสมาชิกแล้ว", loginId, propId });
        }).AddEndpointFilter(PlayerCsrf).RequireRateLimiting("login");

        app.MapPost("/api/member/logout", async (HttpContext c) =>
        {
            var (memId, login) = CurrentPlayer(c);
            await db.RotatePlayerSessionStamp(memId, login);
            await c.SignOutAsync(PlayerScheme);
            return Results.Ok(new { message = "ออกจากระบบสมาชิกแล้ว" });
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser()).AddEndpointFilter(PlayerCsrf).RequireRateLimiting("read");

        app.MapGet("/api/member/me", (HttpContext c) =>
        {
            var (id, login) = CurrentPlayer(c);
            return Results.Ok(new { propId = id, loginId = login });
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser()).RequireRateLimiting("read");

        app.MapGet("/api/member/dashboard", async (HttpContext c) =>
        {
            var (id, login) = CurrentPlayer(c);
            return Results.Ok(await db.GetMemberDashboard(id, login));
        }).RequireAuthorization(p => p.AddAuthenticationSchemes(PlayerScheme).RequireAuthenticatedUser()).RequireRateLimiting("dashboard");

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

            // Pre-validate amount bounds, pending-order cap, and duplicate slip/ref BEFORE saving to disk or calling external API
            var settings = await db.GetShopSettings(includeSecret: true);
            int minBaht = Convert.ToInt32(settings["MinTopupBaht"]);
            await db.PrecheckTopupOrder(memId, amountBaht, minBaht, transferRef, sha);

            var uniq = Convert.ToHexString(RandomNumberGenerator.GetBytes(4)).ToLowerInvariant();
            var stamp = DateTime.UtcNow.ToString("yyyyMMddHHmmss", System.Globalization.CultureInfo.InvariantCulture);
            var safeFileName = $"slip_{stamp}_{memId}_{sha[..10]}_{uniq}{ext}";

            Directory.CreateDirectory(storage.SlipsDirectory);
            if (GetDirectorySizeBytes(storage.SlipsDirectory) + bytes.Length > MaxSlipsDirectoryBytes)
                throw new ApiError(503, "พื้นที่จัดเก็บสลิปเต็มชั่วคราว กรุณาติดต่อผู้ดูแลระบบ");
            var fullSlipPath = Path.Combine(storage.SlipsDirectory, safeFileName);
            await File.WriteAllBytesAsync(fullSlipPath, bytes);

            try
            {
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
          .RequireRateLimiting("topup");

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
          .AddEndpointFilter(PlayerCsrf).RequireRateLimiting("deliver");

        // Admin Shop / Topup / Promotion Management
        app.MapGet("/api/admin/shop/overview", async (HttpContext c) =>
        {
            bool isOwner = string.Equals(c.User.FindFirstValue(ClaimTypes.Role), "owner", StringComparison.Ordinal);
            return Results.Ok(await db.GetAdminShopOverview(isOwner));
        }).RequireAuthorization(p => p.RequireRole("owner", "editor"));

        app.MapPut("/api/admin/shop/settings", async (ShopSettingsUpdate r, HttpContext c) =>
        {
            await db.SaveShopSettings(r, WebApi.Current(c));
            return Results.Ok(new { message = "บันทึกการตั้งค่าเติมเงินและโปรโมชั่นแล้ว" });
        }).RequireAuthorization(p => p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapPost("/api/admin/shop/topups/{orderId}/review", async (string orderId, TopupReviewRequest r, HttpContext c) =>
        {
            var actor = WebApi.Current(c);
            if (r.Approve && !string.Equals(actor.Role, "owner", StringComparison.Ordinal))
                throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถอนุมัติรายการเติมเงินได้");
            var res = await db.ReviewTopupOrder(orderId, r, actor);
            if (!r.Approve && !string.IsNullOrEmpty(res.RejectedSlipFileName))
                TryDeleteSlipFile(storage.SlipsDirectory, res.RejectedSlipFileName);
            return Results.Ok(new { orderId = res.OrderId, status = res.Status, balanceAfter = res.BalanceAfter });
        }).RequireAuthorization(p => p.RequireRole("owner", "editor")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");

        app.MapGet("/api/admin/shop/slips/{fileName}", (string fileName) =>
        {
            if (string.IsNullOrEmpty(fileName) || !SlipFileNameRx.IsMatch(fileName))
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
