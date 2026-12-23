using System.Data;
using System.Data.SqlClient;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.AspNetCore.DataProtection;

namespace NageWeb;

public sealed record ShopStorage(string SlipsDirectory);
public sealed record BundleItem(int ItemId, int Count, string? Label);
public sealed record MemberLoginRequest(string Login, string Password);
public sealed record TopupReviewRequest(bool Approve, string Reason);
public sealed record TopupReviewResult(string OrderId, string Status, int? BalanceAfter, string? RejectedSlipFileName);
public sealed record DeliverInboxRequest(int CharPropId);
public sealed record BuyMallRequest(int Quantity = 1, string? GiftCharName = null);
public sealed record InGameShopBuyRequest(int MallId, int Quantity = 1, string? GiftCharName = null);
public sealed record InGameShopDeliverRequest(long InboxId, int CharPropId);
public sealed record RedeemCodeRequest(string Code);
public sealed record LevelRewardClaimRequest(int CharPropId);
public sealed record TmwCreateRequest(int AmountBaht);
public sealed record TmwIdPayRequest(string IdPay);
public sealed record TmwSessionRecord(string IdPay, int MemberPropId, string LoginId, int AmountBaht, decimal AmountExact, string Status, string? OrderId);
public sealed record RenameCharacterRequest(string NewName, string EditToken, string Reason);
public sealed record WalletAdjustRequest(string LoginId, int DeltaPoints, int AddTopupBaht, string Reason, int DeltaOnlinePoints = 0);
public sealed record ShopSettingsUpdate(
    string PromptPayNumber,
    string PromptPayName,
    string BankName,
    int PointsPerBaht,
    int MinTopupBaht,
    string SlipVerifyMode,
    string SlipVerifyEndpoint,
    string? SlipVerifyApiKey,
    string PromoSeasonName,
    bool ResetSeasonTopup,
    string Reason,
    bool? TmwEnabled = null,
    string? TmwApiUrl = null,
    string? TmwUser = null,
    string? TmwPassword = null,
    string? TmwConId = null,
    string? TmwPromptPayType = null,
    string? TmwPromptPayNo = null,
    string? TmwPromptPayName = null,
    string? TmwAccode = null,
    string? TmwAccountNo = null,
    bool? TmwDummyMode = null,
    string? DiscordUrl = null,
    int? OnlinePointsPerPulse = null,
    int? OnlinePulseMinutes = null,
    int? DailyCheckinOnlinePoints = null);
public sealed record MallItemUpsert(
    int? MallId,
    string Category,
    string Title,
    string Description,
    string Badge,
    int PricePoints,
    List<BundleItem> Items,
    int? StockLimit,
    bool Enabled,
    int SortOrder,
    string Reason,
    string CurrencyType = "points");
public sealed record TopupTierUpsert(
    int? TierId,
    string SeasonName,
    string Title,
    string Description,
    int ThresholdBaht,
    int BonusPoints,
    List<BundleItem> Items,
    bool Enabled,
    int SortOrder,
    string Reason);
public sealed record RedeemCodeUpsert(
    int? CodeId,
    string Code,
    string Title,
    int BonusPoints,
    int BonusOnlinePoints,
    List<BundleItem> Items,
    int? MaxUses,
    DateTime? ExpiresUtc,
    bool Enabled,
    string Reason);
public sealed record LevelRewardUpsert(
    int? RewardId,
    int RequiredLevel,
    string Title,
    string Description,
    int BonusPoints,
    int BonusOnlinePoints,
    List<BundleItem> Items,
    bool Enabled,
    int SortOrder,
    string Reason);
public sealed record BossScheduleUpsert(
    int? BossId,
    string BossName,
    string MapName,
    string SpawnTimesCsv,
    string Note,
    bool Enabled,
    int SortOrder,
    string Reason);

public sealed partial class Db
{
    static readonly JsonSerializerOptions ShopJsonOpts = new() { PropertyNameCaseInsensitive = true };

    static List<BundleItem> ParseAndValidateBundle(string json)
    {
        var items = JsonSerializer.Deserialize<List<BundleItem>>(json, ShopJsonOpts)
            ?? throw new ApiError(400, "รายการไอเทมไม่ถูกต้อง");
        ValidateBundleList(items);
        return items;
    }

    static void ValidateBundleList(List<BundleItem>? items)
    {
        if (items == null || items.Count == 0 || items.Count > 12)
            throw new ApiError(400, "ต้องระบุไอเทมอย่างน้อย 1–12 รายการ");
        foreach (var it in items)
        {
            if (it.ItemId is < 1 or > 65535) throw new ApiError(400, $"รหัสไอเทมไม่ถูกต้อง ({it.ItemId})");
            if (it.Count is < 1 or > 500) throw new ApiError(400, $"จำนวนไอเทมต้องอยู่ระหว่าง 1–500 ({it.ItemId})");
        }
    }

    public async Task<(string Sheet, int Row, int Col)?> GetItemIconCoords(int itemId)
    {
        var rows = await Query($"SELECT TOP 1 Item_Sheet,Inven_X,Inven_Y FROM {G}iteminfo WHERE ItemID=@id", P("@id", itemId, SqlDbType.Int));
        if (rows.Count != 1) return null;
        var sheet = rows[0]["Item_Sheet"]?.ToString()?.Trim();
        if (string.IsNullOrEmpty(sheet) || rows[0]["Inven_X"] == null || rows[0]["Inven_Y"] == null) return null;
        int row = Convert.ToInt32(Math.Round(Convert.ToDouble(rows[0]["Inven_X"])));
        int col = Convert.ToInt32(Math.Round(Convert.ToDouble(rows[0]["Inven_Y"])));
        return (sheet, row, col);
    }

    const string ProtectedKeyPrefix = "dp:";
    const int MaxPendingTopupsPerPlayer = 3;

    public static bool IsDisallowedOutboundIp(IPAddress ip)
    {
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        if (IPAddress.IsLoopback(ip) || ip.Equals(IPAddress.Any) || ip.Equals(IPAddress.IPv6Any) ||
            ip.Equals(IPAddress.Broadcast) || ip.Equals(IPAddress.None))
            return true;

        if (ip.AddressFamily == AddressFamily.InterNetwork)
        {
            var b = ip.GetAddressBytes();
            if (b[0] == 0 || b[0] == 10 || b[0] == 127) return true;
            if (b[0] == 100 && b[1] >= 64 && b[1] <= 127) return true; // CGNAT 100.64.0.0/10
            if (b[0] == 169 && b[1] == 254) return true; // link-local / metadata
            if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return true; // private 172.16.0.0/12
            if (b[0] == 192 && b[1] == 168) return true; // private 192.168.0.0/16
            if (b[0] == 192 && b[1] == 0 && (b[2] == 0 || b[2] == 2)) return true;
            if (b[0] == 198 && (b[1] == 18 || b[1] == 19)) return true;
            if (b[0] >= 224) return true; // multicast & reserved
            return false;
        }

        if (ip.AddressFamily == AddressFamily.InterNetworkV6)
        {
            if (ip.IsIPv6LinkLocal || ip.IsIPv6SiteLocal || ip.IsIPv6Multicast || ip.IsIPv6Teredo)
                return true;
            var b = ip.GetAddressBytes();
            if ((b[0] & 0xFE) == 0xFC) return true; // fc00::/7 ULA
            if (b.All(x => x == 0)) return true; // ::
            if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8) return true; // 2001:db8::/32
            return false;
        }

        return true;
    }

    public static async Task ValidateSlipVerifyEndpointAsync(string endpoint, bool requireDnsResolution = false)
    {
        var trimmed = endpoint.Trim();
        if (!Uri.TryCreate(trimmed, UriKind.Absolute, out var u) || u.Scheme != Uri.UriSchemeHttps || !string.IsNullOrEmpty(u.UserInfo))
            throw new ApiError(400, "SlipVerifyEndpoint ต้องขึ้นต้นด้วย https:// เท่านั้น และห้ามมีข้อมูลผู้ใช้ใน URL");

        var host = u.DnsSafeHost.Trim().TrimEnd('.').ToLowerInvariant();
        if (string.IsNullOrEmpty(host) || host == "localhost" || host == "ip6-localhost" ||
            host.EndsWith(".localhost", StringComparison.Ordinal) ||
            host.EndsWith(".local", StringComparison.Ordinal) ||
            host.EndsWith(".internal", StringComparison.Ordinal) ||
            host.EndsWith(".lan", StringComparison.Ordinal) ||
            host.EndsWith(".home", StringComparison.Ordinal))
            throw new ApiError(400, "SlipVerifyEndpoint ไม่อนุญาตให้ชี้ไปยัง localhost หรือโฮสต์ภายใน");

        if (IPAddress.TryParse(host, out var literalIp))
        {
            if (IsDisallowedOutboundIp(literalIp))
                throw new ApiError(400, "SlipVerifyEndpoint ไม่อนุญาตให้ชี้ไปยัง IP ภายในหรือ loopback/link-local");
            return;
        }

        try
        {
            var resolved = await Dns.GetHostAddressesAsync(host);
            if (resolved.Length == 0 && requireDnsResolution)
                throw new ApiError(400, "ไม่สามารถแปลงชื่อโดเมนของ SlipVerifyEndpoint ได้");
            if (resolved.Any(IsDisallowedOutboundIp))
                throw new ApiError(400, "SlipVerifyEndpoint แปลงชื่อโดเมนไปยัง IP ภายในที่ไม่อนุญาต");
        }
        catch (ApiError) { throw; }
        catch
        {
            if (requireDnsResolution)
                throw new ApiError(400, "ไม่สามารถตรวจสอบปลายทางของ SlipVerifyEndpoint ได้");
        }
    }

    string ProtectSlipKey(string plaintext)
    {
        if (string.IsNullOrEmpty(plaintext)) return "";
        if (_slipKeyProtector == null) return plaintext;
        var protectedText = ProtectedKeyPrefix + _slipKeyProtector.Protect(plaintext);
        if (protectedText.Length > 1024)
            throw new ApiError(400, "Slip API Key ยาวเกินขีดจำกัดหลังเข้ารหัส");
        return protectedText;
    }

    string UnprotectSlipKey(string stored)
    {
        if (string.IsNullOrEmpty(stored)) return "";
        if (!stored.StartsWith(ProtectedKeyPrefix, StringComparison.Ordinal))
            return stored; // legacy plaintext row
        if (_slipKeyProtector == null) return "";
        try { return _slipKeyProtector.Unprotect(stored[ProtectedKeyPrefix.Length..]); }
        catch { return ""; }
    }

    public async Task<(int PropId, string LoginId, string SessionStamp)> VerifyPlayerLogin(string? login, string? password)
    {
        if (string.IsNullOrWhiteSpace(login) || string.IsNullOrWhiteSpace(password))
            throw new ApiError(401, "ชื่อบัญชีหรือรหัสผ่านไม่ถูกต้อง");
        string loginTrim = login.Trim();
        if (loginTrim.Length > 15 || password.Length > 15)
            throw new ApiError(401, "ชื่อบัญชีหรือรหัสผ่านไม่ถูกต้อง");

        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        bool committed = false;
        try
        {
            using var q = Cmd(c,
                $"SELECT TOP 2 propid,id_loginid,id_passwd,sta_num,id_eday,CASE WHEN id_eday IS NOT NULL AND id_eday < GETDATE() THEN 1 ELSE 0 END AS is_expired FROM {M}chr_log_info WHERE id_loginid=@login",
                tx, P("@login", loginTrim, SqlDbType.VarChar, 16));
            var rows = await Rows(q);
            bool accountExists = rows.Count == 1;
            string authKey = accountExists
                ? (rows[0]["id_loginid"]?.ToString() ?? loginTrim).TrimEnd().ToLowerInvariant()
                : loginTrim.ToLowerInvariant();

            // Check per-account lockout state ONLY for existing accounts inside the Serializable tx
            bool locked = false;
            if (accountExists)
            {
                using var lq = Cmd(c,
                    $"SELECT CASE WHEN LockedUntilUtc IS NOT NULL AND LockedUntilUtc > SYSUTCDATETIME() THEN 1 ELSE 0 END FROM {W}PlayerAuthState WITH(UPDLOCK,HOLDLOCK) WHERE MemberId=@key",
                    tx, P("@key", authKey, SqlDbType.NVarChar, 32));
                var lockObj = await lq.ExecuteScalarAsync();
                locked = lockObj != null && lockObj != DBNull.Value && Convert.ToInt32(lockObj) == 1;
            }

            bool match = false;
            if (accountExists && !locked)
            {
                var actualPw = (rows[0]["id_passwd"]?.ToString() ?? "").TrimEnd();
                var aBytes = Encoding.UTF8.GetBytes(actualPw);
                var bBytes = Encoding.UTF8.GetBytes(password);
                match = aBytes.Length == bBytes.Length && CryptographicOperations.FixedTimeEquals(aBytes, bBytes);
            }
            else
            {
                var dummy = Encoding.UTF8.GetBytes("dummy-compare-pw");
                var bBytes = Encoding.UTF8.GetBytes(password);
                _ = dummy.Length == bBytes.Length && CryptographicOperations.FixedTimeEquals(dummy, bBytes);
            }

            if (!match)
            {
                if (accountExists && !locked)
                {
                    await RecordPlayerLoginFailureInternal(c, tx, authKey);
                    tx.Commit();
                    committed = true;
                }
                throw new ApiError(401, "ชื่อบัญชีหรือรหัสผ่านไม่ถูกต้อง หรือบัญชีถูกพักการเข้าสู่ระบบชั่วคราว");
            }

            // Validate account standing (sta_num must be 0 or 1; id_eday must not be expired)
            int staNum = rows[0]["sta_num"] == null ? -1 : Convert.ToInt32(rows[0]["sta_num"]);
            bool isExpired = Convert.ToInt32(rows[0]["is_expired"]) == 1 ||
                             (rows[0]["id_eday"] is DateTime eday && eday < DateTime.Now);
            if ((staNum != 0 && staNum != 1) || isExpired)
                throw new ApiError(403, "บัญชีหมดอายุหรือถูกระงับการใช้งาน");

            int propId = Convert.ToInt32(rows[0]["propid"]);
            string loginId = (rows[0]["id_loginid"]?.ToString() ?? loginTrim).TrimEnd();

            await EnsureWallet(c, tx, propId, loginId);
            string stamp = await EnsurePlayerSessionStampInternal(c, tx, propId, authKey);
            tx.Commit();
            committed = true;
            return (propId, loginId, stamp);
        }
        catch
        {
            if (!committed) { try { tx.Rollback(); } catch { } }
            throw;
        }
    }

    async Task RecordPlayerLoginFailureInternal(SqlConnection c, SqlTransaction tx, string authKey)
    {
        using var upd = Cmd(c,
            $"UPDATE {W}PlayerAuthState SET " +
            "FailedAttempts=CASE WHEN LockedUntilUtc IS NOT NULL AND LockedUntilUtc<=SYSUTCDATETIME() THEN 1 ELSE FailedAttempts+1 END," +
            "LockedUntilUtc=CASE WHEN (CASE WHEN LockedUntilUtc IS NOT NULL AND LockedUntilUtc<=SYSUTCDATETIME() THEN 1 ELSE FailedAttempts+1 END)>=5 THEN DATEADD(minute,15,SYSUTCDATETIME()) ELSE NULL END " +
            "WHERE MemberId=@key AND (LockedUntilUtc IS NULL OR LockedUntilUtc<=SYSUTCDATETIME())",
            tx, P("@key", authKey, SqlDbType.NVarChar, 32));
        if (await upd.ExecuteNonQueryAsync() == 0)
        {
            using var chk = Cmd(c, $"SELECT COUNT(*) FROM {W}PlayerAuthState WITH(UPDLOCK,HOLDLOCK) WHERE MemberId=@key", tx, P("@key", authKey, SqlDbType.NVarChar, 32));
            if (Convert.ToInt32(await chk.ExecuteScalarAsync()) == 0)
            {
                using var ins = Cmd(c, $"INSERT {W}PlayerAuthState(MemberId,FailedAttempts,LockedUntilUtc,SessionStamp) VALUES(@key,1,NULL,N'')", tx, P("@key", authKey, SqlDbType.NVarChar, 32));
                await ins.ExecuteNonQueryAsync();
            }
        }
    }

    async Task<string> EnsurePlayerSessionStampInternal(SqlConnection c, SqlTransaction tx, int memberPropId, string authKey)
    {
        using var q = Cmd(c, $"SELECT SessionStamp FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
        var existing = (await q.ExecuteScalarAsync())?.ToString() ?? "";
        string stamp = string.IsNullOrWhiteSpace(existing) ? Guid.NewGuid().ToString("N") : existing;
        if (string.IsNullOrWhiteSpace(existing))
        {
            using var uw = Cmd(c, $"UPDATE {W}PlayerWallets SET SessionStamp=@stamp,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
                P("@stamp", stamp, SqlDbType.NVarChar, 64), P("@id", memberPropId, SqlDbType.Int));
            await uw.ExecuteNonQueryAsync();
        }

        using var ua = Cmd(c, $"UPDATE {W}PlayerAuthState SET FailedAttempts=0,LockedUntilUtc=NULL,SessionStamp=@stamp WHERE MemberId=@key", tx,
            P("@stamp", stamp, SqlDbType.NVarChar, 64), P("@key", authKey, SqlDbType.NVarChar, 32));
        if (await ua.ExecuteNonQueryAsync() == 0)
        {
            using var ia = Cmd(c, $"INSERT {W}PlayerAuthState(MemberId,FailedAttempts,LockedUntilUtc,SessionStamp) VALUES(@key,0,NULL,@stamp)", tx,
                P("@key", authKey, SqlDbType.NVarChar, 32), P("@stamp", stamp, SqlDbType.NVarChar, 64));
            await ia.ExecuteNonQueryAsync();
        }
        return stamp;
    }

    public async Task<string?> GetPlayerSessionStamp(int memberPropId)
    {
        using var c = await Open();
        using var q = Cmd(c, $"SELECT SessionStamp FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var val = await q.ExecuteScalarAsync();
        return val == null || val == DBNull.Value ? null : val.ToString();
    }

    public async Task<string?> GetActivePlayerSessionStamp(int memberPropId)
    {
        using var c = await Open();
        using var q = Cmd(c,
            $"SELECT w.SessionStamp FROM {W}PlayerWallets w JOIN {M}chr_log_info m ON m.propid=w.MemberPropId " +
            "WHERE w.MemberPropId=@id AND m.sta_num IN (0,1) AND (m.id_eday IS NULL OR m.id_eday >= GETDATE())",
            null, P("@id", memberPropId, SqlDbType.Int));
        var val = await q.ExecuteScalarAsync();
        return val == null || val == DBNull.Value ? null : val.ToString();
    }

    public async Task RotatePlayerSessionStamp(int memberPropId, string loginId)
    {
        string newStamp = Guid.NewGuid().ToString("N");
        string authKey = (loginId ?? "").Trim().ToLowerInvariant();
        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using (var uw = Cmd(c, $"UPDATE {W}PlayerWallets SET SessionStamp=@stamp,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
                P("@stamp", newStamp, SqlDbType.NVarChar, 64), P("@id", memberPropId, SqlDbType.Int)))
            {
                await uw.ExecuteNonQueryAsync();
            }
            if (!string.IsNullOrEmpty(authKey))
            {
                using var ua = Cmd(c, $"UPDATE {W}PlayerAuthState SET SessionStamp=@stamp WHERE MemberId=@key", tx,
                    P("@stamp", newStamp, SqlDbType.NVarChar, 64), P("@key", authKey, SqlDbType.NVarChar, 32));
                await ua.ExecuteNonQueryAsync();
            }
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task EnsureWallet(SqlConnection c, SqlTransaction? tx, int memberPropId, string loginId)
    {
        using var q = Cmd(c, $"IF NOT EXISTS(SELECT 1 FROM {W}PlayerWallets WHERE MemberPropId=@id) INSERT {W}PlayerWallets(MemberPropId,LoginId) VALUES(@id,@login);", tx,
            P("@id", memberPropId, SqlDbType.Int), P("@login", loginId, SqlDbType.VarChar, 16));
        await q.ExecuteNonQueryAsync();
    }

    public async Task<Dictionary<string, object?>> GetShopSettings(bool includeSecret = false)
    {
        var rows = await Query($"SELECT TOP 1 PromptPayNumber,PromptPayName,BankName,PointsPerBaht,MinTopupBaht,SlipVerifyMode,SlipVerifyEndpoint,SlipVerifyApiKey,PromoSeasonName,TmwEnabled,TmwApiUrl,TmwUser,TmwPassword,TmwConId,TmwPromptPayType,TmwPromptPayNo,TmwPromptPayName,TmwAccode,TmwAccountNo,TmwDummyMode,DiscordUrl,OnlinePointsPerPulse,OnlinePulseMinutes,DailyCheckinOnlinePoints,UpdatedUtc FROM {W}ShopSettings WHERE Id=1");
        if (rows.Count == 0) throw new ApiError(500, "ไม่พบตาราง ShopSettings กรุณารันติดตั้งฐานข้อมูลเว็บใหม่");
        var row = rows[0];
        var storedKey = row["SlipVerifyApiKey"]?.ToString() ?? "";
        var storedTmwPw = row["TmwPassword"]?.ToString() ?? "";
        var storedTmwAccode = row["TmwAccode"]?.ToString() ?? "";
        row["HasSlipApiKey"] = !string.IsNullOrWhiteSpace(storedKey);
        row["HasTmwPassword"] = !string.IsNullOrWhiteSpace(storedTmwPw);
        row["HasTmwAccode"] = !string.IsNullOrWhiteSpace(storedTmwAccode);
        if (includeSecret)
        {
            row["SlipVerifyApiKey"] = UnprotectSlipKey(storedKey);
            row["TmwPassword"] = UnprotectSlipKey(storedTmwPw);
            row["TmwAccode"] = UnprotectSlipKey(storedTmwAccode);
        }
        else
        {
            row.Remove("SlipVerifyApiKey");
            row.Remove("TmwPassword");
            row.Remove("TmwAccode");
        }
        return row;
    }

    public async Task<TmwConfig> GetTmwConfigAsync()
    {
        var s = await GetShopSettings(includeSecret: true);
        string ppNo = s["TmwPromptPayNo"]?.ToString()?.Trim() ?? "";
        if (string.IsNullOrEmpty(ppNo)) ppNo = s["PromptPayNumber"]?.ToString()?.Trim() ?? "";
        string ppName = s["TmwPromptPayName"]?.ToString()?.Trim() ?? "";
        if (string.IsNullOrEmpty(ppName)) ppName = s["PromptPayName"]?.ToString()?.Trim() ?? "";
        string apiUrl = s["TmwApiUrl"]?.ToString()?.Trim() ?? "";
        if (string.IsNullOrEmpty(apiUrl)) apiUrl = "https://tmwallet.thaighost.net/apipp.php";
        return new TmwConfig(
            Enabled: s["TmwEnabled"] != null && Convert.ToBoolean(s["TmwEnabled"]),
            ApiUrl: apiUrl,
            User: s["TmwUser"]?.ToString()?.Trim() ?? "",
            Password: s["TmwPassword"]?.ToString()?.Trim() ?? "",
            ConId: s["TmwConId"]?.ToString()?.Trim() ?? "",
            PromptPayType: string.IsNullOrWhiteSpace(s["TmwPromptPayType"]?.ToString()) ? "03" : s["TmwPromptPayType"]!.ToString()!.Trim(),
            PromptPayNo: ppNo,
            PromptPayName: ppName,
            Accode: s["TmwAccode"]?.ToString()?.Trim() ?? "",
            AccountNo: s["TmwAccountNo"]?.ToString()?.Trim() ?? "",
            DummyMode: s["TmwDummyMode"] != null && Convert.ToBoolean(s["TmwDummyMode"]),
            PointsPerBaht: Math.Max(1, Convert.ToInt32(s["PointsPerBaht"] ?? 10)),
            MinTopupBaht: Math.Max(1, Convert.ToInt32(s["MinTopupBaht"] ?? 50)));
    }

    public async Task SaveShopSettings(ShopSettingsUpdate r, Actor actor)
    {
        Reason(r.Reason);
        if (r.PointsPerBaht is < 1 or > 100000) throw new ApiError(400, "อัตราพอยต์ต่อบาทต้องอยู่ระหว่าง 1–100000");
        if (r.MinTopupBaht is < 1 or > 100000) throw new ApiError(400, "ยอดเติมขั้นต่ำต้องอยู่ระหว่าง 1–100000");
        if (r.SlipVerifyMode is not ("manual" or "slipok" or "easyslip" or "webhook")) throw new ApiError(400, "โหมดตรวจสลิปไม่ถูกต้อง");
        if (!string.IsNullOrWhiteSpace(r.SlipVerifyEndpoint))
            await ValidateSlipVerifyEndpointAsync(r.SlipVerifyEndpoint, requireDnsResolution: false);
        if (!string.IsNullOrWhiteSpace(r.TmwApiUrl))
            await ValidateSlipVerifyEndpointAsync(r.TmwApiUrl, requireDnsResolution: false);
        if (r.TmwPromptPayType != null && r.TmwPromptPayType.Trim() is not ("01" or "02" or "03"))
            throw new ApiError(400, "ประเภทพร้อมเพย์ TMWeasy ต้องเป็น 01, 02 หรือ 03");
        if (!string.IsNullOrWhiteSpace(r.DiscordUrl))
        {
            var du = r.DiscordUrl.Trim();
            if (du.Length > 256 || !Uri.TryCreate(du, UriKind.Absolute, out var dUri) || dUri.Scheme != Uri.UriSchemeHttps)
                throw new ApiError(400, "ลิงก์ Discord ต้องขึ้นต้นด้วย https:// และยาวไม่เกิน 256 ตัวอักษร");
        }
        if (r.OnlinePointsPerPulse.HasValue && r.OnlinePointsPerPulse.Value is < 1 or > 1000)
            throw new ApiError(400, "แต้มออนไลน์ต่อรอบต้องอยู่ระหว่าง 1–1000");
        if (r.OnlinePulseMinutes.HasValue && r.OnlinePulseMinutes.Value is < 1 or > 240)
            throw new ApiError(400, "ระยะเวลารอบแต้มออนไลน์ต้องอยู่ระหว่าง 1–240 นาที");
        if (r.DailyCheckinOnlinePoints.HasValue && r.DailyCheckinOnlinePoints.Value is < 0 or > 10000)
            throw new ApiError(400, "รางวัลเช็คอินรายวันต้องอยู่ระหว่าง 0–10000 แต้มออนไลน์");

        string? storedApiKey = null;
        if (r.SlipVerifyApiKey != null)
        {
            var rawKey = r.SlipVerifyApiKey.Trim();
            if (rawKey.Length > 256) throw new ApiError(400, "Slip API Key ต้องยาวไม่เกิน 256 ตัวอักษร");
            storedApiKey = ProtectSlipKey(rawKey);
        }
        string? storedTmwPw = null;
        if (r.TmwPassword != null)
        {
            var rawPw = r.TmwPassword.Trim();
            if (rawPw.Length > 256) throw new ApiError(400, "รหัสผ่าน TMWeasy ต้องยาวไม่เกิน 256 ตัวอักษร");
            if (rawPw.Length > 0) storedTmwPw = ProtectSlipKey(rawPw);
        }
        string? storedTmwAccode = null;
        if (r.TmwAccode != null)
        {
            var rawAc = r.TmwAccode.Trim();
            if (rawAc.Length > 256) throw new ApiError(400, "Accode ต้องยาวไม่เกิน 256 ตัวอักษร");
            storedTmwAccode = rawAc.Length == 0 ? "" : ProtectSlipKey(rawAc);
        }

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var bq = Cmd(c, $"SELECT PromptPayNumber,PromptPayName,BankName,PointsPerBaht,MinTopupBaht,SlipVerifyMode,SlipVerifyEndpoint,PromoSeasonName,TmwEnabled,TmwApiUrl,TmwUser,TmwConId,TmwPromptPayType,TmwPromptPayNo,TmwPromptPayName,TmwAccountNo,TmwDummyMode FROM {W}ShopSettings WITH(UPDLOCK,HOLDLOCK) WHERE Id=1", tx);
            var before = (await Rows(bq)).FirstOrDefault();

            var setParts = new List<string>
            {
                "PromptPayNumber=@pp", "PromptPayName=@ppn", "BankName=@bank", "PointsPerBaht=@rate",
                "MinTopupBaht=@min", "SlipVerifyMode=@mode", "SlipVerifyEndpoint=@ep", "PromoSeasonName=@season",
                "UpdatedUtc=GETUTCDATE()"
            };
            var ps = new List<SqlParameter>
            {
                P("@pp", (r.PromptPayNumber ?? "").Trim()[..Math.Min(32, (r.PromptPayNumber ?? "").Trim().Length)], SqlDbType.NVarChar, 32),
                P("@ppn", (r.PromptPayName ?? "").Trim()[..Math.Min(100, (r.PromptPayName ?? "").Trim().Length)], SqlDbType.NVarChar, 100),
                P("@bank", (r.BankName ?? "").Trim()[..Math.Min(64, (r.BankName ?? "").Trim().Length)], SqlDbType.NVarChar, 64),
                P("@rate", r.PointsPerBaht, SqlDbType.Int),
                P("@min", r.MinTopupBaht, SqlDbType.Int),
                P("@mode", r.SlipVerifyMode, SqlDbType.VarChar, 20),
                P("@ep", (r.SlipVerifyEndpoint ?? "").Trim()[..Math.Min(256, (r.SlipVerifyEndpoint ?? "").Trim().Length)], SqlDbType.NVarChar, 256),
                P("@season", (r.PromoSeasonName ?? "").Trim()[..Math.Min(100, (r.PromoSeasonName ?? "").Trim().Length)], SqlDbType.NVarChar, 100)
            };
            if (storedApiKey != null) { setParts.Add("SlipVerifyApiKey=@key"); ps.Add(P("@key", storedApiKey, SqlDbType.NVarChar, 1024)); }
            if (r.TmwEnabled.HasValue) { setParts.Add("TmwEnabled=@tmwEn"); ps.Add(P("@tmwEn", r.TmwEnabled.Value, SqlDbType.Bit)); }
            if (r.TmwApiUrl != null) { var v = r.TmwApiUrl.Trim(); setParts.Add("TmwApiUrl=@tmwUrl"); ps.Add(P("@tmwUrl", v[..Math.Min(256, v.Length)], SqlDbType.NVarChar, 256)); }
            if (r.TmwUser != null) { var v = r.TmwUser.Trim(); setParts.Add("TmwUser=@tmwUser"); ps.Add(P("@tmwUser", v[..Math.Min(64, v.Length)], SqlDbType.NVarChar, 64)); }
            if (storedTmwPw != null) { setParts.Add("TmwPassword=@tmwPw"); ps.Add(P("@tmwPw", storedTmwPw, SqlDbType.NVarChar, 1024)); }
            if (r.TmwConId != null) { var v = r.TmwConId.Trim(); setParts.Add("TmwConId=@tmwCid"); ps.Add(P("@tmwCid", v[..Math.Min(32, v.Length)], SqlDbType.NVarChar, 32)); }
            if (r.TmwPromptPayType != null) { var v = r.TmwPromptPayType.Trim(); setParts.Add("TmwPromptPayType=@tmwType"); ps.Add(P("@tmwType", v, SqlDbType.VarChar, 8)); }
            if (r.TmwPromptPayNo != null) { var v = r.TmwPromptPayNo.Trim(); setParts.Add("TmwPromptPayNo=@tmwNo"); ps.Add(P("@tmwNo", v[..Math.Min(32, v.Length)], SqlDbType.NVarChar, 32)); }
            if (r.TmwPromptPayName != null) { var v = r.TmwPromptPayName.Trim(); setParts.Add("TmwPromptPayName=@tmwName"); ps.Add(P("@tmwName", v[..Math.Min(100, v.Length)], SqlDbType.NVarChar, 100)); }
            if (storedTmwAccode != null) { setParts.Add("TmwAccode=@tmwAc"); ps.Add(P("@tmwAc", storedTmwAccode, SqlDbType.NVarChar, 1024)); }
            if (r.TmwAccountNo != null) { var v = r.TmwAccountNo.Trim(); setParts.Add("TmwAccountNo=@tmwAcc"); ps.Add(P("@tmwAcc", v[..Math.Min(32, v.Length)], SqlDbType.NVarChar, 32)); }
            if (r.TmwDummyMode.HasValue) { setParts.Add("TmwDummyMode=@tmwDum"); ps.Add(P("@tmwDum", r.TmwDummyMode.Value, SqlDbType.Bit)); }
            if (r.DiscordUrl != null) { var v = r.DiscordUrl.Trim(); setParts.Add("DiscordUrl=@disc"); ps.Add(P("@disc", v[..Math.Min(256, v.Length)], SqlDbType.NVarChar, 256)); }
            if (r.OnlinePointsPerPulse.HasValue) { setParts.Add("OnlinePointsPerPulse=@opp"); ps.Add(P("@opp", r.OnlinePointsPerPulse.Value, SqlDbType.Int)); }
            if (r.OnlinePulseMinutes.HasValue) { setParts.Add("OnlinePulseMinutes=@opm"); ps.Add(P("@opm", r.OnlinePulseMinutes.Value, SqlDbType.Int)); }
            if (r.DailyCheckinOnlinePoints.HasValue) { setParts.Add("DailyCheckinOnlinePoints=@dco"); ps.Add(P("@dco", r.DailyCheckinOnlinePoints.Value, SqlDbType.Int)); }

            var sql = $"UPDATE {W}ShopSettings SET {string.Join(",", setParts)} WHERE Id=1";
            using (var uq = Cmd(c, sql, tx, ps.ToArray())) await uq.ExecuteNonQueryAsync();

            if (r.ResetSeasonTopup)
            {
                using var rq = Cmd(c, $"UPDATE {W}PlayerWallets SET SeasonTopupBaht=0,UpdatedUtc=GETUTCDATE()", tx);
                await rq.ExecuteNonQueryAsync();
            }

            await Audit(c, tx, actor, "shop.settings.update", "ShopSettings", r.Reason.Trim(), before, new { r.PromptPayNumber, r.PromptPayName, r.BankName, r.PointsPerBaht, r.MinTopupBaht, r.SlipVerifyMode, r.PromoSeasonName, r.ResetSeasonTopup, r.TmwEnabled, r.TmwUser, r.TmwConId, r.TmwPromptPayType, r.TmwPromptPayNo, r.TmwPromptPayName, r.TmwDummyMode, apiKeyUpdated = storedApiKey != null, tmwPwUpdated = storedTmwPw != null });
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task RecordTmwSessionAsync(string idPay, int memberPropId, string loginId, int amountBaht, decimal amountExact, int pointsPreview, string channel, int timeOutSec)
    {
        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            var expiresUtc = DateTime.UtcNow.AddSeconds(Math.Clamp(timeOutSec, 60, 3600));
            using var q = Cmd(c,
                $"INSERT {W}TmwPaySessions(IdPay,MemberPropId,LoginId,AmountBaht,AmountExact,PointsPreview,Channel,Status,CreatedUtc,ExpiresUtc) " +
                "VALUES(@id,@mid,@lid,@baht,@exact,@pts,@ch,'open',GETUTCDATE(),@exp)",
                tx,
                P("@id", idPay, SqlDbType.VarChar, 64),
                P("@mid", memberPropId, SqlDbType.Int),
                P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@baht", amountBaht, SqlDbType.Int),
                P("@exact", amountExact, SqlDbType.Decimal),
                P("@pts", pointsPreview, SqlDbType.Int),
                P("@ch", channel, SqlDbType.VarChar, 24),
                P("@exp", expiresUtc, SqlDbType.DateTime));
            await q.ExecuteNonQueryAsync();
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<TmwSessionRecord?> GetOwnedTmwSessionAsync(string idPay, int memberPropId)
    {
        var rows = await Query(
            $"SELECT TOP 1 IdPay,MemberPropId,LoginId,AmountBaht,AmountExact,Status,OrderId FROM {W}TmwPaySessions WHERE IdPay=@id AND MemberPropId=@mid",
            P("@id", idPay, SqlDbType.VarChar, 64), P("@mid", memberPropId, SqlDbType.Int));
        if (rows.Count != 1) return null;
        var r = rows[0];
        return new TmwSessionRecord(
            r["IdPay"]!.ToString()!,
            Convert.ToInt32(r["MemberPropId"]),
            r["LoginId"]!.ToString()!,
            Convert.ToInt32(r["AmountBaht"]),
            Convert.ToDecimal(r["AmountExact"]),
            r["Status"]!.ToString()!,
            r["OrderId"]?.ToString());
    }

    public async Task MarkTmwSessionStatusAsync(string idPay, int memberPropId, string nextStatus)
    {
        if (nextStatus is not ("cancelled" or "expired")) return;
        using var c = await Open();
        using var q = Cmd(c,
            $"UPDATE {W}TmwPaySessions SET Status=@st WHERE IdPay=@id AND MemberPropId=@mid AND Status='open'",
            null,
            P("@st", nextStatus, SqlDbType.VarChar, 20),
            P("@id", idPay, SqlDbType.VarChar, 64),
            P("@mid", memberPropId, SqlDbType.Int));
        await q.ExecuteNonQueryAsync();
    }

    public async Task<Dictionary<string, object?>> CompleteTmwTopupOrderAsync(
        string idPay, int memberPropId, string loginId, int confirmedBaht, string sourceChannel, bool isDummy, string? datePay)
    {
        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);

            using var sq = Cmd(c,
                $"SELECT TOP 1 IdPay,MemberPropId,LoginId,AmountBaht,Status,OrderId FROM {W}TmwPaySessions WITH(UPDLOCK,HOLDLOCK) WHERE IdPay=@id AND MemberPropId=@mid",
                tx, P("@id", idPay, SqlDbType.VarChar, 64), P("@mid", memberPropId, SqlDbType.Int));
            var srows = await Rows(sq);
            if (srows.Count != 1)
                throw new ApiError(404, "ไม่พบรายการ QR นี้ในบัญชีของคุณ กรุณาสร้าง QR Code ใหม่");
            var srow = srows[0];
            var curStatus = srow["Status"]?.ToString() ?? "";
            if (curStatus == "confirmed")
                throw new ApiError(409, "รายการ QR นี้ได้รับพอยต์ไปแล้ว ไม่สามารถยืนยันซ้ำได้");
            if (curStatus != "open")
                throw new ApiError(409, "รายการ QR นี้ถูกยกเลิกหรือหมดอายุแล้ว กรุณาสร้าง QR ใหม่");

            int amountBaht = confirmedBaht > 0 ? confirmedBaht : Convert.ToInt32(srow["AmountBaht"]);
            if (amountBaht <= 0 || amountBaht > 200000)
                throw new ApiError(400, "ยอดเงินที่ยืนยันไม่ถูกต้อง");

            string transferRef = "TMW-" + idPay;
            if (transferRef.Length > 64) transferRef = transferRef[..64];
            using (var dup = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WITH(HOLDLOCK) WHERE TransferRef=@ref AND Status IN('pending','approved')", tx, P("@ref", transferRef, SqlDbType.NVarChar, 64)))
            {
                if (Convert.ToInt32(await dup.ExecuteScalarAsync()) > 0)
                    throw new ApiError(409, "รายการโอนนี้ถูกบันทึกและเติมพอยต์ไปแล้ว");
            }

            using var rateQ = Cmd(c, $"SELECT TOP 1 PointsPerBaht FROM {W}ShopSettings WHERE Id=1", tx);
            int rate = Math.Max(1, Convert.ToInt32(await rateQ.ExecuteScalarAsync() ?? 10));
            long pointsLong = (long)amountBaht * rate;
            if (pointsLong > int.MaxValue) throw new ApiError(400, "จำนวนพอยต์เกินขอบเขต");
            int points = (int)pointsLong;

            string orderId = "TP" + DateTime.UtcNow.ToString("yyyyMMddHHmmss", CultureInfo.InvariantCulture) + Convert.ToHexString(RandomNumberGenerator.GetBytes(3));
            string channelCol = isDummy ? "tmweasy_dummy" : "tmweasy_qr";
            string reviewer = isDummy ? "tmweasy-dummy" : "tmweasy-auto";
            string note = isDummy
                ? $"[DUMMY] ทดสอบเติมเงิน QR ({sourceChannel}) id_pay={idPay}"
                : $"เติมเงิน PromptPay QR อัตโนมัติ ({sourceChannel}) id_pay={idPay}" + (string.IsNullOrWhiteSpace(datePay) ? "" : $" [{datePay}]");
            if (note.Length > 250) note = note[..250];

            using (var ins = Cmd(c,
                $"INSERT {W}TopupOrders(OrderId,MemberPropId,LoginId,AmountBaht,PointsAwarded,Channel,TransferRef,SlipFileName,SlipSha256,Status,Note,ReviewedBy,ReviewedUtc,CreatedUtc) " +
                "VALUES(@oid,@mid,@lid,@baht,@pts,@ch,@ref,NULL,NULL,'approved',@note,@rev,GETUTCDATE(),GETUTCDATE())",
                tx,
                P("@oid", orderId, SqlDbType.VarChar, 32),
                P("@mid", memberPropId, SqlDbType.Int),
                P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@baht", amountBaht, SqlDbType.Int),
                P("@pts", points, SqlDbType.Int),
                P("@ch", channelCol, SqlDbType.VarChar, 24),
                P("@ref", transferRef, SqlDbType.NVarChar, 64),
                P("@note", note, SqlDbType.NVarChar, 250),
                P("@rev", reviewer, SqlDbType.VarChar, 32)))
            {
                await ins.ExecuteNonQueryAsync();
            }

            int balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, points, amountBaht, "topup", orderId, note);

            using (var updS = Cmd(c,
                $"UPDATE {W}TmwPaySessions SET Status='confirmed',OrderId=@oid,ConfirmedUtc=GETUTCDATE() WHERE IdPay=@id AND MemberPropId=@mid AND Status='open'",
                tx, P("@oid", orderId, SqlDbType.VarChar, 32), P("@id", idPay, SqlDbType.VarChar, 64), P("@mid", memberPropId, SqlDbType.Int)))
            {
                if (await updS.ExecuteNonQueryAsync() != 1)
                    throw new ApiError(409, "รายการนี้ถูกยืนยันไปแล้ว");
            }

            using var wq = Cmd(c, $"SELECT PointsBalance,TotalTopupBaht,SeasonTopupBaht FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var wrow = (await Rows(wq))[0];

            tx.Commit();
            return new Dictionary<string, object?>
            {
                ["orderId"] = orderId,
                ["idPay"] = idPay,
                ["status"] = "approved",
                ["amountBaht"] = amountBaht,
                ["pointsAwarded"] = points,
                ["balanceAfter"] = balanceAfter,
                ["totalTopupBaht"] = Convert.ToInt32(wrow["TotalTopupBaht"]),
                ["seasonTopupBaht"] = Convert.ToInt32(wrow["SeasonTopupBaht"]),
                ["dummyMode"] = isDummy
            };
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, "รายการโอนนี้ถูกบันทึกและเติมพอยต์ไปแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> GetMemberDashboard(int memberPropId, string loginId)
    {
        using var c = await Open();
        await EnsureWallet(c, null, memberPropId, loginId);

        using var wq = Cmd(c, $"SELECT MemberPropId,LoginId,PointsBalance,OnlinePoints,TotalTopupBaht,SeasonTopupBaht,LastDailyCheckinDate,DailyCheckinStreak,UpdatedUtc FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var wallet = (await Rows(wq))[0];
        int seasonBaht = Convert.ToInt32(wallet["SeasonTopupBaht"]);
        var thaiToday = DateTime.UtcNow.AddHours(7).Date;
        DateTime? lastCheckin = wallet["LastDailyCheckinDate"] as DateTime?;
        wallet["CheckedInToday"] = lastCheckin.HasValue && lastCheckin.Value.Date == thaiToday;

        using var sq = Cmd(c, $"SELECT TOP 1 PromptPayNumber,PromptPayName,BankName,PointsPerBaht,MinTopupBaht,SlipVerifyMode,PromoSeasonName,TmwEnabled,TmwPromptPayType,TmwPromptPayNo,TmwPromptPayName,TmwDummyMode,DiscordUrl,OnlinePointsPerPulse,OnlinePulseMinutes,DailyCheckinOnlinePoints FROM {W}ShopSettings WHERE Id=1");
        var settings = (await Rows(sq))[0];

        using var cq = Cmd(c, $"SELECT c.charPropID,c.charName,c.Lv,c.used,c.money,c.glogin,c.glogout FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@id AND c.used=1 ORDER BY c.charPropID", null, P("@id", memberPropId, SqlDbType.Int));
        var characters = await Rows(cq);

        using var oq = Cmd(c, $"SELECT COUNT(*) FROM {M}LoginTable WHERE propid=@id", null, P("@id", memberPropId, SqlDbType.Int));
        bool accountOnline = Convert.ToInt32(await oq.ExecuteScalarAsync()) > 0;

        using var tq = Cmd(c, $"SELECT TierId,SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,SortOrder FROM {W}TopupTiers WHERE Enabled=1 ORDER BY ThresholdBaht,SortOrder,TierId");
        var tiers = await Rows(tq);
        using var clq = Cmd(c, $"SELECT TierId,ClaimedUtc FROM {W}TopupTierClaims WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var claimedMap = (await Rows(clq)).ToDictionary(r => Convert.ToInt32(r["TierId"]), r => r["ClaimedUtc"]);
        foreach (var t in tiers)
        {
            int tid = Convert.ToInt32(t["TierId"]);
            int threshold = Convert.ToInt32(t["ThresholdBaht"]);
            bool claimed = claimedMap.ContainsKey(tid);
            t["claimed"] = claimed;
            t["claimedUtc"] = claimed ? claimedMap[tid] : null;
            t["eligible"] = !claimed && seasonBaht >= threshold;
            t["progressPct"] = Math.Min(100, (int)Math.Round(seasonBaht * 100.0 / Math.Max(1, threshold)));
            t["items"] = ParseAndValidateBundle(t["ItemsJson"]?.ToString() ?? "[]");
            t.Remove("ItemsJson");
        }

        using var mq = Cmd(c, $"SELECT MallId,Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,SoldCount,SortOrder FROM {W}MallItems WHERE Enabled=1 ORDER BY SortOrder,MallId");
        var mall = await Rows(mq);
        foreach (var m in mall)
        {
            m["CurrencyType"] = (m["CurrencyType"]?.ToString() ?? "points").Trim().ToLowerInvariant();
            m["items"] = ParseAndValidateBundle(m["ItemsJson"]?.ToString() ?? "[]");
            m.Remove("ItemsJson");
        }

        int maxCharLv = characters.Count > 0 ? characters.Max(ch => Convert.ToInt32(ch["Lv"] ?? 0)) : 0;
        var levelRewards = await GetLevelRewardsForMemberInternal(c, memberPropId, maxCharLv);
        var bosses = await GetPublicBossSchedulesInternal(c);

        using var iq = Cmd(c, $"SELECT TOP 50 InboxId,SourceKind,SourceRef,Title,ItemsJson,Status,TargetCharId,TargetCharName,DeliverySummary,CreatedUtc,DeliveredUtc FROM {W}PlayerInbox WHERE MemberPropId=@id ORDER BY CASE WHEN Status='pending' THEN 0 ELSE 1 END, InboxId DESC", null, P("@id", memberPropId, SqlDbType.Int));
        var inbox = await Rows(iq);
        foreach (var item in inbox)
        {
            item["items"] = ParseAndValidateBundle(item["ItemsJson"]?.ToString() ?? "[]");
            item.Remove("ItemsJson");
        }

        using var topq = Cmd(c, $"SELECT TOP 30 OrderId,AmountBaht,PointsAwarded,Channel,TransferRef,Status,Note,ReviewedBy,ReviewedUtc,CreatedUtc FROM {W}TopupOrders WHERE MemberPropId=@id ORDER BY CreatedUtc DESC", null, P("@id", memberPropId, SqlDbType.Int));
        var topups = await Rows(topq);

        using var ledq = Cmd(c, $"SELECT TOP 30 Id,DeltaPoints,BalanceAfter,Kind,RefId,Note,CreatedUtc FROM {W}PointLedger WHERE MemberPropId=@id ORDER BY Id DESC", null, P("@id", memberPropId, SqlDbType.Int));
        var ledger = await Rows(ledq);

        return new { wallet, settings, accountOnline, gameRunning = s.GameRunning(), characters, tiers, mall, inbox, topups, ledger, levelRewards, bosses };
    }

    public async Task PrecheckTopupOrder(int memberPropId, int amountBaht, int minBaht, string? transferRef, string? slipSha256)
    {
        if (amountBaht < minBaht || amountBaht > 200000)
            throw new ApiError(400, $"ยอดเติมเงินต้องอยู่ระหว่าง {minBaht:N0} – 200,000 บาท");

        using var c = await Open();
        using (var pend = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WHERE MemberPropId=@mid AND Status='pending'", null, P("@mid", memberPropId, SqlDbType.Int)))
        {
            if (Convert.ToInt32(await pend.ExecuteScalarAsync()) >= MaxPendingTopupsPerPlayer)
                throw new ApiError(409, $"คุณมีรายการเติมเงินรอตรวจสอบครบ {MaxPendingTopupsPerPlayer} รายการแล้ว กรุณารอแอดมินตรวจสอบก่อนส่งรายการใหม่");
        }

        var cleanRef = string.IsNullOrWhiteSpace(transferRef) ? null : transferRef.Trim()[..Math.Min(64, transferRef.Trim().Length)];
        if (cleanRef != null)
        {
            using var dupRef = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WHERE TransferRef=@ref AND Status IN('pending','approved')", null, P("@ref", cleanRef, SqlDbType.NVarChar, 64));
            if (Convert.ToInt32(await dupRef.ExecuteScalarAsync()) > 0)
                throw new ApiError(409, "เลขอ้างอิงสลิปนี้ถูกใช้แจ้งโอนไปแล้ว");
        }
        if (!string.IsNullOrEmpty(slipSha256))
        {
            using var dupSha = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WHERE SlipSha256=@sha AND Status IN('pending','approved')", null, P("@sha", slipSha256, SqlDbType.VarChar, 64));
            if (Convert.ToInt32(await dupSha.ExecuteScalarAsync()) > 0)
                throw new ApiError(409, "รูปสลิปนี้ถูกส่งเข้าระบบไปแล้ว ไม่สามารถส่งซ้ำได้");
        }
    }

    public async Task<Dictionary<string, object?>> CreateTopupOrder(
        int memberPropId, string loginId, int amountBaht, string? transferRef,
        string? slipFileName, string? slipSha256, string? note, bool autoApproved, string? autoReviewer)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var sq = Cmd(c, $"SELECT TOP 1 PointsPerBaht,MinTopupBaht FROM {W}ShopSettings WHERE Id=1", tx);
            var sr = (await Rows(sq))[0];
            int rate = Convert.ToInt32(sr["PointsPerBaht"]);
            int minBaht = Convert.ToInt32(sr["MinTopupBaht"]);
            if (amountBaht < minBaht || amountBaht > 200000)
                throw new ApiError(400, $"ยอดเติมเงินต้องอยู่ระหว่าง {minBaht:N0} – 200,000 บาท");

            if (!autoApproved)
            {
                using var pend = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WITH(HOLDLOCK) WHERE MemberPropId=@mid AND Status='pending'", tx, P("@mid", memberPropId, SqlDbType.Int));
                if (Convert.ToInt32(await pend.ExecuteScalarAsync()) >= MaxPendingTopupsPerPlayer)
                    throw new ApiError(409, $"คุณมีรายการเติมเงินรอตรวจสอบครบ {MaxPendingTopupsPerPlayer} รายการแล้ว กรุณารอแอดมินตรวจสอบก่อนส่งรายการใหม่");
            }

            var cleanRef = string.IsNullOrWhiteSpace(transferRef) ? null : transferRef.Trim()[..Math.Min(64, transferRef.Trim().Length)];
            if (cleanRef != null)
            {
                using var dupRef = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WITH(HOLDLOCK) WHERE TransferRef=@ref AND Status IN('pending','approved')", tx, P("@ref", cleanRef, SqlDbType.NVarChar, 64));
                if (Convert.ToInt32(await dupRef.ExecuteScalarAsync()) > 0)
                    throw new ApiError(409, "เลขอ้างอิงสลิปนี้ถูกใช้แจ้งโอนไปแล้ว");
            }
            if (!string.IsNullOrEmpty(slipSha256))
            {
                using var dupSha = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupOrders WITH(HOLDLOCK) WHERE SlipSha256=@sha AND Status IN('pending','approved')", tx, P("@sha", slipSha256, SqlDbType.VarChar, 64));
                if (Convert.ToInt32(await dupSha.ExecuteScalarAsync()) > 0)
                    throw new ApiError(409, "รูปสลิปนี้ถูกส่งเข้าระบบไปแล้ว ไม่สามารถส่งซ้ำได้");
            }

            long pointsLong = (long)amountBaht * rate;
            if (pointsLong > int.MaxValue) throw new ApiError(400, "จำนวนพอยต์เกินขอบเขต");
            int points = (int)pointsLong;
            string orderId = "TP" + DateTime.UtcNow.ToString("yyyyMMddHHmmss") + Convert.ToHexString(RandomNumberGenerator.GetBytes(3));
            string status = autoApproved ? "approved" : "pending";
            string channel = autoApproved ? "slip_api" : "promptpay_slip";

            using (var ins = Cmd(c,
                $"INSERT {W}TopupOrders(OrderId,MemberPropId,LoginId,AmountBaht,PointsAwarded,Channel,TransferRef,SlipFileName,SlipSha256,Status,Note,ReviewedBy,ReviewedUtc,CreatedUtc) VALUES(@oid,@mid,@lid,@baht,@pts,@ch,@ref,@file,@sha,@st,@note,@rev,@revUtc,GETUTCDATE())",
                tx,
                P("@oid", orderId, SqlDbType.VarChar, 32), P("@mid", memberPropId, SqlDbType.Int),
                P("@lid", loginId, SqlDbType.VarChar, 16), P("@baht", amountBaht, SqlDbType.Int),
                P("@pts", points, SqlDbType.Int), P("@ch", channel, SqlDbType.VarChar, 24),
                P("@ref", cleanRef, SqlDbType.NVarChar, 64), P("@file", slipFileName, SqlDbType.NVarChar, 120),
                P("@sha", slipSha256, SqlDbType.VarChar, 64), P("@st", status, SqlDbType.VarChar, 20),
                P("@note", string.IsNullOrWhiteSpace(note) ? null : note.Trim()[..Math.Min(250, note.Trim().Length)], SqlDbType.NVarChar, 250),
                P("@rev", autoApproved ? (autoReviewer ?? "slip-api") : null, SqlDbType.VarChar, 32),
                P("@revUtc", autoApproved ? DateTime.UtcNow : null, SqlDbType.DateTime)))
            {
                await ins.ExecuteNonQueryAsync();
            }

            int balanceAfter = 0;
            if (autoApproved)
            {
                balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, points, amountBaht, "topup", orderId, $"เติมเงินอัตโนมัติ {amountBaht:N0} บาท");
            }
            tx.Commit();
            return new Dictionary<string, object?> { ["orderId"] = orderId, ["status"] = status, ["amountBaht"] = amountBaht, ["pointsAwarded"] = points, ["balanceAfter"] = balanceAfter };
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, "เลขอ้างอิงหรือรูปสลิปนี้ถูกใช้แจ้งโอนไปแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task<int> CreditWalletInternal(SqlConnection c, SqlTransaction tx, int memberPropId, string loginId, int deltaPoints, int addBaht, string kind, string refId, string note)
    {
        await EnsureWallet(c, tx, memberPropId, loginId);
        using var wq = Cmd(c, $"SELECT PointsBalance FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
        int current = Convert.ToInt32(await wq.ExecuteScalarAsync());
        long next = (long)current + deltaPoints;
        if (next < 0 || next > int.MaxValue) throw new ApiError(409, "ยอดพอยต์ไม่เพียงพอหรือเกินขอบเขต");
        int balance = (int)next;
        using (var uq = Cmd(c, $"UPDATE {W}PlayerWallets SET PointsBalance=@bal,TotalTopupBaht=TotalTopupBaht+@baht,SeasonTopupBaht=SeasonTopupBaht+@baht,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
            P("@bal", balance, SqlDbType.Int), P("@baht", addBaht, SqlDbType.Int), P("@id", memberPropId, SqlDbType.Int)))
        {
            await uq.ExecuteNonQueryAsync();
        }
        using (var lq = Cmd(c, $"INSERT {W}PointLedger(MemberPropId,LoginId,DeltaPoints,BalanceAfter,Kind,RefId,Note,CreatedUtc) VALUES(@mid,@lid,@delta,@bal,@kind,@ref,@note,GETUTCDATE())", tx,
            P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
            P("@delta", deltaPoints, SqlDbType.Int), P("@bal", balance, SqlDbType.Int),
            P("@kind", kind, SqlDbType.VarChar, 32), P("@ref", refId, SqlDbType.VarChar, 64),
            P("@note", note[..Math.Min(250, note.Length)], SqlDbType.NVarChar, 250)))
        {
            await lq.ExecuteNonQueryAsync();
        }
        return balance;
    }

    public async Task<TopupReviewResult> ReviewTopupOrder(string orderId, TopupReviewRequest r, Actor actor)
    {
        if (r.Approve && !string.Equals(actor.Role, "owner", StringComparison.Ordinal))
            throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถอนุมัติรายการเติมเงินได้");
        Reason(r.Reason);
        if (string.IsNullOrEmpty(orderId) || !Regex.IsMatch(orderId, @"\A[A-Za-z0-9_-]{6,32}\z")) throw new ApiError(400, "รหัสรายการเติมเงินไม่ถูกต้อง");
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var q = Cmd(c, $"SELECT OrderId,MemberPropId,LoginId,AmountBaht,PointsAwarded,SlipFileName,Status FROM {W}TopupOrders WITH(UPDLOCK,HOLDLOCK) WHERE OrderId=@oid", tx, P("@oid", orderId, SqlDbType.VarChar, 32));
            var rows = await Rows(q);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบรายการเติมเงิน");
            var row = rows[0];
            if ((string)row["Status"]! != "pending") throw new ApiError(409, "รายการนี้ถูกตรวจสอบไปแล้ว");

            int memId = Convert.ToInt32(row["MemberPropId"]);
            string loginId = row["LoginId"]!.ToString()!;
            int baht = Convert.ToInt32(row["AmountBaht"]);
            int pts = Convert.ToInt32(row["PointsAwarded"]);
            string? slipFileName = row["SlipFileName"]?.ToString();
            string nextStatus = r.Approve ? "approved" : "rejected";

            string updateSql = r.Approve
                ? $"UPDATE {W}TopupOrders SET Status=@st,Note=@note,ReviewedBy=@rev,ReviewedUtc=GETUTCDATE() WHERE OrderId=@oid AND Status='pending'"
                : $"UPDATE {W}TopupOrders SET Status=@st,Note=@note,SlipFileName=NULL,ReviewedBy=@rev,ReviewedUtc=GETUTCDATE() WHERE OrderId=@oid AND Status='pending'";
            using (var uq = Cmd(c, updateSql, tx,
                P("@st", nextStatus, SqlDbType.VarChar, 20), P("@note", r.Reason.Trim(), SqlDbType.NVarChar, 250),
                P("@rev", actor.Name, SqlDbType.VarChar, 32), P("@oid", orderId, SqlDbType.VarChar, 32)))
            {
                if (await uq.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "รายการนี้ถูกตรวจสอบไปแล้ว");
            }

            int? balanceAfter = null;
            if (r.Approve)
            {
                balanceAfter = await CreditWalletInternal(c, tx, memId, loginId, pts, baht, "topup", orderId, $"อนุมัติเติมเงิน {baht:N0} บาท ({actor.Name})");
            }

            await Audit(c, tx, actor, r.Approve ? "topup.approve" : "topup.reject", orderId, r.Reason.Trim(), row, new { status = nextStatus, balanceAfter });
            tx.Commit();
            return new TopupReviewResult(orderId, nextStatus, balanceAfter, r.Approve ? null : slipFileName);
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> AdminAdjustWallet(WalletAdjustRequest r, Actor actor)
    {
        Reason(r.Reason);
        GameLogin(r.LoginId);
        if (r.DeltaPoints == 0 && r.AddTopupBaht == 0 && r.DeltaOnlinePoints == 0) throw new ApiError(400, "ต้องระบุจำนวนพอยต์ แต้มออนไลน์ หรือยอดสะสมที่ต้องการปรับ");
        if (r.AddTopupBaht < 0 || r.AddTopupBaht > 200000 || r.DeltaPoints is < -10000000 or > 10000000 || r.DeltaOnlinePoints is < -10000000 or > 10000000) throw new ApiError(400, "จำนวนปรับยอดอยู่นอกช่วงที่อนุญาต");
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var mq = Cmd(c, $"SELECT propid,id_loginid FROM {M}chr_log_info WHERE id_loginid=@login", tx, P("@login", r.LoginId, SqlDbType.VarChar, 16));
            var mrows = await Rows(mq);
            if (mrows.Count != 1) throw new ApiError(404, "ไม่พบบัญชีผู้เล่นนี้");
            int memId = Convert.ToInt32(mrows[0]["propid"]);
            string loginId = mrows[0]["id_loginid"]!.ToString()!;
            string refId = "ADJ" + DateTime.UtcNow.ToString("yyyyMMddHHmmss");
            int balance = await CreditWalletInternal(c, tx, memId, loginId, r.DeltaPoints, r.AddTopupBaht, "admin_adjust", refId, r.Reason.Trim());
            int onlineBalance = 0;
            if (r.DeltaOnlinePoints != 0)
                onlineBalance = await CreditOnlinePointsInternal(c, tx, memId, loginId, r.DeltaOnlinePoints, "admin_adjust_op", refId, r.Reason.Trim());
            else
            {
                using var oq = Cmd(c, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", tx, P("@id", memId, SqlDbType.Int));
                onlineBalance = Convert.ToInt32(await oq.ExecuteScalarAsync() ?? 0);
            }
            await Audit(c, tx, actor, "wallet.adjust", loginId, r.Reason.Trim(), null, new { memId, r.DeltaPoints, r.DeltaOnlinePoints, r.AddTopupBaht, balance, onlineBalance });
            tx.Commit();
            return new { loginId, balance, onlineBalance, addedTopupBaht = r.AddTopupBaht };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> ClaimTopupTier(int memberPropId, string loginId, int tierId)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var tq = Cmd(c, $"SELECT TierId,Title,ThresholdBaht,BonusPoints,ItemsJson,Enabled FROM {W}TopupTiers WITH(HOLDLOCK) WHERE TierId=@tid", tx, P("@tid", tierId, SqlDbType.Int));
            var trows = await Rows(tq);
            if (trows.Count != 1 || !Convert.ToBoolean(trows[0]["Enabled"])) throw new ApiError(404, "ไม่พบขั้นโปรโมชั่นนี้หรือปิดใช้งานแล้ว");
            var tier = trows[0];
            int threshold = Convert.ToInt32(tier["ThresholdBaht"]);
            int bonusPts = Convert.ToInt32(tier["BonusPoints"]);
            string title = tier["Title"]!.ToString()!;
            string itemsJson = tier["ItemsJson"]!.ToString()!;
            ParseAndValidateBundle(itemsJson);

            using var wq = Cmd(c, $"SELECT SeasonTopupBaht FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
            int seasonBaht = Convert.ToInt32(await wq.ExecuteScalarAsync());
            if (seasonBaht < threshold) throw new ApiError(409, $"ยอดเติมสะสมยังไม่ถึง {threshold:N0} บาท (ปัจจุบัน {seasonBaht:N0} บาท)");

            using var chk = Cmd(c, $"SELECT COUNT(*) FROM {W}TopupTierClaims WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid AND TierId=@tid", tx, P("@mid", memberPropId, SqlDbType.Int), P("@tid", tierId, SqlDbType.Int));
            if (Convert.ToInt32(await chk.ExecuteScalarAsync()) > 0) throw new ApiError(409, "คุณรับของรางวัลขั้นนี้ไปแล้ว");

            using (var ins = Cmd(c, $"INSERT {W}TopupTierClaims(MemberPropId,LoginId,TierId,ClaimedUtc) VALUES(@mid,@lid,@tid,GETUTCDATE())", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16), P("@tid", tierId, SqlDbType.Int)))
            {
                await ins.ExecuteNonQueryAsync();
            }

            if (bonusPts > 0)
            {
                await CreditWalletInternal(c, tx, memberPropId, loginId, bonusPts, 0, "tier_bonus", $"TIER-{tierId}", $"โบนัสพอยต์โปรโมชั่น: {title}");
            }

            using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'tier_claim',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@ref", $"TIER-{tierId}", SqlDbType.VarChar, 64), P("@title", title, SqlDbType.NVarChar, 120),
                P("@json", itemsJson, SqlDbType.NVarChar, -1));
            long inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            tx.Commit();
            return new { inboxId, tierId, bonusPoints = bonusPts, message = "รับของรางวัลเข้ากล่องของขวัญแล้ว กดส่งเข้าคลังตัวละครได้เลย" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> BuyMallItem(int memberPropId, string loginId, int mallId, int quantity, string? giftCharName = null)
    {
        if (quantity is < 1 or > 20) throw new ApiError(400, "จำนวนซื้อต้องอยู่ระหว่าง 1–20");
        string cleanGiftName = (giftCharName ?? "").Trim();
        if (cleanGiftName.Length > 32) throw new ApiError(400, "ชื่อตัวละครผู้รับของขวัญยาวเกินไป");

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var mq = Cmd(c, $"SELECT MallId,Title,CurrencyType,PricePoints,ItemsJson,StockLimit,SoldCount,Enabled FROM {W}MallItems WITH(UPDLOCK,HOLDLOCK) WHERE MallId=@id", tx, P("@id", mallId, SqlDbType.Int));
            var rows = await Rows(mq);
            if (rows.Count != 1 || !Convert.ToBoolean(rows[0]["Enabled"])) throw new ApiError(404, "ไม่พบสินค้านี้หรือปิดขายชั่วคราว");
            var item = rows[0];
            string title = item["Title"]!.ToString()!;
            string currency = (item["CurrencyType"]?.ToString() ?? "points").Trim().ToLowerInvariant();
            bool useOnline = currency == "online";
            int price = Convert.ToInt32(item["PricePoints"]);
            int sold = Convert.ToInt32(item["SoldCount"]);
            int? stock = item["StockLimit"] == null ? null : Convert.ToInt32(item["StockLimit"]);
            if (stock != null && sold + quantity > stock.Value) throw new ApiError(409, "สินค้าหมดสต็อกแล้ว");

            long totalCostLong = (long)price * quantity;
            if (totalCostLong > int.MaxValue) throw new ApiError(400, "ยอดซื้อเกินขอบเขต");
            int totalCost = (int)totalCostLong;

            // Resolve gift recipient if specified
            int targetMemberId = memberPropId;
            string targetLoginId = loginId;
            string? resolvedGiftChar = null;
            if (cleanGiftName.Length > 0)
            {
                using var gq = Cmd(c,
                    $"SELECT TOP 1 m.propid, RTRIM(l.id_loginid) AS id_loginid, RTRIM(c.charName) AS charName " +
                    $"FROM {G}CharInfo c JOIN {M}charname_1 m ON m.charpropid = c.charPropID JOIN {M}chr_log_info l ON l.propid = m.propid " +
                    $"WHERE c.used=1 AND RTRIM(c.charName)=@cname",
                    tx, P("@cname", cleanGiftName, SqlDbType.NVarChar, 32));
                var gRows = await Rows(gq);
                if (gRows.Count != 1) throw new ApiError(404, $"ไม่พบตัวละครผู้รับของขวัญชื่อ \"{cleanGiftName}\"");
                targetMemberId = Convert.ToInt32(gRows[0]["propid"]);
                targetLoginId = (gRows[0]["id_loginid"]?.ToString() ?? "").Trim();
                resolvedGiftChar = (gRows[0]["charName"]?.ToString() ?? cleanGiftName).Trim();
                if (targetMemberId == memberPropId) throw new ApiError(400, "ไม่สามารถส่งของขวัญให้ไอดีตัวเองได้ (กดซื้อปกติแทนได้เลย)");
                await EnsureWallet(c, tx, targetMemberId, targetLoginId);
            }

            var bundle = ParseAndValidateBundle(item["ItemsJson"]!.ToString()!);
            var expanded = bundle.Select(b => new BundleItem(b.ItemId, checked(b.Count * quantity), b.Label)).ToList();
            ValidateBundleList(expanded);

            // Validate expanded bundle won't exceed deliverable limits (max 36 slots / online rows)
            int totalPlannedSlots = 0;
            int totalNonStackable = 0;
            int totalOnlineRows = 0;
            foreach (var e in expanded)
            {
                var def = await ItemDefinition(e.ItemId, c, tx);
                int max = Math.Clamp(Convert.ToInt32(def["maxcount"]), 1, 255);
                int stacks = (e.Count + max - 1) / max;
                totalPlannedSlots += stacks;
                if (max == 1) totalNonStackable += e.Count;
                totalOnlineRows += (e.Count == 1 ? 1 : (e.Count > 10 && max >= 2 ? stacks : e.Count));
            }
            if (totalNonStackable > 36 || totalPlannedSlots > 36 || totalOnlineRows > 36)
                throw new ApiError(400, "จำนวนไอเทมรวมเกินขีดจำกัดที่ส่งเข้าตัวละครได้ต่อครั้ง (สูงสุด 36 ช่อง) กรุณาลดจำนวนซื้อต่อรายการ");

            string refId = $"MALL-{mallId}-{DateTime.UtcNow:yyyyMMddHHmmss}";
            string ledgerNote = resolvedGiftChar != null ? $"ส่งของขวัญให้ {resolvedGiftChar}: {title} x{quantity}" : $"ซื้อสินค้า: {title} x{quantity}";
            int balanceAfter;
            int onlineBalanceAfter;
            if (useOnline)
            {
                onlineBalanceAfter = await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, -totalCost, "mall_buy_op", refId, ledgerNote);
                using var bq = Cmd(c, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
                balanceAfter = Convert.ToInt32(await bq.ExecuteScalarAsync() ?? 0);
            }
            else
            {
                balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, -totalCost, 0, "mall_buy", refId, ledgerNote);
                using var oq = Cmd(c, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
                onlineBalanceAfter = Convert.ToInt32(await oq.ExecuteScalarAsync() ?? 0);
            }

            using (var suq = Cmd(c, $"UPDATE {W}MallItems SET SoldCount=SoldCount+@qty WHERE MallId=@id", tx, P("@qty", quantity, SqlDbType.Int), P("@id", mallId, SqlDbType.Int)))
            {
                await suq.ExecuteNonQueryAsync();
            }

            string inboxTitle = resolvedGiftChar != null
                ? $"[ของขวัญจาก {loginId}] {(quantity > 1 ? $"{title} x{quantity}" : title)}"
                : (quantity > 1 ? $"{title} x{quantity}" : title);
            if (inboxTitle.Length > 120) inboxTitle = inboxTitle[..120];
            string sourceKind = resolvedGiftChar != null ? "gift" : "mall_buy";

            using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,@skind,@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                P("@mid", targetMemberId, SqlDbType.Int), P("@lid", targetLoginId, SqlDbType.VarChar, 16),
                P("@skind", sourceKind, SqlDbType.VarChar, 32),
                P("@ref", refId, SqlDbType.VarChar, 64), P("@title", inboxTitle, SqlDbType.NVarChar, 120),
                P("@json", JsonSerializer.Serialize(expanded), SqlDbType.NVarChar, -1));
            long inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            tx.Commit();
            string msg = resolvedGiftChar != null
                ? $"ส่งของขวัญให้ตัวละคร {resolvedGiftChar} เรียบร้อยแล้ว!"
                : "ซื้อสำเร็จ! ไอเทมอยู่ในกล่องของขวัญแล้ว กดส่งเข้าคลังตัวละครได้เลย";
            return new { inboxId, balanceAfter, onlineBalanceAfter, currencyType = currency, giftedTo = resolvedGiftChar, message = msg };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task<int> ResolveMileageServGroup(SqlConnection c, SqlTransaction? tx)
    {
        try
        {
            using var q = Cmd(c, "IF DB_ID(N'NageManager') IS NOT NULL AND OBJECT_ID(N'[NageManager].dbo.ServInfo', N'U') IS NOT NULL SELECT TOP 1 servGroup FROM [NageManager].dbo.ServInfo WHERE servname='system' ELSE SELECT NULL", tx);
            var val = await q.ExecuteScalarAsync();
            if (val != null && val != DBNull.Value) return Convert.ToInt32(val);
        }
        catch { /* fallback to server group 1 */ }
        return 1;
    }

    async Task<bool> HasItemToGameTable(SqlConnection c, SqlTransaction? tx)
    {
        try
        {
            using var q = Cmd(c, $"SELECT CASE WHEN OBJECT_ID(N'{M}Item_to_Game', N'U') IS NOT NULL THEN 1 ELSE 0 END", tx);
            return Convert.ToInt32(await q.ExecuteScalarAsync()) == 1;
        }
        catch { return false; }
    }

    public async Task<object> GetPendingMileageItems(int memberPropId, int charPropId)
    {
        using var c = await Open();
        using (var own = Cmd(c, $"SELECT COUNT(*) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int)))
        {
            if (Convert.ToInt32(await own.ExecuteScalarAsync()) != 1)
                throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");
        }
        if (!await HasItemToGameTable(c, null))
            return new { charPropId, rows = Array.Empty<object>() };

        int servGroup = await ResolveMileageServGroup(c, null);
        using var q = Cmd(c, $"SELECT TOP 60 idx, itemid, in_itemid, in_itemcnt FROM {M}Item_to_Game WHERE recv_charid=@cid AND recv_serv=@serv ORDER BY idx ASC", null,
            P("@cid", charPropId, SqlDbType.Int), P("@serv", servGroup, SqlDbType.Int));
        var rows = (await Rows(q)).Select(r =>
        {
            int iid = Convert.ToInt32(r["itemid"]);
            return new
            {
                idx = Convert.ToInt32(r["idx"]),
                itemId = iid,
                inItemId = r["in_itemid"] == null ? 0 : Convert.ToInt32(r["in_itemid"]),
                inItemCnt = r["in_itemcnt"] == null ? 0 : Convert.ToInt32(r["in_itemcnt"]),
                isBox = (iid >= 42501 && iid <= 42507)
            };
        }).ToList();
        return new { charPropId, servGroup, rows };
    }

    public async Task<object> DeliverInboxToWarehouse(int memberPropId, string loginId, long inboxId, int charPropId, string clientIp, bool preferOnline = false)
    {
        using var c = await Open();

        // Pre-validate inbox ownership/status and character ownership BEFORE acquiring any exclusive lock
        using (var preIq = Cmd(c, $"SELECT MemberPropId,Status FROM {W}PlayerInbox WHERE InboxId=@id", null, P("@id", inboxId, SqlDbType.BigInt)))
        {
            var preRows = await Rows(preIq);
            if (preRows.Count != 1 || Convert.ToInt32(preRows[0]["MemberPropId"]) != memberPropId)
                throw new ApiError(404, "ไม่พบรายการของขวัญนี้");
            if ((string)preRows[0]["Status"]! != "pending")
                throw new ApiError(409, "รายการนี้ถูกส่งเข้าคลังไปแล้ว");
        }
        using (var preOwn = Cmd(c, $"SELECT COUNT(*) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int)))
        {
            if (Convert.ToInt32(await preOwn.ExecuteScalarAsync()) != 1)
                throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");
        }

        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            // Re-validate inbox and character ownership inside the serialized transaction
            using var iq = Cmd(c, $"SELECT InboxId,MemberPropId,Title,ItemsJson,Status FROM {W}PlayerInbox WITH(UPDLOCK,HOLDLOCK) WHERE InboxId=@id", tx, P("@id", inboxId, SqlDbType.BigInt));
            var irows = await Rows(iq);
            if (irows.Count != 1 || Convert.ToInt32(irows[0]["MemberPropId"]) != memberPropId) throw new ApiError(404, "ไม่พบรายการของขวัญนี้");
            if ((string)irows[0]["Status"]! != "pending") throw new ApiError(409, "รายการนี้ถูกส่งเข้าคลังไปแล้ว");

            using var own = Cmd(c, $"SELECT COUNT(*) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", tx, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
            if (Convert.ToInt32(await own.ExecuteScalarAsync()) != 1) throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");

            bool gameRunning = s.GameRunning();
            var items = ParseAndValidateBundle(irows[0]["ItemsJson"]!.ToString()!);
            string title = irows[0]["Title"]!.ToString()!;

            // Whenever the game server is live, ALWAYS route through native Mileage table ([NageMember].dbo.Item_to_Game)
            // and NEVER touch CharInfo.titem_ + proditem with HOLDLOCK/TABLOCKX while the game server is running.
            if (gameRunning)
            {
                if (!await HasItemToGameTable(c, tx))
                    throw new ApiError(409, "เซิร์ฟเวอร์เกมกำลังทำงานและไม่พบตาราง Item_to_Game จึงไม่สามารถส่งของเข้าคลังโดยตรงได้ กรุณาหยุดเซิร์ฟเวอร์เกมก่อน");

                using var cq = Cmd(c, $"SELECT TOP 2 charName, used FROM {G}CharInfo WHERE charPropID=@cid", tx, P("@cid", charPropId, SqlDbType.Int));
                var crows = await Rows(cq);
                if (crows.Count != 1) throw new ApiError(404, "ไม่พบตัวละคร");
                if (Convert.ToInt32(crows[0]["used"]) != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
                string charName = (crows[0]["charName"]?.ToString() ?? "").TrimEnd();

                int servGroup = await ResolveMileageServGroup(c, tx);
                bool hasGiftBox42502 = false;
                try
                {
                    using var bq = Cmd(c, $"SELECT COUNT(*) FROM {G}iteminfo WHERE ItemID=42502", tx);
                    hasGiftBox42502 = Convert.ToInt32(await bq.ExecuteScalarAsync()) > 0;
                }
                catch { hasGiftBox42502 = false; }

                // Expand bundle into Item_to_Game rows:
                // - Single items or small counts (<= 10) -> direct item rows (lands right in main 18-slot bag!)
                // - Large stack counts (> 10) -> packed in native GiftBox 42502 (lands in 12-slot box bay!) when available
                var toInsert = new List<(int ItemId, int InItemId, int InItemCnt, bool IsBox, string Label)>();
                foreach (var it in items)
                {
                    var def = await ItemDefinition(it.ItemId, c, tx);
                    int max = Math.Clamp(Convert.ToInt32(def["maxcount"]), 1, 255);
                    string lbl = it.Label ?? ("#" + it.ItemId);

                    if (it.Count == 1)
                    {
                        toInsert.Add((it.ItemId, 0, 0, it.ItemId is >= 42501 and <= 42507, $"{lbl} x1"));
                    }
                    else if (it.Count > 10 && hasGiftBox42502 && max >= 2)
                    {
                        int left = it.Count;
                        while (left > 0)
                        {
                            int chunk = Math.Min(left, max);
                            left -= chunk;
                            toInsert.Add((42502, it.ItemId, chunk, true, $"กล่อง {lbl} x{chunk}"));
                            if (toInsert.Count > 36)
                                throw new ApiError(409, "สินค้านี้มีจำนวนรวมมากเกินขีดจำกัดการส่งขณะเซิร์ฟเวอร์เปิด (สูงสุด 36 รายการ)");
                        }
                    }
                    else
                    {
                        if (toInsert.Count + it.Count > 36)
                            throw new ApiError(409, "สินค้านี้มีจำนวนรวมมากเกินขีดจำกัดการส่งขณะเซิร์ฟเวอร์เปิด (สูงสุด 36 รายการ)");
                        for (int k = 0; k < it.Count; k++)
                        {
                            toInsert.Add((it.ItemId, 0, 0, it.ItemId is >= 42501 and <= 42507, $"{lbl} x1"));
                        }
                    }

                    if (toInsert.Count > 36)
                        throw new ApiError(409, "สินค้านี้มีจำนวนรวมมากเกินขีดจำกัดการส่งขณะเซิร์ฟเวอร์เปิด (สูงสุด 36 รายการ)");
                }
                if (toInsert.Count == 0 || toInsert.Count > 36)
                    throw new ApiError(409, "สินค้านี้มีจำนวนรวมมากเกินขีดจำกัดการส่งขณะเซิร์ฟเวอร์เปิด (สูงสุด 36 รายการ)");

                string summaryOnline = "ออนไลน์ทันที: " + string.Join(", ", toInsert.Select(e => e.Label));
                if (summaryOnline.Length > 390) summaryOnline = summaryOnline[..390] + "...";

                // Mark inbox delivered BEFORE inserting rows into Item_to_Game (same Serializable transaction)
                using (var mark = Cmd(c, $"UPDATE {W}PlayerInbox SET Status='delivered',TargetCharId=@cid,TargetCharName=@cname,DeliverySummary=@sum,DeliveredUtc=GETUTCDATE() WHERE InboxId=@id AND Status='pending'", tx,
                    P("@cid", charPropId, SqlDbType.Int), P("@cname", charName, SqlDbType.NVarChar, 32),
                    P("@sum", summaryOnline, SqlDbType.NVarChar, 400), P("@id", inboxId, SqlDbType.BigInt)))
                {
                    if (await mark.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "รายการนี้ถูกส่งไปแล้ว");
                }

                // Check [NageMember].sys.columns (cross-DB safe; COLUMNPROPERTY returns NULL across databases).
                // Default to true because native dbo.insert_item_to_game omits idx (IDENTITY column).
                bool idxIsIdentity = true;
                try
                {
                    using var idChk = Cmd(c, $"SELECT TOP 1 CONVERT(int, c.is_identity) FROM [{s.MemberDatabase}].sys.columns c WHERE c.object_id = OBJECT_ID(N'{M}Item_to_Game') AND c.name = N'idx'", tx);
                    var idObj = await idChk.ExecuteScalarAsync();
                    if (idObj != null && idObj != DBNull.Value) idxIsIdentity = Convert.ToInt32(idObj) == 1;
                }
                catch { idxIsIdentity = true; }

                int nextManualIdx = 0;
                if (!idxIsIdentity)
                {
                    using var mxq = Cmd(c, $"SELECT ISNULL(MAX(idx), 0) FROM {M}Item_to_Game WITH(TABLOCKX,HOLDLOCK)", tx);
                    nextManualIdx = Convert.ToInt32(await mxq.ExecuteScalarAsync());
                }

                string safeCharName = charName.Length <= 16 ? charName : charName[..16];
                string safeLogin = loginId.Length <= 16 ? loginId : loginId[..16];
                var claimedRows = new List<object>();

                foreach (var entry in toInsert)
                {
                    int newIdx;
                    if (idxIsIdentity)
                    {
                        using var ins = Cmd(c,
                            $"INSERT INTO {M}Item_to_Game(recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                            "VALUES(@rcid,@rname,@rserv,@rlid,@iid,@inid,@incnt,0,'SHOP',@rserv,'SHOP',0); SELECT CONVERT(int, SCOPE_IDENTITY());",
                            tx,
                            P("@rcid", charPropId, SqlDbType.Int),
                            P("@rname", safeCharName, SqlDbType.VarChar, 16),
                            P("@rserv", servGroup, SqlDbType.Int),
                            P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                            P("@iid", entry.ItemId, SqlDbType.Int),
                            P("@inid", entry.InItemId, SqlDbType.Int),
                            P("@incnt", entry.InItemCnt, SqlDbType.Int));
                        var scObj = await ins.ExecuteScalarAsync();
                        if (scObj == null || scObj == DBNull.Value)
                        {
                            using var fb = Cmd(c, $"SELECT ISNULL(MAX(idx), 0) FROM {M}Item_to_Game WHERE recv_charid=@rcid AND recv_serv=@rserv", tx,
                                P("@rcid", charPropId, SqlDbType.Int), P("@rserv", servGroup, SqlDbType.Int));
                            newIdx = Convert.ToInt32(await fb.ExecuteScalarAsync());
                        }
                        else
                        {
                            newIdx = Convert.ToInt32(scObj);
                        }
                    }
                    else
                    {
                        newIdx = ++nextManualIdx;
                        using var ins = Cmd(c,
                            $"INSERT INTO {M}Item_to_Game(idx,recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                            "VALUES(@idx,@rcid,@rname,@rserv,@rlid,@iid,@inid,@incnt,0,'SHOP',@rserv,'SHOP',0)",
                            tx,
                            P("@idx", newIdx, SqlDbType.Int),
                            P("@rcid", charPropId, SqlDbType.Int),
                            P("@rname", safeCharName, SqlDbType.VarChar, 16),
                            P("@rserv", servGroup, SqlDbType.Int),
                            P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                            P("@iid", entry.ItemId, SqlDbType.Int),
                            P("@inid", entry.InItemId, SqlDbType.Int),
                            P("@incnt", entry.InItemCnt, SqlDbType.Int));
                        await ins.ExecuteNonQueryAsync();
                    }

                    claimedRows.Add(new { idx = newIdx, itemId = entry.ItemId, inItemId = entry.InItemId, inItemCnt = entry.InItemCnt, isBox = entry.IsBox });
                }

                await Audit(c, tx, new Actor(0, ("p:" + loginId)[..Math.Min(32, ("p:" + loginId).Length)], "player", clientIp), "inbox.deliver.online", charPropId.ToString(), $"Inbox #{inboxId} (Online): {title}", null, new { inboxId, charPropId, charName, servGroup, count = claimedRows.Count, summary = summaryOnline });
                tx.Commit();
                return new
                {
                    inboxId,
                    charPropId,
                    charName,
                    deliveryMode = "online_instant",
                    servGroup,
                    claimedRows,
                    summary = summaryOnline,
                    message = $"ส่งของให้ {charName} แบบออนไลน์ทันทีแล้ว! (เข้ากระเป๋าในเกมทันที ไม่ต้องออกเกม)"
                };
            }

            // Direct CharInfo.titem_ + proditem path: strictly restricted to !gameRunning
            using (var lk = Cmd(c, "DECLARE @r int;EXEC @r=sys.sp_getapplock @Resource=N'NageWeb.Packed',@LockMode='Exclusive',@LockOwner='Transaction',@LockTimeout=5000;SELECT @r", tx))
            {
                if (Convert.ToInt32(await lk.ExecuteScalarAsync()) < 0) throw new ApiError(409, "ระบบกำลังส่งของให้ผู้เล่นอื่นอยู่ กรุณาลองใหม่อีกครั้ง");
            }
            if (s.GameRunning(bypassCache: true))
                throw new ApiError(409, "เซิร์ฟเวอร์เกมเริ่มทำงานระหว่างส่งของเข้าคลัง จึงยกเลิกรายการ กรุณาลองส่งใหม่");

            var row = await ReadPacked(charPropId, c, tx);
            if (row.Used != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");

            var before = row.Scope("inventory").ToDictionary(x => x.Key, x => x.Value.ToArray());
            var area = PackedCodec.Areas["warehouse"];
            var data = row.Fields[area.column];
            var freeSlots = Enumerable.Range(0, area.slots).Where(i => PackedCodec.Word(data, i * 60) == 0).ToList();

            // Pre-validate all item definitions and total slot requirement before mutating anything
            var planned = new List<(BundleItem Item, int Max, int Dur, int Stacks)>();
            int totalStacks = 0;
            foreach (var it in items)
            {
                var def = await ItemDefinition(it.ItemId, c, tx);
                int max = Convert.ToInt32(def["maxcount"]);
                int dur = Convert.ToInt32(def["durability"]);
                int stacks = (it.Count + max - 1) / max;
                totalStacks += stacks;
                planned.Add((it, max, dur, stacks));
            }
            if (freeSlots.Count < totalStacks)
                throw new ApiError(409, $"ช่องว่างในคลังส่วนตัว (Warehouse) ไม่พอ ต้องการ {totalStacks} ช่อง แต่เหลือ {freeSlots.Count} ช่อง");

            // Scan CharInfo used serials ONCE per delivery request (not once per item)
            var neededItemIds = planned.Select(p => p.Item.ItemId).Distinct().ToHashSet();
            var maxUsedByItem = new Dictionary<int, int>();
            if (neededItemIds.Count > 0)
            {
                using var all = Cmd(c, $"SELECT hitem_,eitem_,iitem_,titem_ FROM {G}CharInfo WITH(HOLDLOCK)", tx);
                using var reader = await all.ExecuteReaderAsync();
                while (await reader.ReadAsync())
                {
                    for (int n = 0; n < 4; n++)
                    {
                        if (reader[n] is byte[] b)
                        {
                            foreach (uint v in PackedCodec.Serials([b]))
                            {
                                int itemKey = (int)(v / 30000);
                                if (neededItemIds.Contains(itemKey) && v > itemKey * 30000L && v < itemKey * 30000L + 30000)
                                {
                                    int iv = (int)v;
                                    if (!maxUsedByItem.TryGetValue(itemKey, out int cur) || iv > cur)
                                        maxUsedByItem[itemKey] = iv;
                                }
                            }
                        }
                    }
                }
            }

            // Allocate unique serials per item using the exact same proditem table as native AddProdItemID
            int slotCursor = 0;
            var deliveredParts = new List<string>();
            foreach (var p in planned)
            {
                using var lockq = Cmd(c, $"SELECT ISNULL(MAX(prodid),@min) FROM {G}proditem WITH(TABLOCKX,HOLDLOCK) WHERE prodid>@min AND prodid<@max", tx,
                    P("@min", p.Item.ItemId * 30000, SqlDbType.Int), P("@max", p.Item.ItemId * 30000 + 30000, SqlDbType.Int));
                int serial = Convert.ToInt32(await lockq.ExecuteScalarAsync());
                if (maxUsedByItem.TryGetValue(p.Item.ItemId, out int charMax))
                    serial = Math.Max(serial, charMax);
                using (var map = Cmd(c, $"SELECT prodID FROM {G}mapitem WHERE prodID>@min AND prodID<@max", tx,
                    P("@min", p.Item.ItemId * 30000, SqlDbType.Int), P("@max", p.Item.ItemId * 30000 + 30000, SqlDbType.Int)))
                {
                    foreach (var m in await Rows(map)) serial = Math.Max(serial, Convert.ToInt32(m["prodID"]));
                }
                if ((long)serial + p.Stacks >= p.Item.ItemId * 30000L + 30000)
                    throw new ApiError(409, $"ช่วง serial ของไอเทม {p.Item.ItemId} เต็ม");

                int left = p.Item.Count;
                for (int sIdx = 0; sIdx < p.Stacks; sIdx++)
                {
                    int targetSlot = freeSlots[slotCursor++];
                    int count = Math.Min(left, p.Max);
                    left -= count;
                    serial++;
                    using var ins = Cmd(c, $"INSERT {G}proditem(itemid,prodid,ownerid,dura,gettime) VALUES(@iid,@serial,@cid,@dur,GETDATE())", tx,
                        P("@iid", p.Item.ItemId, SqlDbType.Int), P("@serial", serial, SqlDbType.Int),
                        P("@cid", charPropId, SqlDbType.Int), P("@dur", p.Dur, SqlDbType.Int));
                    await ins.ExecuteNonQueryAsync();
                    PackedCodec.Item(p.Item.ItemId, serial, count, p.Max, p.Dur).CopyTo(data, targetSlot * 60);
                    deliveredParts.Add($"{p.Item.Label ?? ("#" + p.Item.ItemId)} x{count} (ช่อง {targetSlot + 1})");
                }
            }

            // Write updated warehouse binary + PackedBackups snapshot (without blocking when GameRunning because offline guard passed)
            var after = row.Scope("inventory");
            using (var upd = Cmd(c, $"UPDATE {G}CharInfo SET [titem_]=@v WHERE charPropID=@cid", tx,
                P("@v", after["titem_"], SqlDbType.Binary, after["titem_"].Length), P("@cid", charPropId, SqlDbType.Int)))
            {
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "อัปเดตคลังตัวละครไม่สำเร็จ");
            }
            string backupId = Guid.NewGuid().ToString("N");
            string summary = string.Join(", ", deliveredParts);
            if (summary.Length > 390) summary = summary[..390] + "...";
            using (var bk = Cmd(c, $"INSERT {W}PackedBackups(BackupId,CharId,Scope,Actor,Reason,BeforeJson,AfterHash,RestoredFrom,CreatedUtc) VALUES(@b,@cid,'inventory',@actor,@reason,@json,@hash,NULL,GETUTCDATE())", tx,
                P("@b", backupId, SqlDbType.VarChar, 32), P("@cid", charPropId, SqlDbType.Int),
                P("@actor", ("p:" + loginId)[..Math.Min(32, ("p:" + loginId).Length)], SqlDbType.VarChar, 32),
                P("@reason", ($"WebMall/Promo Inbox #{inboxId}: {title}")[..Math.Min(250, ($"WebMall/Promo Inbox #{inboxId}: {title}").Length)], SqlDbType.NVarChar, 250),
                P("@json", PackedCodec.Snapshot(before), SqlDbType.NVarChar, -1), P("@hash", PackedCodec.Hash(after), SqlDbType.VarChar, 64)))
            {
                await bk.ExecuteNonQueryAsync();
            }

            using (var mark = Cmd(c, $"UPDATE {W}PlayerInbox SET Status='delivered',TargetCharId=@cid,TargetCharName=@cname,DeliverySummary=@sum,DeliveredUtc=GETUTCDATE() WHERE InboxId=@id AND Status='pending'", tx,
                P("@cid", charPropId, SqlDbType.Int), P("@cname", row.Name, SqlDbType.NVarChar, 32),
                P("@sum", summary, SqlDbType.NVarChar, 400), P("@id", inboxId, SqlDbType.BigInt)))
            {
                if (await mark.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "รายการนี้ถูกส่งไปแล้ว");
            }

            await Audit(c, tx, new Actor(0, ("p:" + loginId)[..Math.Min(32, ("p:" + loginId).Length)], "player", clientIp), "inbox.deliver", charPropId.ToString(), $"Inbox #{inboxId}: {title}", null, new { inboxId, charPropId, charName = row.Name, summary, backupId });
            if (s.GameRunning(bypassCache: true))
                throw new ApiError(409, "เซิร์ฟเวอร์เกมเริ่มทำงานระหว่างส่งของเข้าคลัง จึงยกเลิกรายการ กรุณาลองส่งใหม่");
            tx.Commit();
            return new { inboxId, charPropId, charName = row.Name, deliveryMode = "warehouse_offline", summary, message = $"ส่งของเข้าคลังส่วนตัว (Warehouse) ของ {row.Name} เรียบร้อยแล้ว! เข้าเกมไปรับที่ NPC คลังได้เลย" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> GetAdminShopOverview(bool isOwner = true)
    {
        var settings = await GetShopSettings(includeSecret: false);
        if (!isOwner) settings.Remove("SlipVerifyEndpoint");
        var topups = await Query($"SELECT TOP 100 OrderId,MemberPropId,LoginId,AmountBaht,PointsAwarded,Channel,TransferRef,SlipFileName,Status,Note,ReviewedBy,ReviewedUtc,CreatedUtc FROM {W}TopupOrders ORDER BY CASE WHEN Status='pending' THEN 0 ELSE 1 END, CreatedUtc DESC");
        var mall = await Query($"SELECT MallId,Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,SoldCount,Enabled,SortOrder FROM {W}MallItems ORDER BY SortOrder,MallId");
        foreach (var m in mall) { m["CurrencyType"] = (m["CurrencyType"]?.ToString() ?? "points").Trim().ToLowerInvariant(); m["items"] = ParseAndValidateBundle(m["ItemsJson"]?.ToString() ?? "[]"); m.Remove("ItemsJson"); }
        var tiers = await Query($"SELECT TierId,SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder FROM {W}TopupTiers ORDER BY ThresholdBaht,SortOrder,TierId");
        foreach (var t in tiers) { t["items"] = ParseAndValidateBundle(t["ItemsJson"]?.ToString() ?? "[]"); t.Remove("ItemsJson"); }
        var wallets = await Query($"SELECT TOP 50 MemberPropId,LoginId,PointsBalance,OnlinePoints,TotalTopupBaht,SeasonTopupBaht,UpdatedUtc FROM {W}PlayerWallets ORDER BY TotalTopupBaht DESC, PointsBalance DESC");
        var tmwSessions = await Query($"SELECT TOP 50 IdPay,MemberPropId,LoginId,AmountBaht,AmountExact,PointsPreview,Channel,Status,OrderId,CreatedUtc,ConfirmedUtc FROM {W}TmwPaySessions ORDER BY CreatedUtc DESC");
        var redeemCodes = await Query($"SELECT CodeId,Code,Title,BonusPoints,BonusOnlinePoints,ItemsJson,MaxUses,UsedCount,ExpiresUtc,Enabled,CreatedUtc FROM {W}RedeemCodes ORDER BY CodeId DESC");
        foreach (var rc in redeemCodes) { rc["items"] = TryParseBundle(rc["ItemsJson"]?.ToString()); rc.Remove("ItemsJson"); }
        var levelRewards = await Query($"SELECT RewardId,RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder FROM {W}LevelRewards ORDER BY RequiredLevel,SortOrder,RewardId");
        foreach (var lr in levelRewards) { lr["items"] = TryParseBundle(lr["ItemsJson"]?.ToString()); lr.Remove("ItemsJson"); }
        var bosses = await Query($"SELECT BossId,BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder FROM {W}BossSchedules ORDER BY SortOrder,BossId");
        var stats = (await Query($"SELECT (SELECT COUNT(*) FROM {W}TopupOrders WHERE Status='pending') AS pendingOrders, ISNULL((SELECT SUM(AmountBaht) FROM {W}TopupOrders WHERE Status='approved'),0) AS approvedBaht, (SELECT COUNT(*) FROM {W}PlayerInbox WHERE Status='pending') AS pendingInbox, (SELECT COUNT(*) FROM {W}PlayerWallets) AS walletsCount"))[0];
        return new { settings, stats, topups, mall, tiers, wallets, tmwSessions, redeemCodes, levelRewards, bosses };
    }

    public async Task<int> SaveMallItem(MallItemUpsert r, Actor actor)
    {
        Reason(r.Reason);
        if (r.Category is not ("fashion_set" or "fashion_head" or "vehicle" or "utility" or "rare" or "online_shop")) throw new ApiError(400, "หมวดสินค้าไม่ถูกต้อง");
        string currency = (r.CurrencyType ?? "points").Trim().ToLowerInvariant();
        if (r.Category == "online_shop" && string.IsNullOrWhiteSpace(r.CurrencyType)) currency = "online";
        if (currency is not ("points" or "online")) throw new ApiError(400, "สกุลเงินสินค้าไม่ถูกต้อง (points หรือ online)");
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อสินค้าต้องยาว 1–100 ตัวอักษร");
        if (r.PricePoints is < 1 or > 10000000) throw new ApiError(400, "ราคาพอยต์ไม่ถูกต้อง");
        ValidateBundleList(r.Items);
        string itemsJson = JsonSerializer.Serialize(r.Items);

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in r.Items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.MallId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}MallItems(Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,Enabled,SortOrder,CreatedUtc) VALUES(@cat,@cur,@title,@desc,@badge,@price,@json,@stock,@en,@sort,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@cat", r.Category, SqlDbType.VarChar, 32), P("@cur", currency, SqlDbType.VarChar, 16), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", (r.Description ?? "").Trim()[..Math.Min(300, (r.Description ?? "").Trim().Length)], SqlDbType.NVarChar, 300),
                    P("@badge", (r.Badge ?? "").Trim()[..Math.Min(32, (r.Badge ?? "").Trim().Length)], SqlDbType.NVarChar, 32),
                    P("@price", r.PricePoints, SqlDbType.Int), P("@json", itemsJson, SqlDbType.NVarChar, -1),
                    P("@stock", r.StockLimit, SqlDbType.Int), P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.MallId.Value;
                using var upd = Cmd(c, $"UPDATE {W}MallItems SET Category=@cat,CurrencyType=@cur,Title=@title,Description=@desc,Badge=@badge,PricePoints=@price,ItemsJson=@json,StockLimit=@stock,Enabled=@en,SortOrder=@sort WHERE MallId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@cat", r.Category, SqlDbType.VarChar, 32), P("@cur", currency, SqlDbType.VarChar, 16), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", (r.Description ?? "").Trim()[..Math.Min(300, (r.Description ?? "").Trim().Length)], SqlDbType.NVarChar, 300),
                    P("@badge", (r.Badge ?? "").Trim()[..Math.Min(32, (r.Badge ?? "").Trim().Length)], SqlDbType.NVarChar, 32),
                    P("@price", r.PricePoints, SqlDbType.Int), P("@json", itemsJson, SqlDbType.NVarChar, -1),
                    P("@stock", r.StockLimit, SqlDbType.Int), P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบสินค้านี้");
            }
            await Audit(c, tx, actor, r.MallId == null ? "mall.create" : "mall.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteMallItem(int mallId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}MallItems WHERE MallId=@id", tx, P("@id", mallId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบสินค้านี้");
            await Audit(c, tx, actor, "mall.delete", mallId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<int> SaveTopupTier(TopupTierUpsert r, Actor actor)
    {
        Reason(r.Reason);
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อขั้นโปรโมชั่นต้องยาว 1–100 ตัวอักษร");
        if (r.ThresholdBaht is < 1 or > 10000000) throw new ApiError(400, "ยอดสะสมขั้นต่ำไม่ถูกต้อง");
        if (r.BonusPoints is < 0 or > 10000000) throw new ApiError(400, "โบนัสพอยต์ไม่ถูกต้อง");
        ValidateBundleList(r.Items);
        string itemsJson = JsonSerializer.Serialize(r.Items);

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in r.Items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.TierId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}TopupTiers(SeasonName,Title,Description,ThresholdBaht,BonusPoints,ItemsJson,Enabled,SortOrder,CreatedUtc) VALUES(@season,@title,@desc,@th,@bonus,@json,@en,@sort,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@season", (r.SeasonName ?? "").Trim()[..Math.Min(100, (r.SeasonName ?? "").Trim().Length)], SqlDbType.NVarChar, 100),
                    P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", (r.Description ?? "").Trim()[..Math.Min(300, (r.Description ?? "").Trim().Length)], SqlDbType.NVarChar, 300),
                    P("@th", r.ThresholdBaht, SqlDbType.Int), P("@bonus", r.BonusPoints, SqlDbType.Int),
                    P("@json", itemsJson, SqlDbType.NVarChar, -1), P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.TierId.Value;
                using var upd = Cmd(c, $"UPDATE {W}TopupTiers SET SeasonName=@season,Title=@title,Description=@desc,ThresholdBaht=@th,BonusPoints=@bonus,ItemsJson=@json,Enabled=@en,SortOrder=@sort WHERE TierId=@id", tx,
                    P("@id", id, SqlDbType.Int),
                    P("@season", (r.SeasonName ?? "").Trim()[..Math.Min(100, (r.SeasonName ?? "").Trim().Length)], SqlDbType.NVarChar, 100),
                    P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", (r.Description ?? "").Trim()[..Math.Min(300, (r.Description ?? "").Trim().Length)], SqlDbType.NVarChar, 300),
                    P("@th", r.ThresholdBaht, SqlDbType.Int), P("@bonus", r.BonusPoints, SqlDbType.Int),
                    P("@json", itemsJson, SqlDbType.NVarChar, -1), P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบขั้นโปรโมชั่นนี้");
            }
            await Audit(c, tx, actor, r.TierId == null ? "tier.create" : "tier.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteTopupTier(int tierId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}TopupTiers WHERE TierId=@id", tx, P("@id", tierId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบขั้นโปรโมชั่นนี้");
            await Audit(c, tx, actor, "tier.delete", tierId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    static List<BundleItem> TryParseBundle(string? json)
    {
        if (string.IsNullOrWhiteSpace(json)) return [];
        try { return JsonSerializer.Deserialize<List<BundleItem>>(json, ShopJsonOpts) ?? []; }
        catch { return []; }
    }

    async Task<int> CreditOnlinePointsInternal(SqlConnection c, SqlTransaction tx, int memberPropId, string loginId, int deltaOnlinePoints, string kind, string refId, string note)
    {
        await EnsureWallet(c, tx, memberPropId, loginId);
        using var wq = Cmd(c, $"SELECT OnlinePoints FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
        int current = Convert.ToInt32(await wq.ExecuteScalarAsync() ?? 0);
        long next = (long)current + deltaOnlinePoints;
        if (next < 0 || next > int.MaxValue) throw new ApiError(409, "แต้มออนไลน์ไม่เพียงพอหรือเกินขอบเขต");
        int balance = (int)next;
        using (var uq = Cmd(c, $"UPDATE {W}PlayerWallets SET OnlinePoints=@bal,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
            P("@bal", balance, SqlDbType.Int), P("@id", memberPropId, SqlDbType.Int)))
        {
            await uq.ExecuteNonQueryAsync();
        }
        using (var lq = Cmd(c, $"INSERT {W}PointLedger(MemberPropId,LoginId,DeltaPoints,BalanceAfter,Kind,RefId,Note,CreatedUtc) VALUES(@mid,@lid,@delta,@bal,@kind,@ref,@note,GETUTCDATE())", tx,
            P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
            P("@delta", deltaOnlinePoints, SqlDbType.Int), P("@bal", balance, SqlDbType.Int),
            P("@kind", kind, SqlDbType.VarChar, 32), P("@ref", refId, SqlDbType.VarChar, 64),
            P("@note", note[..Math.Min(250, note.Length)], SqlDbType.NVarChar, 250)))
        {
            await lq.ExecuteNonQueryAsync();
        }
        return balance;
    }

    public async Task<object> ProcessOnlinePulse(int memberPropId, string loginId)
    {
        using var c = await Open();
        using var sq = Cmd(c, $"SELECT TOP 1 OnlinePointsPerPulse, OnlinePulseMinutes FROM {W}ShopSettings WHERE Id=1");
        var sRows = await Rows(sq);
        int perPulse = sRows.Count == 1 ? Math.Clamp(Convert.ToInt32(sRows[0]["OnlinePointsPerPulse"] ?? 5), 1, 1000) : 5;
        int pulseMin = sRows.Count == 1 ? Math.Clamp(Convert.ToInt32(sRows[0]["OnlinePulseMinutes"] ?? 15), 1, 240) : 15;
        int fullWaitSec = pulseMin * 60;

        using var oq = Cmd(c, $"SELECT COUNT(*) FROM {M}LoginTable WHERE propid=@id", null, P("@id", memberPropId, SqlDbType.Int));
        bool isOnline = Convert.ToInt32(await oq.ExecuteScalarAsync()) > 0;

        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var wq = Cmd(c, $"SELECT OnlinePoints, LastOnlineRewardUtc FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
            var wRow = (await Rows(wq))[0];
            int currentOp = Convert.ToInt32(wRow["OnlinePoints"] ?? 0);
            DateTime? lastUtc = wRow["LastOnlineRewardUtc"] as DateTime?;

            if (!isOnline)
            {
                tx.Commit();
                return new { awarded = false, online = false, gained = 0, onlinePoints = currentOp, nextPulseSec = fullWaitSec };
            }

            if (lastUtc.HasValue)
            {
                var elapsed = DateTime.UtcNow - DateTime.SpecifyKind(lastUtc.Value, DateTimeKind.Utc);
                double needSec = fullWaitSec - 5.0; // 5s clock grace
                if (elapsed.TotalSeconds < needSec)
                {
                    tx.Commit();
                    int rem = Math.Max(15, (int)Math.Ceiling(fullWaitSec - elapsed.TotalSeconds));
                    return new { awarded = false, online = true, gained = 0, onlinePoints = currentOp, nextPulseSec = rem };
                }
            }

            int newBal = await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, perPulse, "online_pulse", $"OP-{DateTime.UtcNow:yyyyMMddHHmm}", $"โบนัสออนไลน์ครบ {pulseMin} นาที (+{perPulse} OP)");
            using (var ts = Cmd(c, $"UPDATE {W}PlayerWallets SET LastOnlineRewardUtc=GETUTCDATE(),UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int)))
            {
                await ts.ExecuteNonQueryAsync();
            }
            tx.Commit();
            return new { awarded = true, online = true, gained = perPulse, onlinePoints = newBal, nextPulseSec = fullWaitSec, message = $"ได้รับ +{perPulse} แต้มออนไลน์! (คงเหลือ {newBal:N0} OP)" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> ClaimDailyCheckin(int memberPropId, string loginId)
    {
        var thaiToday = DateTime.UtcNow.AddHours(7).Date;
        var thaiYesterday = thaiToday.AddDays(-1);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var sq = Cmd(c, $"SELECT TOP 1 DailyCheckinOnlinePoints FROM {W}ShopSettings WHERE Id=1", tx);
            int rewardOp = Math.Max(0, Convert.ToInt32(await sq.ExecuteScalarAsync() ?? 20));

            using var wq = Cmd(c, $"SELECT OnlinePoints, LastDailyCheckinDate, DailyCheckinStreak FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
            var wr = (await Rows(wq))[0];
            DateTime? lastDate = wr["LastDailyCheckinDate"] as DateTime?;
            int prevStreak = Convert.ToInt32(wr["DailyCheckinStreak"] ?? 0);
            if (lastDate.HasValue && lastDate.Value.Date == thaiToday)
                throw new ApiError(409, "วันนี้คุณเช็คอินรับรางวัลไปแล้ว กรุณากลับมารับใหม่พรุ่งนี้");

            int nextStreak = (lastDate.HasValue && lastDate.Value.Date == thaiYesterday) ? prevStreak + 1 : 1;
            int newBal = rewardOp > 0
                ? await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, rewardOp, "daily_checkin", $"CHK-{thaiToday:yyyyMMdd}", $"เช็คอินรายวัน (ต่อเนื่อง {nextStreak} วัน)")
                : Convert.ToInt32(wr["OnlinePoints"] ?? 0);

            using (var upd = Cmd(c, $"UPDATE {W}PlayerWallets SET LastDailyCheckinDate=@dt, DailyCheckinStreak=@st, UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
                P("@dt", thaiToday, SqlDbType.Date), P("@st", nextStreak, SqlDbType.Int), P("@id", memberPropId, SqlDbType.Int)))
            {
                await upd.ExecuteNonQueryAsync();
            }
            tx.Commit();
            return new { streak = nextStreak, gainedOnlinePoints = rewardOp, onlinePoints = newBal, checkedInToday = true, message = $"เช็คอินวันที่ {nextStreak} สำเร็จ! รับ +{rewardOp} แต้มออนไลน์" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> RedeemCode(int memberPropId, string loginId, string? rawCode)
    {
        string code = (rawCode ?? "").Trim().ToUpperInvariant();
        if (!Regex.IsMatch(code, @"\A[A-Z0-9_-]{3,32}\z"))
            throw new ApiError(400, "รูปแบบโค้ดไม่ถูกต้อง (ใช้ตัวอักษร A-Z, 0-9, _ หรือ - ความยาว 3–32 ตัว)");

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var cq = Cmd(c, $"SELECT CodeId, Code, Title, BonusPoints, BonusOnlinePoints, ItemsJson, MaxUses, UsedCount, ExpiresUtc, Enabled FROM {W}RedeemCodes WITH(UPDLOCK,HOLDLOCK) WHERE Code=@code", tx, P("@code", code, SqlDbType.VarChar, 32));
            var rows = await Rows(cq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบโค้ดนี้ในระบบ");
            var cr = rows[0];
            if (!Convert.ToBoolean(cr["Enabled"])) throw new ApiError(409, "โค้ดนี้ถูกปิดใช้งานแล้ว");
            int codeId = Convert.ToInt32(cr["CodeId"]);
            string title = cr["Title"]?.ToString() ?? code;
            int bonusPts = Convert.ToInt32(cr["BonusPoints"] ?? 0);
            int bonusOp = Convert.ToInt32(cr["BonusOnlinePoints"] ?? 0);
            int? maxUses = cr["MaxUses"] == null ? null : Convert.ToInt32(cr["MaxUses"]);
            int usedCount = Convert.ToInt32(cr["UsedCount"] ?? 0);
            DateTime? expiresUtc = cr["ExpiresUtc"] as DateTime?;
            if (expiresUtc.HasValue && DateTime.SpecifyKind(expiresUtc.Value, DateTimeKind.Utc) <= DateTime.UtcNow)
                throw new ApiError(409, "โค้ดนี้หมดอายุแล้ว");
            if (maxUses.HasValue && usedCount >= maxUses.Value)
                throw new ApiError(409, "โค้ดนี้ถูกใช้ครบจำนวนสิทธิ์แล้ว");

            using var chk = Cmd(c, $"SELECT COUNT(*) FROM {W}RedeemCodeClaims WITH(UPDLOCK,HOLDLOCK) WHERE CodeId=@cid AND MemberPropId=@mid", tx,
                P("@cid", codeId, SqlDbType.Int), P("@mid", memberPropId, SqlDbType.Int));
            if (Convert.ToInt32(await chk.ExecuteScalarAsync()) > 0)
                throw new ApiError(409, "บัญชีนี้เคยใช้โค้ดนี้ไปแล้ว");

            var bundle = TryParseBundle(cr["ItemsJson"]?.ToString());
            if (bundle.Count > 0) ValidateBundleList(bundle);

            using (var insClaim = Cmd(c, $"INSERT {W}RedeemCodeClaims(CodeId,MemberPropId,LoginId,ClaimedUtc) VALUES(@cid,@mid,@lid,GETUTCDATE())", tx,
                P("@cid", codeId, SqlDbType.Int), P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16)))
            {
                await insClaim.ExecuteNonQueryAsync();
            }
            using (var inc = Cmd(c, $"UPDATE {W}RedeemCodes SET UsedCount=UsedCount+1 WHERE CodeId=@cid", tx, P("@cid", codeId, SqlDbType.Int)))
            {
                await inc.ExecuteNonQueryAsync();
            }

            if (bonusPts > 0)
                await CreditWalletInternal(c, tx, memberPropId, loginId, bonusPts, 0, "redeem", $"CODE-{code}", $"แลกโค้ด {code}: {title}");
            if (bonusOp > 0)
                await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, bonusOp, "redeem_op", $"CODE-{code}", $"แลกโค้ด {code}: {title}");

            long? inboxId = null;
            if (bundle.Count > 0)
            {
                using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'redeem',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                    P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", $"CODE-{code}", SqlDbType.VarChar, 64), P("@title", $"[โค้ด {code}] {title}"[..Math.Min(120, $"[โค้ด {code}] {title}".Length)], SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            }

            using var wq = Cmd(c, $"SELECT PointsBalance, OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var wr = (await Rows(wq))[0];
            tx.Commit();
            var parts = new List<string>();
            if (bonusPts > 0) parts.Add($"+{bonusPts:N0} พอยต์");
            if (bonusOp > 0) parts.Add($"+{bonusOp:N0} แต้มออนไลน์");
            if (bundle.Count > 0) parts.Add($"ไอเทม {bundle.Count} รายการเข้ากล่องของขวัญ");
            return new
            {
                code,
                title,
                bonusPoints = bonusPts,
                bonusOnlinePoints = bonusOp,
                itemCount = bundle.Count,
                inboxId,
                pointsBalance = Convert.ToInt32(wr["PointsBalance"] ?? 0),
                onlinePoints = Convert.ToInt32(wr["OnlinePoints"] ?? 0),
                message = $"ใช้โค้ด {code} สำเร็จ! ได้รับ " + (parts.Count > 0 ? string.Join(" • ", parts) : title)
            };
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, "บัญชีนี้เคยใช้โค้ดนี้ไปแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task<List<object>> GetLevelRewardsForMemberInternal(SqlConnection c, int memberPropId, int maxCharLv)
    {
        using var lq = Cmd(c, $"SELECT RewardId,RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,SortOrder FROM {W}LevelRewards WHERE Enabled=1 ORDER BY RequiredLevel,SortOrder,RewardId");
        var rows = await Rows(lq);
        using var clq = Cmd(c, $"SELECT RewardId FROM {W}LevelRewardClaims WHERE MemberPropId=@mid", null, P("@mid", memberPropId, SqlDbType.Int));
        var claimedIds = (await Rows(clq)).Select(x => Convert.ToInt32(x["RewardId"])).ToHashSet();

        return rows.Select(r =>
        {
            int rid = Convert.ToInt32(r["RewardId"]);
            int reqLv = Convert.ToInt32(r["RequiredLevel"]);
            bool claimed = claimedIds.Contains(rid);
            var bundle = TryParseBundle(r["ItemsJson"]?.ToString());
            return (object)new
            {
                rewardId = rid,
                requiredLevel = reqLv,
                title = r["Title"]?.ToString() ?? "",
                description = r["Description"]?.ToString() ?? "",
                bonusPoints = Convert.ToInt32(r["BonusPoints"] ?? 0),
                bonusOnlinePoints = Convert.ToInt32(r["BonusOnlinePoints"] ?? 0),
                claimed,
                eligible = !claimed && maxCharLv >= reqLv,
                primaryItemId = bundle.Count > 0 ? bundle[0].ItemId : 0,
                items = bundle.Select(b => new { itemId = b.ItemId, count = b.Count, label = b.Label ?? "" })
            };
        }).ToList();
    }

    public async Task<object> ClaimLevelReward(int memberPropId, string loginId, int rewardId, int charPropId)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var rq = Cmd(c, $"SELECT RewardId,RequiredLevel,Title,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled FROM {W}LevelRewards WITH(HOLDLOCK) WHERE RewardId=@id", tx, P("@id", rewardId, SqlDbType.Int));
            var rRows = await Rows(rq);
            if (rRows.Count != 1 || !Convert.ToBoolean(rRows[0]["Enabled"])) throw new ApiError(404, "ไม่พบรางวัลเลเวลนี้หรือปิดใช้งานแล้ว");
            var rr = rRows[0];
            int reqLv = Convert.ToInt32(rr["RequiredLevel"]);
            string title = rr["Title"]?.ToString() ?? $"Lv {reqLv}";
            int bonusPts = Convert.ToInt32(rr["BonusPoints"] ?? 0);
            int bonusOp = Convert.ToInt32(rr["BonusOnlinePoints"] ?? 0);
            var bundle = TryParseBundle(rr["ItemsJson"]?.ToString());

            using var cq = Cmd(c, $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName, c.Lv FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.charPropID=@cid AND c.used=1", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
            var cRows = await Rows(cq);
            if (cRows.Count != 1) throw new ApiError(403, "ไม่พบตัวละครนี้ในบัญชีของคุณ");
            int charLv = Convert.ToInt32(cRows[0]["Lv"] ?? 0);
            string charName = (cRows[0]["charName"]?.ToString() ?? "").Trim();
            if (charLv < reqLv) throw new ApiError(409, $"ตัวละคร {charName} (Lv.{charLv}) ยังไม่ถึงเลเวล {reqLv}");

            using var chk = Cmd(c, $"SELECT COUNT(*) FROM {W}LevelRewardClaims WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid AND RewardId=@rid", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@rid", rewardId, SqlDbType.Int));
            if (Convert.ToInt32(await chk.ExecuteScalarAsync()) > 0) throw new ApiError(409, "คุณรับรางวัลเลเวลนี้ไปแล้ว");

            using (var ins = Cmd(c, $"INSERT {W}LevelRewardClaims(MemberPropId,LoginId,RewardId,CharPropId,CharName,ClaimedUtc) VALUES(@mid,@lid,@rid,@cid,@cname,GETUTCDATE())", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@rid", rewardId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int), P("@cname", charName, SqlDbType.NVarChar, 32)))
            {
                await ins.ExecuteNonQueryAsync();
            }

            if (bonusPts > 0)
                await CreditWalletInternal(c, tx, memberPropId, loginId, bonusPts, 0, "level_reward", $"LV-{reqLv}", $"รางวัลบรรลุ Lv.{reqLv}: {title}");
            if (bonusOp > 0)
                await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, bonusOp, "level_reward_op", $"LV-{reqLv}", $"รางวัลบรรลุ Lv.{reqLv}: {title}");

            long? inboxId = null;
            if (bundle.Count > 0)
            {
                using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'level_reward',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                    P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", $"LV-{reqLv}", SqlDbType.VarChar, 64), P("@title", title[..Math.Min(120, title.Length)], SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            }
            tx.Commit();
            return new { rewardId, inboxId, bonusPoints = bonusPts, bonusOnlinePoints = bonusOp, message = $"รับรางวัล {title} เข้ากล่องของขวัญเรียบร้อยแล้ว!" };
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, "คุณรับรางวัลเลเวลนี้ไปแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<List<object>> GetPublicBossSchedules()
    {
        using var c = await Open();
        return await GetPublicBossSchedulesInternal(c);
    }

    async Task<List<object>> GetPublicBossSchedulesInternal(SqlConnection c)
    {
        var rows = await Rows(Cmd(c, $"SELECT BossId,BossName,MapName,SpawnTimesCsv,Note,SortOrder FROM {W}BossSchedules WHERE Enabled=1 ORDER BY SortOrder,BossId"));
        var nowThai = DateTime.UtcNow.AddHours(7);
        var result = new List<object>(rows.Count);
        foreach (var r in rows)
        {
            string csv = (r["SpawnTimesCsv"]?.ToString() ?? "").Trim();
            string nextSpawn = "-";
            int secondsUntil = -1;
            foreach (var rawTok in csv.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                if (!TimeSpan.TryParseExact(rawTok, @"hh\:mm", CultureInfo.InvariantCulture, out var ts))
                    if (!TimeSpan.TryParseExact(rawTok, @"h\:mm", CultureInfo.InvariantCulture, out ts))
                        continue;
                var candidate = nowThai.Date.Add(ts);
                if (candidate <= nowThai) candidate = candidate.AddDays(1);
                int diff = (int)Math.Ceiling((candidate - nowThai).TotalSeconds);
                if (secondsUntil < 0 || diff < secondsUntil)
                {
                    secondsUntil = diff;
                    nextSpawn = $"{ts.Hours:D2}:{ts.Minutes:D2}";
                }
            }
            result.Add(new
            {
                bossId = Convert.ToInt32(r["BossId"]),
                bossName = r["BossName"]?.ToString() ?? "",
                mapName = r["MapName"]?.ToString() ?? "",
                spawnTimesCsv = csv,
                note = r["Note"]?.ToString() ?? "",
                nextSpawnThai = nextSpawn,
                secondsUntilNext = secondsUntil
            });
        }
        return result;
    }

    public async Task<int> SaveRedeemCode(RedeemCodeUpsert r, Actor actor)
    {
        Reason(r.Reason);
        string code = (r.Code ?? "").Trim().ToUpperInvariant();
        if (!Regex.IsMatch(code, @"\A[A-Z0-9_-]{3,32}\z")) throw new ApiError(400, "โค้ดต้องเป็น A-Z, 0-9, _ หรือ - ยาว 3–32 ตัว");
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อโค้ดต้องยาว 1–100 ตัวอักษร");
        if (r.BonusPoints is < 0 or > 10000000 || r.BonusOnlinePoints is < 0 or > 10000000) throw new ApiError(400, "จำนวนพอยต์โบนัสไม่ถูกต้อง");
        if (r.MaxUses.HasValue && r.MaxUses.Value is < 1 or > 1000000) throw new ApiError(400, "จำนวนสิทธิ์สูงสุดไม่ถูกต้อง");
        var items = r.Items ?? [];
        if (items.Count > 0) ValidateBundleList(items);
        if (items.Count == 0 && r.BonusPoints == 0 && r.BonusOnlinePoints == 0)
            throw new ApiError(400, "ต้องกำหนดอย่างน้อยหนึ่งรางวัล (พอยต์ แต้มออนไลน์ หรือไอเทม)");

        string json = JsonSerializer.Serialize(items);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.CodeId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}RedeemCodes(Code,Title,BonusPoints,BonusOnlinePoints,ItemsJson,MaxUses,ExpiresUtc,Enabled,CreatedUtc) VALUES(@code,@title,@bp,@bo,@json,@max,@exp,@en,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@code", code, SqlDbType.VarChar, 32), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@bp", r.BonusPoints, SqlDbType.Int), P("@bo", r.BonusOnlinePoints, SqlDbType.Int),
                    P("@json", json, SqlDbType.NVarChar, -1), P("@max", r.MaxUses, SqlDbType.Int),
                    P("@exp", r.ExpiresUtc, SqlDbType.DateTime), P("@en", r.Enabled, SqlDbType.Bit));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.CodeId.Value;
                using var upd = Cmd(c, $"UPDATE {W}RedeemCodes SET Code=@code,Title=@title,BonusPoints=@bp,BonusOnlinePoints=@bo,ItemsJson=@json,MaxUses=@max,ExpiresUtc=@exp,Enabled=@en WHERE CodeId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@code", code, SqlDbType.VarChar, 32), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@bp", r.BonusPoints, SqlDbType.Int), P("@bo", r.BonusOnlinePoints, SqlDbType.Int),
                    P("@json", json, SqlDbType.NVarChar, -1), P("@max", r.MaxUses, SqlDbType.Int),
                    P("@exp", r.ExpiresUtc, SqlDbType.DateTime), P("@en", r.Enabled, SqlDbType.Bit));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบโค้ดนี้");
            }
            await Audit(c, tx, actor, r.CodeId == null ? "redeem.create" : "redeem.update", code, r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, $"โค้ด {code} มีอยู่ในระบบแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteRedeemCode(int codeId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}RedeemCodes WHERE CodeId=@id", tx, P("@id", codeId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบโค้ดนี้");
            await Audit(c, tx, actor, "redeem.delete", codeId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<int> SaveLevelReward(LevelRewardUpsert r, Actor actor)
    {
        Reason(r.Reason);
        if (r.RequiredLevel is < 1 or > 300) throw new ApiError(400, "เลเวลที่กำหนดต้องอยู่ระหว่าง 1–300");
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อรางวัลต้องยาว 1–100 ตัวอักษร");
        if (r.BonusPoints is < 0 or > 10000000 || r.BonusOnlinePoints is < 0 or > 10000000) throw new ApiError(400, "จำนวนโบนัสไม่ถูกต้อง");
        var items = r.Items ?? [];
        if (items.Count > 0) ValidateBundleList(items);
        string json = JsonSerializer.Serialize(items);
        string desc = (r.Description ?? "").Trim();
        if (desc.Length > 250) desc = desc[..250];

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.RewardId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}LevelRewards(RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder) VALUES(@lv,@title,@desc,@bp,@bo,@json,@en,@sort); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@lv", r.RequiredLevel, SqlDbType.Int), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", desc, SqlDbType.NVarChar, 250), P("@bp", r.BonusPoints, SqlDbType.Int),
                    P("@bo", r.BonusOnlinePoints, SqlDbType.Int), P("@json", json, SqlDbType.NVarChar, -1),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.RewardId.Value;
                using var upd = Cmd(c, $"UPDATE {W}LevelRewards SET RequiredLevel=@lv,Title=@title,Description=@desc,BonusPoints=@bp,BonusOnlinePoints=@bo,ItemsJson=@json,Enabled=@en,SortOrder=@sort WHERE RewardId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@lv", r.RequiredLevel, SqlDbType.Int), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", desc, SqlDbType.NVarChar, 250), P("@bp", r.BonusPoints, SqlDbType.Int),
                    P("@bo", r.BonusOnlinePoints, SqlDbType.Int), P("@json", json, SqlDbType.NVarChar, -1),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบรางวัลเลเวลนี้");
            }
            await Audit(c, tx, actor, r.RewardId == null ? "level_reward.create" : "level_reward.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, $"มีรางวัลสำหรับ Lv.{r.RequiredLevel} อยู่แล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteLevelReward(int rewardId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}LevelRewards WHERE RewardId=@id", tx, P("@id", rewardId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบรางวัลเลเวลนี้");
            await Audit(c, tx, actor, "level_reward.delete", rewardId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<int> SaveBossSchedule(BossScheduleUpsert r, Actor actor)
    {
        Reason(r.Reason);
        if (string.IsNullOrWhiteSpace(r.BossName) || r.BossName.Length > 80) throw new ApiError(400, "ชื่อบอสต้องยาว 1–80 ตัวอักษร");
        if (string.IsNullOrWhiteSpace(r.MapName) || r.MapName.Length > 80) throw new ApiError(400, "ชื่อแผนที่ต้องยาว 1–80 ตัวอักษร");
        string csv = (r.SpawnTimesCsv ?? "").Trim();
        if (csv.Length == 0 || csv.Length > 200) throw new ApiError(400, "กรุณาระบุเวลาเกิดบอส (เช่น 00:00,06:00,12:00,18:00)");
        string note = (r.Note ?? "").Trim();
        if (note.Length > 160) note = note[..160];

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            int id;
            if (r.BossId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}BossSchedules(BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder) VALUES(@name,@map,@csv,@note,@en,@sort); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@name", r.BossName.Trim(), SqlDbType.NVarChar, 80), P("@map", r.MapName.Trim(), SqlDbType.NVarChar, 80),
                    P("@csv", csv, SqlDbType.NVarChar, 200), P("@note", note, SqlDbType.NVarChar, 160),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.BossId.Value;
                using var upd = Cmd(c, $"UPDATE {W}BossSchedules SET BossName=@name,MapName=@map,SpawnTimesCsv=@csv,Note=@note,Enabled=@en,SortOrder=@sort WHERE BossId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@name", r.BossName.Trim(), SqlDbType.NVarChar, 80), P("@map", r.MapName.Trim(), SqlDbType.NVarChar, 80),
                    P("@csv", csv, SqlDbType.NVarChar, 200), P("@note", note, SqlDbType.NVarChar, 160),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบตารางบอสนี้");
            }
            await Audit(c, tx, actor, r.BossId == null ? "boss.create" : "boss.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteBossSchedule(int bossId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}BossSchedules WHERE BossId=@id", tx, P("@id", bossId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบตารางบอสนี้");
            await Audit(c, tx, actor, "boss.delete", bossId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> GetPublicMallCatalog()
    {
        using var c = await Open();
        using var mq = Cmd(c, $"SELECT MallId,Category,CurrencyType,Title,Description,Badge,PricePoints,ItemsJson,StockLimit,SoldCount,SortOrder FROM {W}MallItems WHERE Enabled=1 ORDER BY SortOrder,MallId");
        var rows = await Rows(mq);
        string discordUrl = "";
        try
        {
            var sr = await Rows(Cmd(c, $"SELECT TOP 1 DiscordUrl FROM {W}ShopSettings WHERE Id=1"));
            if (sr.Count == 1) discordUrl = (sr[0]["DiscordUrl"]?.ToString() ?? "").Trim();
        }
        catch { }
        var items = new List<object>(rows.Count);
        foreach (var r in rows)
        {
            List<BundleItem> bundle = TryParseBundle(r["ItemsJson"]?.ToString());
            int? stock = r["StockLimit"] == null ? null : Convert.ToInt32(r["StockLimit"]);
            int sold = Convert.ToInt32(r["SoldCount"]);
            int? remaining = stock == null ? null : Math.Max(0, stock.Value - sold);
            int primaryItemId = bundle.Count > 0 ? bundle[0].ItemId : 0;
            items.Add(new
            {
                mallId = Convert.ToInt32(r["MallId"]),
                category = r["Category"]?.ToString() ?? "utility",
                currencyType = (r["CurrencyType"]?.ToString() ?? "points").Trim().ToLowerInvariant(),
                title = r["Title"]?.ToString() ?? "",
                description = r["Description"]?.ToString() ?? "",
                badge = r["Badge"]?.ToString() ?? "",
                pricePoints = Convert.ToInt32(r["PricePoints"]),
                stockLimit = stock,
                soldCount = sold,
                remaining,
                primaryItemId,
                items = bundle.Select(b => new { itemId = b.ItemId, count = b.Count, label = b.Label ?? "" })
            });
        }
        return new { discordUrl, items };
    }

    public async Task<object> GetInGameShopPlayerState(int memberPropId, string loginId)
    {
        using var c = await Open();
        using (var tx = c.BeginTransaction(IsolationLevel.Serializable))
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            tx.Commit();
        }
        using var wq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,TotalTopupBaht,SeasonTopupBaht,LastDailyCheckinDate,DailyCheckinStreak FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var wRows = await Rows(wq);
        int pointsBalance = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["PointsBalance"]) : 0;
        int onlinePoints = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["OnlinePoints"] ?? 0) : 0;
        int totalTopupBaht = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["TotalTopupBaht"]) : 0;
        int seasonTopupBaht = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["SeasonTopupBaht"]) : 0;
        int dailyCheckinStreak = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["DailyCheckinStreak"] ?? 0) : 0;
        DateTime? lastCheckin = wRows.Count == 1 ? wRows[0]["LastDailyCheckinDate"] as DateTime? : null;
        bool checkedInToday = lastCheckin.HasValue && lastCheckin.Value.Date == DateTime.UtcNow.AddHours(7).Date;

        using var sq = Cmd(c, $"SELECT TOP 1 PointsPerBaht,MinTopupBaht,TmwEnabled,TmwDummyMode,TmwPromptPayName,TmwPromptPayNo,PromptPayName,PromptPayNumber,DiscordUrl,OnlinePointsPerPulse,OnlinePulseMinutes,DailyCheckinOnlinePoints FROM {W}ShopSettings WHERE Id=1");
        var sRows = await Rows(sq);
        int pointsPerBaht = sRows.Count == 1 ? Math.Max(1, Convert.ToInt32(sRows[0]["PointsPerBaht"] ?? 10)) : 10;
        int minTopupBaht = sRows.Count == 1 ? Math.Max(1, Convert.ToInt32(sRows[0]["MinTopupBaht"] ?? 50)) : 50;
        bool tmwEnabled = sRows.Count == 1 && sRows[0]["TmwEnabled"] != null && Convert.ToBoolean(sRows[0]["TmwEnabled"]);
        bool tmwDummyMode = sRows.Count == 1 && sRows[0]["TmwDummyMode"] != null && Convert.ToBoolean(sRows[0]["TmwDummyMode"]);
        string promptPayName = sRows.Count == 1 ? ((sRows[0]["TmwPromptPayName"]?.ToString() ?? "").Trim() is { Length: > 0 } tn ? tn : (sRows[0]["PromptPayName"]?.ToString() ?? "").Trim()) : "";
        string promptPayNo = sRows.Count == 1 ? ((sRows[0]["TmwPromptPayNo"]?.ToString() ?? "").Trim() is { Length: > 0 } tp ? tp : (sRows[0]["PromptPayNumber"]?.ToString() ?? "").Trim()) : "";
        string discordUrl = sRows.Count == 1 ? (sRows[0]["DiscordUrl"]?.ToString() ?? "").Trim() : "";
        int onlinePointsPerPulse = sRows.Count == 1 ? Math.Max(1, Convert.ToInt32(sRows[0]["OnlinePointsPerPulse"] ?? 5)) : 5;
        int onlinePulseMinutes = sRows.Count == 1 ? Math.Max(1, Convert.ToInt32(sRows[0]["OnlinePulseMinutes"] ?? 15)) : 15;
        int dailyCheckinOnlinePoints = sRows.Count == 1 ? Math.Max(0, Convert.ToInt32(sRows[0]["DailyCheckinOnlinePoints"] ?? 20)) : 20;

        using var cq = Cmd(c, $"SELECT c.charPropID, c.charName, c.Lv FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@id AND c.used=1 ORDER BY c.charPropID", null, P("@id", memberPropId, SqlDbType.Int));
        var charRows = await Rows(cq);
        var characters = charRows.Select(r => new
        {
            charPropId = Convert.ToInt32(r["charPropID"]),
            charName = r["charName"]?.ToString()?.Trim() ?? "",
            lv = Convert.ToInt32(r["Lv"])
        }).ToList();
        int maxCharLv = characters.Count > 0 ? characters.Max(ch => ch.lv) : 0;

        using var iq = Cmd(c, $"SELECT TOP 30 InboxId,Title,ItemsJson,Status,TargetCharName FROM {W}PlayerInbox WHERE MemberPropId=@id ORDER BY CASE WHEN Status='pending' THEN 0 ELSE 1 END, InboxId DESC", null, P("@id", memberPropId, SqlDbType.Int));
        var inbRows = await Rows(iq);
        var inbox = inbRows.Select(r =>
        {
            var bl = TryParseBundle(r["ItemsJson"]?.ToString());
            int primaryItemId = bl.Count > 0 ? bl[0].ItemId : 0;
            return new
            {
                inboxId = Convert.ToInt64(r["InboxId"]),
                title = r["Title"]?.ToString() ?? "",
                status = r["Status"]?.ToString() ?? "pending",
                targetCharName = r["TargetCharName"]?.ToString() ?? "",
                primaryItemId
            };
        }).ToList();

        var levelRewards = await GetLevelRewardsForMemberInternal(c, memberPropId, maxCharLv);
        using var tq = Cmd(c, $"SELECT TierId,Title,Description,ThresholdBaht,BonusPoints,ItemsJson FROM {W}TopupTiers WHERE Enabled=1 ORDER BY ThresholdBaht,SortOrder,TierId");
        var tRows = await Rows(tq);
        using var tclq = Cmd(c, $"SELECT TierId FROM {W}TopupTierClaims WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var claimedTierIds = (await Rows(tclq)).Select(x => Convert.ToInt32(x["TierId"])).ToHashSet();
        var tiers = tRows.Select(r =>
        {
            int tid = Convert.ToInt32(r["TierId"]);
            int th = Convert.ToInt32(r["ThresholdBaht"]);
            bool claimed = claimedTierIds.Contains(tid);
            var bl = TryParseBundle(r["ItemsJson"]?.ToString());
            return new
            {
                tierId = tid,
                title = r["Title"]?.ToString() ?? "",
                description = r["Description"]?.ToString() ?? "",
                thresholdBaht = th,
                bonusPoints = Convert.ToInt32(r["BonusPoints"] ?? 0),
                claimed,
                eligible = !claimed && seasonTopupBaht >= th,
                primaryItemId = bl.Count > 0 ? bl[0].ItemId : 0
            };
        }).ToList();

        var bosses = await GetPublicBossSchedulesInternal(c);

        return new
        {
            propId = memberPropId,
            loginId,
            pointsBalance,
            onlinePoints,
            totalTopupBaht,
            seasonTopupBaht,
            dailyCheckinStreak,
            checkedInToday,
            dailyCheckinOnlinePoints,
            onlinePointsPerPulse,
            onlinePulseMinutes,
            discordUrl,
            pointsPerBaht,
            minTopupBaht,
            tmwEnabled,
            tmwDummyMode,
            promptPayName,
            promptPayNo,
            characters,
            inbox,
            levelRewards,
            tiers,
            bosses
        };
    }
}
