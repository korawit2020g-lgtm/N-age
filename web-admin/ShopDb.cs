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
public sealed record WalletAdjustRequest(string LoginId, int DeltaPoints, int AddTopupBaht, string Reason, int DeltaOnlinePoints = 0, int DeltaEventPoints = 0);
public sealed record VipBuyRequest(int PackageId);
public sealed record AdminVipGrantRequest(string LoginId, int Days, int? PackageId, string Reason);
public sealed record CraftExecuteRequest(int RecipeId, int CharPropId, bool UseWarehouseMaterials = false);
public sealed record CraftRecipeUpsert(
    int? RecipeId,
    string Category,
    string Title,
    string Description,
    int ResultItemId,
    int ResultCount,
    List<BundleItem> Materials,
    int CostPoints,
    int CostOnlinePoints,
    int CostEventPoints,
    int SuccessRatePct,
    bool KeepMaterialsOnFail,
    bool Enabled,
    int SortOrder,
    string Reason);
public sealed record MissionUpsert(
    int? MissionId,
    string PeriodType,
    string MissionType,
    int? TargetNpcPropId,
    int TargetValue,
    string Title,
    string Description,
    int RewardPoints,
    int RewardOnlinePoints,
    int RewardEventPoints,
    List<BundleItem> Items,
    bool Enabled,
    int SortOrder,
    string Reason);
public sealed record RecoverySubmitRequest(int CharPropId, string? BackupId, int ItemId, int ItemCount, string Reason);
public sealed record RecoveryReviewRequest(bool Approve, string Reason);
public sealed record UpgradeRecoverySettingsUpdate(
    bool Enabled,
    int RetentionDays,
    int MinGrade,
    string CurrencyType,
    int FeeGrade0,
    int FeeGrade1,
    int FeeGrade2,
    int FeeGrade3,
    int FeeGrade4,
    int FeeGrade5,
    int FeeGrade6,
    int FeeGrade7,
    int FeeGrade8,
    int FeeGrade9,
    int FeeGrade10,
    string Reason);
public sealed record UpgradeBreakRecoverRequest(int? CharPropId = null);
public sealed record AdminReasonRequest(string Reason);
public sealed record UpgradeBreakSyncResult(int SyncedTables, int InsertedCount, int ExpiredCount);
sealed record UpgradeRecoveryConfig(bool Enabled, int RetentionDays, int MinGrade, string CurrencyType, int[] Fees, DateTime? UpdatedUtc)
{
    public int FeeForGrade(int grade) => Fees[Math.Clamp(grade, 0, 10)];
    public object ToDto() => new
    {
        enabled = Enabled,
        retentionDays = RetentionDays,
        minGrade = MinGrade,
        currencyType = CurrencyType,
        feeGrade0 = Fees[0],
        feeGrade1 = Fees[1],
        feeGrade2 = Fees[2],
        feeGrade3 = Fees[3],
        feeGrade4 = Fees[4],
        feeGrade5 = Fees[5],
        feeGrade6 = Fees[6],
        feeGrade7 = Fees[7],
        feeGrade8 = Fees[8],
        feeGrade9 = Fees[9],
        feeGrade10 = Fees[10],
        fees = Fees,
        updatedUtc = UpdatedUtc
    };
}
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
    string Reason,
    int BonusEventPoints = 0);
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

        using var wq = Cmd(c, $"SELECT MemberPropId,LoginId,PointsBalance,OnlinePoints,EventPoints,TotalTopupBaht,SeasonTopupBaht,LastDailyCheckinDate,DailyCheckinStreak,VipTier,VipExpiresUtc,VipPackageId,VipDiscountPct,VipOnlineMultiplier,VipCheckinBonusOp,VipCheckinBonusEp,DailyOnlineMinutes,DailyOnlineDate,WeeklyOnlineMinutes,WeeklyOnlineKey,UpdatedUtc FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var wallet = (await Rows(wq))[0];
        int seasonBaht = Convert.ToInt32(wallet["SeasonTopupBaht"]);
        var thaiNow = DateTime.UtcNow.AddHours(7);
        var thaiToday = thaiNow.Date;
        DateTime? lastCheckin = wallet["LastDailyCheckinDate"] as DateTime?;
        wallet["CheckedInToday"] = lastCheckin.HasValue && lastCheckin.Value.Date == thaiToday;
        var vip = BuildVipStateFromWalletRow(wallet);
        wallet["IsVip"] = vip.IsVip;
        wallet["VipDaysRemaining"] = vip.VipDaysRemaining;
        wallet["EffectiveDiscountPct"] = vip.VipDiscountPct;
        wallet["EffectiveOnlineMultiplier"] = vip.VipOnlineMultiplier;

        using var sq = Cmd(c, $"SELECT TOP 1 PromptPayNumber,PromptPayName,BankName,PointsPerBaht,MinTopupBaht,SlipVerifyMode,PromoSeasonName,TmwEnabled,TmwPromptPayType,TmwPromptPayNo,TmwPromptPayName,TmwDummyMode,DiscordUrl,OnlinePointsPerPulse,OnlinePulseMinutes,DailyCheckinOnlinePoints FROM {W}ShopSettings WHERE Id=1");
        var settings = (await Rows(sq))[0];

        using var cq = Cmd(c, $"SELECT c.charPropID,c.charName,c.Lv,c.used,c.money,ISNULL(c.hero,0) AS hero,c.glogin,c.glogout FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@id AND c.used=1 ORDER BY c.charPropID", null, P("@id", memberPropId, SqlDbType.Int));
        var characters = await Rows(cq);

        using var oq = Cmd(c, $"SELECT COUNT(propid) FROM {M}LoginTable WHERE propid=@id", null, P("@id", memberPropId, SqlDbType.Int));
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

        var vipPackages = await GetPublicVipPackagesInternal(c);
        var craftRecipes = await GetCraftCatalogInternal(c);
        var craftLogs = await GetMemberCraftLogsInternal(c, memberPropId);
        var missions = await GetMissionsForMemberInternal(c, null, memberPropId);
        var recoveryRequests = await GetMemberRecoveryRequestsInternal(c, memberPropId);

        return new { wallet, settings, accountOnline, gameRunning = s.GameRunning(), characters, tiers, mall, inbox, topups, ledger, levelRewards, bosses, vip, vipPackages, craftRecipes, craftLogs, missions, recoveryRequests };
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

    static async Task<int> ScalarIntAsync(SqlConnection c, SqlTransaction? tx, string sql, params SqlParameter[] ps)
    {
        using var q = Cmd(c, sql, tx, ps);
        var val = await q.ExecuteScalarAsync();
        return val == null || val == DBNull.Value ? 0 : Convert.ToInt32(val);
    }

    public async Task<object> AdminAdjustWallet(WalletAdjustRequest r, Actor actor)
    {
        Reason(r.Reason);
        GameLogin(r.LoginId);
        if (r.DeltaPoints == 0 && r.AddTopupBaht == 0 && r.DeltaOnlinePoints == 0 && r.DeltaEventPoints == 0) throw new ApiError(400, "ต้องระบุจำนวนพอยต์ แต้มออนไลน์ EP หรือยอดสะสมที่ต้องการปรับ");
        if (r.AddTopupBaht < 0 || r.AddTopupBaht > 200000 || r.DeltaPoints is < -10000000 or > 10000000 || r.DeltaOnlinePoints is < -10000000 or > 10000000 || r.DeltaEventPoints is < -10000000 or > 10000000) throw new ApiError(400, "จำนวนปรับยอดอยู่นอกช่วงที่อนุญาต");
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var mq = Cmd(c, $"SELECT propid,id_loginid FROM {M}chr_log_info WHERE id_loginid=@login", tx, P("@login", r.LoginId, SqlDbType.VarChar, 16));
            var mrows = await Rows(mq);
            if (mrows.Count != 1) throw new ApiError(404, "ไม่พบบัญชีผู้เล่นนี้");
            int memId = Convert.ToInt32(mrows[0]["propid"]);
            string loginId = mrows[0]["id_loginid"]!.ToString()!;
            await EnsureWallet(c, tx, memId, loginId);
            string refId = "ADJ" + DateTime.UtcNow.ToString("yyyyMMddHHmmss");
            int balance = (r.DeltaPoints != 0 || r.AddTopupBaht != 0)
                ? await CreditWalletInternal(c, tx, memId, loginId, r.DeltaPoints, r.AddTopupBaht, "admin_adjust", refId, r.Reason.Trim())
                : await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memId, SqlDbType.Int));
            int onlineBalance = r.DeltaOnlinePoints != 0
                ? await CreditOnlinePointsInternal(c, tx, memId, loginId, r.DeltaOnlinePoints, "admin_adjust_op", refId, r.Reason.Trim())
                : await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memId, SqlDbType.Int));
            int eventBalance = r.DeltaEventPoints != 0
                ? await CreditEventPointsInternal(c, tx, memId, loginId, r.DeltaEventPoints, "admin_adjust_ep", refId, r.Reason.Trim())
                : await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memId, SqlDbType.Int));
            await Audit(c, tx, actor, "wallet.adjust", loginId, r.Reason.Trim(), null, new { memId, r.DeltaPoints, r.DeltaOnlinePoints, r.DeltaEventPoints, r.AddTopupBaht, balance, onlineBalance, eventBalance });
            tx.Commit();
            return new { loginId, balance, onlineBalance, eventPoints = eventBalance, addedTopupBaht = r.AddTopupBaht };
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
            bool useEvent = currency == "event";
            int price = Convert.ToInt32(item["PricePoints"]);
            int sold = Convert.ToInt32(item["SoldCount"]);
            int? stock = item["StockLimit"] == null ? null : Convert.ToInt32(item["StockLimit"]);
            if (stock != null && sold + quantity > stock.Value) throw new ApiError(409, "สินค้าหมดสต็อกแล้ว");

            var vip = await GetActiveVipStatusInternal(c, tx, memberPropId);
            int unitPrice = price;
            int discountAppliedPct = 0;
            if (!useOnline && !useEvent && vip.IsVip && vip.VipDiscountPct > 0)
            {
                discountAppliedPct = vip.VipDiscountPct;
                unitPrice = Math.Max(1, (int)Math.Floor(price * (100 - discountAppliedPct) / 100.0));
            }
            int totalCost = checked(unitPrice * quantity);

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
            string discTag = discountAppliedPct > 0 ? $" (VIP -{discountAppliedPct}%)" : "";
            string ledgerNote = resolvedGiftChar != null ? $"ส่งของขวัญให้ {resolvedGiftChar}: {title} x{quantity}{discTag}" : $"ซื้อสินค้า: {title} x{quantity}{discTag}";
            int balanceAfter;
            int onlineBalanceAfter;
            int eventBalanceAfter;
            if (useOnline)
            {
                onlineBalanceAfter = await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, -totalCost, "mall_buy_op", refId, ledgerNote);
                balanceAfter = await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                eventBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
            }
            else if (useEvent)
            {
                eventBalanceAfter = await CreditEventPointsInternal(c, tx, memberPropId, loginId, -totalCost, "mall_buy_ep", refId, ledgerNote);
                balanceAfter = await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                onlineBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
            }
            else
            {
                balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, -totalCost, 0, "mall_buy", refId, ledgerNote);
                onlineBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                eventBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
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
            return new { inboxId, balanceAfter, onlineBalanceAfter, eventPointsBalanceAfter = eventBalanceAfter, unitPrice, totalCost, discountPct = discountAppliedPct, currencyType = currency, giftedTo = resolvedGiftChar, message = msg };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task<int> ResolveMileageServGroup(SqlConnection c, SqlTransaction? tx)
    {
        try
        {
            using var q = Cmd(c, $"IF OBJECT_ID(N'{G}ServInfo', N'U') IS NOT NULL SELECT TOP 1 servGroup FROM {G}ServInfo WHERE servName='system' ELSE SELECT NULL", tx);
            var val = await q.ExecuteScalarAsync();
            if (val != null && val != DBNull.Value) return Convert.ToInt32(val);
        }
        catch { /* try legacy NageManager fallback */ }
        try
        {
            using var q = Cmd(c, "IF DB_ID(N'NageManager') IS NOT NULL AND OBJECT_ID(N'[NageManager].dbo.ServInfo', N'U') IS NOT NULL SELECT TOP 1 servGroup FROM [NageManager].dbo.ServInfo WHERE servname='system' ELSE SELECT NULL", tx);
            var val = await q.ExecuteScalarAsync();
            if (val != null && val != DBNull.Value) return Convert.ToInt32(val);
        }
        catch { /* fallback to N-Age 9.0 system servGroup 11 */ }
        return 11;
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
        using (var own = Cmd(c, $"SELECT COUNT(charpropid) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int)))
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
        using (var preOwn = Cmd(c, $"SELECT COUNT(charpropid) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int)))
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

            using var own = Cmd(c, $"SELECT COUNT(charpropid) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", tx, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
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
        var wallets = await Query($"SELECT TOP 50 MemberPropId,LoginId,PointsBalance,OnlinePoints,EventPoints,VipTier,VipExpiresUtc,VipDiscountPct,VipOnlineMultiplier,TotalTopupBaht,SeasonTopupBaht,UpdatedUtc FROM {W}PlayerWallets ORDER BY TotalTopupBaht DESC, PointsBalance DESC");
        var tmwSessions = await Query($"SELECT TOP 50 IdPay,MemberPropId,LoginId,AmountBaht,AmountExact,PointsPreview,Channel,Status,OrderId,CreatedUtc,ConfirmedUtc FROM {W}TmwPaySessions ORDER BY CreatedUtc DESC");
        var redeemCodes = await Query($"SELECT CodeId,Code,Title,BonusPoints,BonusOnlinePoints,BonusEventPoints,ItemsJson,MaxUses,UsedCount,ExpiresUtc,Enabled,CreatedUtc FROM {W}RedeemCodes ORDER BY CodeId DESC");
        foreach (var rc in redeemCodes) { rc["items"] = TryParseBundle(rc["ItemsJson"]?.ToString()); rc.Remove("ItemsJson"); }
        var levelRewards = await Query($"SELECT RewardId,RequiredLevel,Title,Description,BonusPoints,BonusOnlinePoints,ItemsJson,Enabled,SortOrder FROM {W}LevelRewards ORDER BY RequiredLevel,SortOrder,RewardId");
        foreach (var lr in levelRewards) { lr["items"] = TryParseBundle(lr["ItemsJson"]?.ToString()); lr.Remove("ItemsJson"); }
        var bosses = await Query($"SELECT BossId,BossName,MapName,SpawnTimesCsv,Note,Enabled,SortOrder FROM {W}BossSchedules ORDER BY SortOrder,BossId");
        var craftRecipes = await Query($"SELECT RecipeId,Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder,CreatedUtc FROM {W}CraftRecipes ORDER BY SortOrder,RecipeId");
        foreach (var cr in craftRecipes) { cr["materials"] = TryParseBundle(cr["MaterialsJson"]?.ToString()); cr.Remove("MaterialsJson"); }
        var craftLogs = await Query($"SELECT TOP 50 LogId,MemberPropId,LoginId,CharPropId,CharName,RecipeId,Title,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,Succeeded,KeptMaterials,DeliveryMode,CreatedUtc FROM {W}CraftLogs ORDER BY LogId DESC");
        var missions = await Query($"SELECT MissionId,PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder,CreatedUtc FROM {W}Missions ORDER BY SortOrder,MissionId");
        foreach (var ms in missions) { ms["items"] = TryParseBundle(ms["ItemsJson"]?.ToString()); ms.Remove("ItemsJson"); }
        var vipPackages = await Query($"SELECT PackageId,Title,Description,DurationDays,PricePoints,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp,Enabled,SortOrder FROM {W}VipPackages ORDER BY SortOrder,PackageId");
        var recoveryRequests = await Query($"SELECT TOP 100 RequestId,MemberPropId,LoginId,CharPropId,CharName,BackupId,ItemId,ItemCount,ItemName,Reason,Status,AdminNote,ReviewedBy,ReviewedUtc,InboxId,CreatedUtc FROM {W}RecoveryRequests ORDER BY CASE WHEN Status='pending' THEN 0 ELSE 1 END, RequestId DESC");
        object upgradeRecoverySettings;
        List<Dictionary<string, object?>> upgradeBreakLogs;
        int availableUpgradeBreaks = 0;
        try
        {
            using var uconn = await Open();
            var ucfg = await GetUpgradeRecoverySettingsInternal(uconn, null);
            upgradeRecoverySettings = ucfg.ToDto();
            using var uq = Cmd(uconn, $"SELECT TOP 100 BreakId,EventKey,SourceTable,MemberPropId,LoginId,CharPropId,CharName,ItemId,ItemName,UpgradeGrade,ProdId,MapId,BrokenUtc,ExpiresUtc,Status,FeeCurrency,FeeAmount,DeliveryMode,TargetCharId,TargetCharName,MailIdx,InboxId,RecoveredBy,RecoveredUtc,Note FROM {W}UpgradeBreakLogs ORDER BY CASE WHEN Status='available' THEN 0 ELSE 1 END, BreakId DESC");
            upgradeBreakLogs = await Rows(uq);
            foreach (var br in upgradeBreakLogs)
            {
                int iid = Convert.ToInt32(br["ItemId"] ?? 0);
                br["ItemName"] = ThaiItemNames.Resolve(iid, br["ItemName"]?.ToString());
                if (string.Equals(br["Status"]?.ToString(), "available", StringComparison.OrdinalIgnoreCase))
                {
                    int g = Convert.ToInt32(br["UpgradeGrade"] ?? 0);
                    br["CurrentFeeAmount"] = ucfg.FeeForGrade(g);
                    br["CurrentFeeCurrency"] = ucfg.CurrencyType;
                    availableUpgradeBreaks++;
                }
            }
        }
        catch
        {
            upgradeRecoverySettings = new UpgradeRecoveryConfig(true, 7, 1, "points", new[] { 50, 50, 100, 150, 200, 500, 1000, 2000, 3500, 5000, 8000 }, null).ToDto();
            upgradeBreakLogs = new List<Dictionary<string, object?>>();
        }
        var stats = (await Query($"SELECT (SELECT COUNT(*) FROM {W}TopupOrders WHERE Status='pending') AS pendingOrders, ISNULL((SELECT SUM(AmountBaht) FROM {W}TopupOrders WHERE Status='approved'),0) AS approvedBaht, (SELECT COUNT(*) FROM {W}PlayerInbox WHERE Status='pending') AS pendingInbox, (SELECT COUNT(*) FROM {W}PlayerWallets) AS walletsCount, (SELECT COUNT(*) FROM {W}RecoveryRequests WHERE Status='pending') AS pendingRecoveries, (SELECT COUNT(*) FROM {W}UpgradeBreakLogs WHERE Status='available' AND ExpiresUtc>GETUTCDATE()) AS availableUpgradeBreaks"))[0];
        return new { settings, stats, topups, mall, tiers, wallets, tmwSessions, redeemCodes, levelRewards, bosses, craftRecipes, craftLogs, missions, vipPackages, recoveryRequests, upgradeRecoverySettings, upgradeBreakLogs };
    }

    public async Task<int> SaveMallItem(MallItemUpsert r, Actor actor)
    {
        Reason(r.Reason);
        if (r.Category is not ("fashion_set" or "fashion_head" or "vehicle" or "utility" or "rare" or "online_shop")) throw new ApiError(400, "หมวดสินค้าไม่ถูกต้อง");
        string currency = (r.CurrencyType ?? "points").Trim().ToLowerInvariant();
        if (r.Category == "online_shop" && string.IsNullOrWhiteSpace(r.CurrencyType)) currency = "online";
        if (currency is not ("points" or "online" or "event")) throw new ApiError(400, "สกุลเงินสินค้าไม่ถูกต้อง (points, online หรือ event)");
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

        using var oq = Cmd(c, $"SELECT COUNT(propid) FROM {M}LoginTable WHERE propid=@id", null, P("@id", memberPropId, SqlDbType.Int));
        bool isOnline = Convert.ToInt32(await oq.ExecuteScalarAsync()) > 0;

        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var wq = Cmd(c, $"SELECT OnlinePoints, LastOnlineRewardUtc, VipExpiresUtc, VipOnlineMultiplier, DailyOnlineMinutes, DailyOnlineDate, WeeklyOnlineMinutes, WeeklyOnlineKey FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
            var wRow = (await Rows(wq))[0];
            int currentOp = Convert.ToInt32(wRow["OnlinePoints"] ?? 0);
            DateTime? lastUtc = wRow["LastOnlineRewardUtc"] as DateTime?;
            var vip = BuildVipStateFromWalletRow(wRow);

            if (!isOnline)
            {
                tx.Commit();
                return new { awarded = false, online = false, gained = 0, onlinePoints = currentOp, nextPulseSec = fullWaitSec, isVip = vip.IsVip };
            }

            if (lastUtc.HasValue)
            {
                var elapsed = DateTime.UtcNow - DateTime.SpecifyKind(lastUtc.Value, DateTimeKind.Utc);
                double needSec = fullWaitSec - 5.0; // 5s clock grace
                if (elapsed.TotalSeconds < needSec)
                {
                    tx.Commit();
                    int rem = Math.Max(15, (int)Math.Ceiling(fullWaitSec - elapsed.TotalSeconds));
                    return new { awarded = false, online = true, gained = 0, onlinePoints = currentOp, nextPulseSec = rem, isVip = vip.IsVip };
                }
            }

            int mult = vip.IsVip ? Math.Max(1, vip.VipOnlineMultiplier) : 1;
            int gainedOp = checked(perPulse * mult);
            var thaiToday = DateTime.UtcNow.AddHours(7).Date;
            string weeklyKey = GetThaiWeeklyKey(thaiToday);
            int curDailyMin = (wRow["DailyOnlineDate"] is DateTime d && d.Date == thaiToday) ? Convert.ToInt32(wRow["DailyOnlineMinutes"] ?? 0) : 0;
            int curWeeklyMin = string.Equals(wRow["WeeklyOnlineKey"]?.ToString(), weeklyKey, StringComparison.Ordinal) ? Convert.ToInt32(wRow["WeeklyOnlineMinutes"] ?? 0) : 0;
            int nextDailyMin = curDailyMin + pulseMin;
            int nextWeeklyMin = curWeeklyMin + pulseMin;

            string note = mult > 1
                ? $"โบนัสออนไลน์ครบ {pulseMin} นาที (VIP x{mult} = +{gainedOp} OP)"
                : $"โบนัสออนไลน์ครบ {pulseMin} นาที (+{gainedOp} OP)";
            int newBal = await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, gainedOp, "online_pulse", $"OP-{DateTime.UtcNow:yyyyMMddHHmm}", note);
            using (var ts = Cmd(c, $"UPDATE {W}PlayerWallets SET LastOnlineRewardUtc=GETUTCDATE(),DailyOnlineMinutes=@dm,DailyOnlineDate=@dd,WeeklyOnlineMinutes=@wm,WeeklyOnlineKey=@wk,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
                P("@dm", nextDailyMin, SqlDbType.Int), P("@dd", thaiToday, SqlDbType.Date),
                P("@wm", nextWeeklyMin, SqlDbType.Int), P("@wk", weeklyKey, SqlDbType.VarChar, 16),
                P("@id", memberPropId, SqlDbType.Int)))
            {
                await ts.ExecuteNonQueryAsync();
            }
            tx.Commit();
            return new { awarded = true, online = true, gained = gainedOp, multiplier = mult, isVip = vip.IsVip, onlinePoints = newBal, dailyOnlineMinutes = nextDailyMin, weeklyOnlineMinutes = nextWeeklyMin, nextPulseSec = fullWaitSec, message = $"ได้รับ +{gainedOp} แต้มออนไลน์! (คงเหลือ {newBal:N0} OP)" };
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

            using var wq = Cmd(c, $"SELECT OnlinePoints, EventPoints, LastDailyCheckinDate, DailyCheckinStreak, VipExpiresUtc, VipCheckinBonusOp, VipCheckinBonusEp, VipOnlineMultiplier, VipDiscountPct FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
            var wr = (await Rows(wq))[0];
            DateTime? lastDate = wr["LastDailyCheckinDate"] as DateTime?;
            int prevStreak = Convert.ToInt32(wr["DailyCheckinStreak"] ?? 0);
            if (lastDate.HasValue && lastDate.Value.Date == thaiToday)
                throw new ApiError(409, "วันนี้คุณเช็คอินรับรางวัลไปแล้ว กรุณากลับมารับใหม่พรุ่งนี้");

            var vip = BuildVipStateFromWalletRow(wr);
            int bonusOp = vip.IsVip ? Math.Max(0, vip.VipCheckinBonusOp) : 0;
            int bonusEp = vip.IsVip ? Math.Max(0, vip.VipCheckinBonusEp) : 0;
            int totalOp = checked(rewardOp + bonusOp);

            int nextStreak = (lastDate.HasValue && lastDate.Value.Date == thaiYesterday) ? prevStreak + 1 : 1;
            int newBal = totalOp > 0
                ? await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, totalOp, "daily_checkin", $"CHK-{thaiToday:yyyyMMdd}", $"เช็คอินรายวัน (ต่อเนื่อง {nextStreak} วัน{(vip.IsVip && bonusOp > 0 ? $" • VIP +{bonusOp} OP" : "")})")
                : Convert.ToInt32(wr["OnlinePoints"] ?? 0);
            int newEp = bonusEp > 0
                ? await CreditEventPointsInternal(c, tx, memberPropId, loginId, bonusEp, "checkin_vip_ep", $"CHK-{thaiToday:yyyyMMdd}", $"โบนัสเช็คอิน VIP (+{bonusEp} EP)")
                : Convert.ToInt32(wr["EventPoints"] ?? 0);

            using (var upd = Cmd(c, $"UPDATE {W}PlayerWallets SET LastDailyCheckinDate=@dt, DailyCheckinStreak=@st, UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
                P("@dt", thaiToday, SqlDbType.Date), P("@st", nextStreak, SqlDbType.Int), P("@id", memberPropId, SqlDbType.Int)))
            {
                await upd.ExecuteNonQueryAsync();
            }
            tx.Commit();
            string msg = bonusEp > 0
                ? $"เช็คอินวันที่ {nextStreak} สำเร็จ! รับ +{totalOp} แต้มออนไลน์ และ +{bonusEp} EP (VIP)"
                : $"เช็คอินวันที่ {nextStreak} สำเร็จ! รับ +{totalOp} แต้มออนไลน์";
            return new { streak = nextStreak, gainedOnlinePoints = totalOp, gainedEventPoints = bonusEp, isVip = vip.IsVip, onlinePoints = newBal, eventPoints = newEp, checkedInToday = true, message = msg };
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
            using var cq = Cmd(c, $"SELECT CodeId, Code, Title, BonusPoints, BonusOnlinePoints, BonusEventPoints, ItemsJson, MaxUses, UsedCount, ExpiresUtc, Enabled FROM {W}RedeemCodes WITH(UPDLOCK,HOLDLOCK) WHERE Code=@code", tx, P("@code", code, SqlDbType.VarChar, 32));
            var rows = await Rows(cq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบโค้ดนี้ในระบบ");
            var cr = rows[0];
            if (!Convert.ToBoolean(cr["Enabled"])) throw new ApiError(409, "โค้ดนี้ถูกปิดใช้งานแล้ว");
            int codeId = Convert.ToInt32(cr["CodeId"]);
            string title = cr["Title"]?.ToString() ?? code;
            int bonusPts = Convert.ToInt32(cr["BonusPoints"] ?? 0);
            int bonusOp = Convert.ToInt32(cr["BonusOnlinePoints"] ?? 0);
            int bonusEp = Convert.ToInt32(cr["BonusEventPoints"] ?? 0);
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
            if (bonusEp > 0)
                await CreditEventPointsInternal(c, tx, memberPropId, loginId, bonusEp, "redeem_ep", $"CODE-{code}", $"แลกโค้ด {code}: {title}");

            long? inboxId = null;
            if (bundle.Count > 0)
            {
                using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'redeem',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                    P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", $"CODE-{code}", SqlDbType.VarChar, 64), P("@title", $"[โค้ด {code}] {title}"[..Math.Min(120, $"[โค้ด {code}] {title}".Length)], SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            }

            using var wq = Cmd(c, $"SELECT PointsBalance, OnlinePoints, EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var wr = (await Rows(wq))[0];
            tx.Commit();
            var parts = new List<string>();
            if (bonusPts > 0) parts.Add($"+{bonusPts:N0} พอยต์");
            if (bonusOp > 0) parts.Add($"+{bonusOp:N0} แต้มออนไลน์");
            if (bonusEp > 0) parts.Add($"+{bonusEp:N0} EP");
            if (bundle.Count > 0) parts.Add($"ไอเทม {bundle.Count} รายการเข้ากล่องของขวัญ");
            return new
            {
                code,
                title,
                bonusPoints = bonusPts,
                bonusOnlinePoints = bonusOp,
                bonusEventPoints = bonusEp,
                itemCount = bundle.Count,
                inboxId,
                pointsBalance = Convert.ToInt32(wr["PointsBalance"] ?? 0),
                onlinePoints = Convert.ToInt32(wr["OnlinePoints"] ?? 0),
                eventPoints = Convert.ToInt32(wr["EventPoints"] ?? 0),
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
        if (r.BonusPoints is < 0 or > 10000000 || r.BonusOnlinePoints is < 0 or > 10000000 || r.BonusEventPoints is < 0 or > 10000000) throw new ApiError(400, "จำนวนพอยต์โบนัสไม่ถูกต้อง");
        if (r.MaxUses.HasValue && r.MaxUses.Value is < 1 or > 1000000) throw new ApiError(400, "จำนวนสิทธิ์สูงสุดไม่ถูกต้อง");
        var items = r.Items ?? [];
        if (items.Count > 0) ValidateBundleList(items);
        if (items.Count == 0 && r.BonusPoints == 0 && r.BonusOnlinePoints == 0 && r.BonusEventPoints == 0)
            throw new ApiError(400, "ต้องกำหนดอย่างน้อยหนึ่งรางวัล (พอยต์ แต้มออนไลน์ EP หรือไอเทม)");

        string json = JsonSerializer.Serialize(items);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.CodeId == null)
            {
                using var ins = Cmd(c, $"INSERT {W}RedeemCodes(Code,Title,BonusPoints,BonusOnlinePoints,BonusEventPoints,ItemsJson,MaxUses,ExpiresUtc,Enabled,CreatedUtc) VALUES(@code,@title,@bp,@bo,@be,@json,@max,@exp,@en,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@code", code, SqlDbType.VarChar, 32), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@bp", r.BonusPoints, SqlDbType.Int), P("@bo", r.BonusOnlinePoints, SqlDbType.Int), P("@be", r.BonusEventPoints, SqlDbType.Int),
                    P("@json", json, SqlDbType.NVarChar, -1), P("@max", r.MaxUses, SqlDbType.Int),
                    P("@exp", r.ExpiresUtc, SqlDbType.DateTime), P("@en", r.Enabled, SqlDbType.Bit));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.CodeId.Value;
                using var upd = Cmd(c, $"UPDATE {W}RedeemCodes SET Code=@code,Title=@title,BonusPoints=@bp,BonusOnlinePoints=@bo,BonusEventPoints=@be,ItemsJson=@json,MaxUses=@max,ExpiresUtc=@exp,Enabled=@en WHERE CodeId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@code", code, SqlDbType.VarChar, 32), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@bp", r.BonusPoints, SqlDbType.Int), P("@bo", r.BonusOnlinePoints, SqlDbType.Int), P("@be", r.BonusEventPoints, SqlDbType.Int),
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
        using var wq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,EventPoints,TotalTopupBaht,SeasonTopupBaht,LastDailyCheckinDate,DailyCheckinStreak,VipTier,VipExpiresUtc,VipPackageId,VipDiscountPct,VipOnlineMultiplier,VipCheckinBonusOp,VipCheckinBonusEp,DailyOnlineMinutes,DailyOnlineDate,WeeklyOnlineMinutes,WeeklyOnlineKey FROM {W}PlayerWallets WHERE MemberPropId=@id", null, P("@id", memberPropId, SqlDbType.Int));
        var wRows = await Rows(wq);
        int pointsBalance = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["PointsBalance"]) : 0;
        int onlinePoints = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["OnlinePoints"] ?? 0) : 0;
        int eventPoints = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["EventPoints"] ?? 0) : 0;
        int totalTopupBaht = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["TotalTopupBaht"]) : 0;
        int seasonTopupBaht = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["SeasonTopupBaht"]) : 0;
        int dailyCheckinStreak = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["DailyCheckinStreak"] ?? 0) : 0;
        DateTime? lastCheckin = wRows.Count == 1 ? wRows[0]["LastDailyCheckinDate"] as DateTime? : null;
        bool checkedInToday = lastCheckin.HasValue && lastCheckin.Value.Date == DateTime.UtcNow.AddHours(7).Date;
        var vip = wRows.Count == 1 ? BuildVipStateFromWalletRow(wRows[0]) : new VipState(false, 0, null, 0, 0, 0, 1, 0, 0);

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

        using var cq = Cmd(c, $"SELECT c.charPropID, c.charName, c.Lv, ISNULL(c.hero,0) AS hero FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@id AND c.used=1 ORDER BY c.charPropID", null, P("@id", memberPropId, SqlDbType.Int));
        var charRows = await Rows(cq);
        var pendingSHeroMap = new Dictionary<int, bool>();
        var sheroNoteMap = new Dictionary<int, string>();
        try
        {
            using var shq = Cmd(c,
                $"SELECT CharPropId, Status, Note FROM {W}PendingSHeroPromotions " +
                $"WHERE MemberPropId=@id AND Status IN ('pending','failed') AND RequestedUtc >= DATEADD(hour,-24,SYSUTCDATETIME()) " +
                $"ORDER BY QueueId ASC",
                null, P("@id", memberPropId, SqlDbType.Int));
            foreach (var sr in await Rows(shq))
            {
                int cid = Convert.ToInt32(sr["CharPropId"]);
                string st = (sr["Status"]?.ToString() ?? "").Trim();
                string nt = (sr["Note"]?.ToString() ?? "").Trim();
                pendingSHeroMap[cid] = string.Equals(st, "pending", StringComparison.OrdinalIgnoreCase);
                sheroNoteMap[cid] = nt;
            }
        }
        catch { }
        var characters = charRows.Select(r =>
        {
            int cid = Convert.ToInt32(r["charPropID"]);
            return new
            {
                charPropId = cid,
                charName = r["charName"]?.ToString()?.Trim() ?? "",
                lv = Convert.ToInt32(r["Lv"]),
                hero = Convert.ToInt32(r["hero"] ?? 0),
                pendingSHero = pendingSHeroMap.GetValueOrDefault(cid, false),
                sheroNote = sheroNoteMap.GetValueOrDefault(cid, "")
            };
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
        var vipPackages = await GetPublicVipPackagesInternal(c);
        var craftRecipes = await GetCraftCatalogInternal(c);
        var missions = await GetMissionsForMemberInternal(c, null, memberPropId);

        return new
        {
            propId = memberPropId,
            loginId,
            pointsBalance,
            onlinePoints,
            eventPoints,
            isVip = vip.IsVip,
            vipTier = vip.VipTier,
            vipExpiresUtc = vip.VipExpiresUtc,
            vipDaysRemaining = vip.VipDaysRemaining,
            vipDiscountPct = vip.VipDiscountPct,
            vipOnlineMultiplier = vip.VipOnlineMultiplier,
            vipCheckinBonusOp = vip.VipCheckinBonusOp,
            vipCheckinBonusEp = vip.VipCheckinBonusEp,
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
            bosses,
            vipPackages,
            craftRecipes,
            missions
        };
    }

    // =========================================================================
    // v3.0.0: EventPoints (EP), VIP Membership, Craft, Missions, Office & Recover
    // =========================================================================

    public sealed record VipState(
        bool IsVip,
        int VipTier,
        DateTime? VipExpiresUtc,
        int VipDaysRemaining,
        int VipPackageId,
        int VipDiscountPct,
        int VipOnlineMultiplier,
        int VipCheckinBonusOp,
        int VipCheckinBonusEp);

    static string GetThaiWeeklyKey(DateTime thaiToday)
        => $"{ISOWeek.GetYear(thaiToday)}-W{ISOWeek.GetWeekOfYear(thaiToday):D2}";

    static VipState BuildVipStateFromWalletRow(Dictionary<string, object?> row)
    {
        DateTime? exp = row.TryGetValue("VipExpiresUtc", out var ev) && ev is DateTime dt
            ? DateTime.SpecifyKind(dt, DateTimeKind.Utc)
            : null;
        bool active = exp.HasValue && exp.Value > DateTime.UtcNow;
        if (!active)
        {
            return new VipState(false, 0, exp, 0, 0, 0, 1, 0, 0);
        }
        int daysRem = Math.Max(1, (int)Math.Ceiling((exp!.Value - DateTime.UtcNow).TotalDays));
        int tier = row.TryGetValue("VipTier", out var tv) && tv != null ? Convert.ToInt32(tv) : 1;
        int pkgId = row.TryGetValue("VipPackageId", out var pv) && pv != null ? Convert.ToInt32(pv) : 0;
        int disc = row.TryGetValue("VipDiscountPct", out var dv) && dv != null ? Math.Clamp(Convert.ToInt32(dv), 0, 80) : 0;
        int mult = row.TryGetValue("VipOnlineMultiplier", out var mv) && mv != null ? Math.Clamp(Convert.ToInt32(mv), 1, 10) : 1;
        int bonOp = row.TryGetValue("VipCheckinBonusOp", out var bov) && bov != null ? Math.Max(0, Convert.ToInt32(bov)) : 0;
        int bonEp = row.TryGetValue("VipCheckinBonusEp", out var bev) && bev != null ? Math.Max(0, Convert.ToInt32(bev)) : 0;
        return new VipState(true, Math.Max(1, tier), exp, daysRem, pkgId, disc, mult, bonOp, bonEp);
    }

    async Task<VipState> GetActiveVipStatusInternal(SqlConnection c, SqlTransaction? tx, int memberPropId)
    {
        using var q = Cmd(c,
            $"SELECT VipTier,VipExpiresUtc,VipPackageId,VipDiscountPct,VipOnlineMultiplier,VipCheckinBonusOp,VipCheckinBonusEp FROM {W}PlayerWallets " +
            (tx != null ? "WITH(UPDLOCK,HOLDLOCK) " : "") + "WHERE MemberPropId=@id",
            tx, P("@id", memberPropId, SqlDbType.Int));
        var rows = await Rows(q);
        return rows.Count == 1 ? BuildVipStateFromWalletRow(rows[0]) : new VipState(false, 0, null, 0, 0, 0, 1, 0, 0);
    }

    async Task<int> CreditEventPointsInternal(SqlConnection c, SqlTransaction tx, int memberPropId, string loginId, int deltaEventPoints, string kind, string refId, string note)
    {
        await EnsureWallet(c, tx, memberPropId, loginId);
        using var wq = Cmd(c, $"SELECT EventPoints FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@id", tx, P("@id", memberPropId, SqlDbType.Int));
        int current = Convert.ToInt32(await wq.ExecuteScalarAsync() ?? 0);
        long next = (long)current + deltaEventPoints;
        if (next < 0 || next > int.MaxValue) throw new ApiError(409, "แต้มกิจกรรม (EP) ไม่เพียงพอหรือเกินขอบเขต");
        int balance = (int)next;
        using (var uq = Cmd(c, $"UPDATE {W}PlayerWallets SET EventPoints=@bal,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@id", tx,
            P("@bal", balance, SqlDbType.Int), P("@id", memberPropId, SqlDbType.Int)))
        {
            await uq.ExecuteNonQueryAsync();
        }
        using (var lq = Cmd(c, $"INSERT {W}PointLedger(MemberPropId,LoginId,DeltaPoints,BalanceAfter,Kind,RefId,Note,CreatedUtc) VALUES(@mid,@lid,@delta,@bal,@kind,@ref,@note,GETUTCDATE())", tx,
            P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
            P("@delta", deltaEventPoints, SqlDbType.Int), P("@bal", balance, SqlDbType.Int),
            P("@kind", kind, SqlDbType.VarChar, 32), P("@ref", refId, SqlDbType.VarChar, 64),
            P("@note", note[..Math.Min(250, note.Length)], SqlDbType.NVarChar, 250)))
        {
            await lq.ExecuteNonQueryAsync();
        }
        return balance;
    }

    async Task<List<object>> GetPublicVipPackagesInternal(SqlConnection c)
    {
        var rows = await Rows(Cmd(c, $"SELECT PackageId,Title,Description,DurationDays,PricePoints,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp,SortOrder FROM {W}VipPackages WHERE Enabled=1 ORDER BY SortOrder,PackageId"));
        return rows.Select(r => (object)new
        {
            packageId = Convert.ToInt32(r["PackageId"]),
            title = r["Title"]?.ToString() ?? "",
            description = r["Description"]?.ToString() ?? "",
            durationDays = Convert.ToInt32(r["DurationDays"]),
            pricePoints = Convert.ToInt32(r["PricePoints"]),
            mallDiscountPct = Convert.ToInt32(r["MallDiscountPct"] ?? 0),
            onlineMultiplier = Convert.ToInt32(r["OnlineMultiplier"] ?? 2),
            checkinBonusOp = Convert.ToInt32(r["CheckinBonusOp"] ?? 0),
            checkinBonusEp = Convert.ToInt32(r["CheckinBonusEp"] ?? 0)
        }).ToList();
    }

    public async Task<object> GetVipState(int memberPropId, string loginId)
    {
        using var c = await Open();
        await EnsureWallet(c, null, memberPropId, loginId);
        var vip = await GetActiveVipStatusInternal(c, null, memberPropId);
        var vipPackages = await GetPublicVipPackagesInternal(c);
        return new
        {
            isVip = vip.IsVip,
            vipTier = vip.VipTier,
            vipExpiresUtc = vip.VipExpiresUtc,
            vipDaysRemaining = vip.VipDaysRemaining,
            vipPackageId = vip.VipPackageId,
            vipDiscountPct = vip.VipDiscountPct,
            vipOnlineMultiplier = vip.VipOnlineMultiplier,
            vipCheckinBonusOp = vip.VipCheckinBonusOp,
            vipCheckinBonusEp = vip.VipCheckinBonusEp,
            vipPackages
        };
    }

    public async Task<object> BuyVipPackage(int memberPropId, string loginId, int packageId)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var pq = Cmd(c, $"SELECT PackageId,Title,DurationDays,PricePoints,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp,Enabled FROM {W}VipPackages WITH(HOLDLOCK) WHERE PackageId=@pid", tx, P("@pid", packageId, SqlDbType.Int));
            var pRows = await Rows(pq);
            if (pRows.Count != 1 || !Convert.ToBoolean(pRows[0]["Enabled"]))
                throw new ApiError(404, "ไม่พบแพ็กเกจ VIP นี้หรือปิดขายชั่วคราว");
            var pkg = pRows[0];
            string title = pkg["Title"]?.ToString() ?? $"VIP #{packageId}";
            int days = Convert.ToInt32(pkg["DurationDays"]);
            int price = Convert.ToInt32(pkg["PricePoints"]);
            int disc = Convert.ToInt32(pkg["MallDiscountPct"] ?? 0);
            int mult = Convert.ToInt32(pkg["OnlineMultiplier"] ?? 2);
            int bonOp = Convert.ToInt32(pkg["CheckinBonusOp"] ?? 0);
            int bonEp = Convert.ToInt32(pkg["CheckinBonusEp"] ?? 0);

            string refId = $"VIP-{packageId}-{DateTime.UtcNow:yyyyMMddHHmmss}";
            int balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, -price, 0, "vip_buy", refId, $"ซื้อแพ็กเกจ {title} ({days} วัน)");

            using (var upd = Cmd(c,
                $"UPDATE {W}PlayerWallets SET VipTier=1,VipPackageId=@pid,VipDiscountPct=@disc,VipOnlineMultiplier=@mult,VipCheckinBonusOp=@bop,VipCheckinBonusEp=@bep," +
                $"VipExpiresUtc=DATEADD(day,@days,CASE WHEN VipExpiresUtc IS NOT NULL AND VipExpiresUtc>GETUTCDATE() THEN VipExpiresUtc ELSE GETUTCDATE() END),UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@mid",
                tx,
                P("@pid", packageId, SqlDbType.Int), P("@disc", disc, SqlDbType.Int), P("@mult", mult, SqlDbType.Int),
                P("@bop", bonOp, SqlDbType.Int), P("@bep", bonEp, SqlDbType.Int),
                P("@days", days, SqlDbType.Int), P("@mid", memberPropId, SqlDbType.Int)))
            {
                await upd.ExecuteNonQueryAsync();
            }

            var vip = await GetActiveVipStatusInternal(c, tx, memberPropId);
            tx.Commit();
            return new
            {
                packageId,
                title,
                durationDays = days,
                pricePoints = price,
                pointsBalance = balanceAfter,
                isVip = vip.IsVip,
                vipExpiresUtc = vip.VipExpiresUtc,
                vipDaysRemaining = vip.VipDaysRemaining,
                vipDiscountPct = vip.VipDiscountPct,
                vipOnlineMultiplier = vip.VipOnlineMultiplier,
                vipCheckinBonusOp = vip.VipCheckinBonusOp,
                vipCheckinBonusEp = vip.VipCheckinBonusEp,
                message = $"เปิดใช้งาน {title} สำเร็จ! (เหลืออายุ VIP {vip.VipDaysRemaining} วัน)"
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> AdminGrantVip(AdminVipGrantRequest r, Actor actor)
    {
        Reason(r.Reason);
        GameLogin(r.LoginId);
        if (r.Days < 0 || r.Days > 3650) throw new ApiError(400, "จำนวนวัน VIP ต้องอยู่ระหว่าง 0–3650 (0 = ยกเลิก VIP)");

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var mq = Cmd(c, $"SELECT propid,id_loginid FROM {M}chr_log_info WHERE id_loginid=@login", tx, P("@login", r.LoginId, SqlDbType.VarChar, 16));
            var mrows = await Rows(mq);
            if (mrows.Count != 1) throw new ApiError(404, "ไม่พบบัญชีผู้เล่นนี้");
            int memId = Convert.ToInt32(mrows[0]["propid"]);
            string loginId = mrows[0]["id_loginid"]!.ToString()!;
            await EnsureWallet(c, tx, memId, loginId);

            if (r.Days == 0)
            {
                using var rev = Cmd(c,
                    $"UPDATE {W}PlayerWallets SET VipTier=0,VipExpiresUtc=NULL,VipPackageId=NULL,VipDiscountPct=0,VipOnlineMultiplier=1,VipCheckinBonusOp=0,VipCheckinBonusEp=0,UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@mid",
                    tx, P("@mid", memId, SqlDbType.Int));
                await rev.ExecuteNonQueryAsync();
                await Audit(c, tx, actor, "vip.revoke", loginId, r.Reason.Trim(), null, new { memId, days = 0 });
                tx.Commit();
                return new { loginId, isVip = false, vipDaysRemaining = 0, message = $"ยกเลิกสิทธิ์ VIP ของ {loginId} แล้ว" };
            }

            int disc = 10, mult = 2, bonOp = 20, bonEp = 5;
            int? pkgId = r.PackageId;
            if (pkgId.HasValue && pkgId.Value > 0)
            {
                using var pq = Cmd(c, $"SELECT PackageId,MallDiscountPct,OnlineMultiplier,CheckinBonusOp,CheckinBonusEp FROM {W}VipPackages WHERE PackageId=@pid", tx, P("@pid", pkgId.Value, SqlDbType.Int));
                var prows = await Rows(pq);
                if (prows.Count != 1) throw new ApiError(404, "ไม่พบแพ็กเกจ VIP ที่ระบุ");
                disc = Convert.ToInt32(prows[0]["MallDiscountPct"] ?? 10);
                mult = Convert.ToInt32(prows[0]["OnlineMultiplier"] ?? 2);
                bonOp = Convert.ToInt32(prows[0]["CheckinBonusOp"] ?? 20);
                bonEp = Convert.ToInt32(prows[0]["CheckinBonusEp"] ?? 5);
            }

            using (var upd = Cmd(c,
                $"UPDATE {W}PlayerWallets SET VipTier=1,VipPackageId=@pid,VipDiscountPct=@disc,VipOnlineMultiplier=@mult,VipCheckinBonusOp=@bop,VipCheckinBonusEp=@bep," +
                $"VipExpiresUtc=DATEADD(day,@days,CASE WHEN VipExpiresUtc IS NOT NULL AND VipExpiresUtc>GETUTCDATE() THEN VipExpiresUtc ELSE GETUTCDATE() END),UpdatedUtc=GETUTCDATE() WHERE MemberPropId=@mid",
                tx,
                P("@pid", pkgId, SqlDbType.Int), P("@disc", disc, SqlDbType.Int), P("@mult", mult, SqlDbType.Int),
                P("@bop", bonOp, SqlDbType.Int), P("@bep", bonEp, SqlDbType.Int),
                P("@days", r.Days, SqlDbType.Int), P("@mid", memId, SqlDbType.Int)))
            {
                await upd.ExecuteNonQueryAsync();
            }

            var vip = await GetActiveVipStatusInternal(c, tx, memId);
            await Audit(c, tx, actor, "vip.grant", loginId, r.Reason.Trim(), null, new { memId, r.Days, pkgId, vip.VipExpiresUtc });
            tx.Commit();
            return new { loginId, isVip = vip.IsVip, vipExpiresUtc = vip.VipExpiresUtc, vipDaysRemaining = vip.VipDaysRemaining, message = $"มอบสิทธิ์ VIP ให้ {loginId} จำนวน {r.Days} วันแล้ว" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    async Task<List<object>> GetCraftCatalogInternal(SqlConnection c)
    {
        var rows = await Rows(Cmd(c, $"SELECT RecipeId,Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,SortOrder FROM {W}CraftRecipes WHERE Enabled=1 ORDER BY SortOrder,RecipeId"));
        var allItemIds = new HashSet<int>();
        foreach (var r in rows)
        {
            allItemIds.Add(Convert.ToInt32(r["ResultItemId"]));
            foreach (var m in TryParseBundle(r["MaterialsJson"]?.ToString())) allItemIds.Add(m.ItemId);
        }
        var names = await ResolveItemNamesBatch(c, null, allItemIds);
        return rows.Select(r =>
        {
            int resId = Convert.ToInt32(r["ResultItemId"]);
            var mats = TryParseBundle(r["MaterialsJson"]?.ToString());
            return (object)new
            {
                recipeId = Convert.ToInt32(r["RecipeId"]),
                category = r["Category"]?.ToString() ?? "etc",
                title = r["Title"]?.ToString() ?? "",
                description = r["Description"]?.ToString() ?? "",
                resultItemId = resId,
                resultItemName = names.GetValueOrDefault(resId, $"Item #{resId}"),
                resultCount = Convert.ToInt32(r["ResultCount"] ?? 1),
                materials = mats.Select(m => new { itemId = m.ItemId, count = m.Count, label = string.IsNullOrWhiteSpace(m.Label) ? names.GetValueOrDefault(m.ItemId, $"Item #{m.ItemId}") : m.Label }),
                costPoints = Convert.ToInt32(r["CostPoints"] ?? 0),
                costOnlinePoints = Convert.ToInt32(r["CostOnlinePoints"] ?? 0),
                costEventPoints = Convert.ToInt32(r["CostEventPoints"] ?? 0),
                successRatePct = Convert.ToInt32(r["SuccessRatePct"] ?? 100),
                keepMaterialsOnFail = Convert.ToBoolean(r["KeepMaterialsOnFail"])
            };
        }).ToList();
    }

    async Task<Dictionary<int, string>> ResolveItemNamesBatch(SqlConnection c, SqlTransaction? tx, IEnumerable<int> ids)
    {
        var distinct = ids.Where(id => id > 0).Distinct().ToList();
        var map = new Dictionary<int, string>();
        if (distinct.Count == 0) return map;
        foreach (var chunk in distinct.Chunk(100))
        {
            var ps = chunk.Select((id, idx) => P($"@nm{idx}", id, SqlDbType.Int)).ToArray();
            using var q = Cmd(c, $"SELECT ItemID, RTRIM(ItemName) AS ItemName FROM {G}iteminfo WHERE ItemID IN ({string.Join(",", ps.Select(p => p.ParameterName))})", tx, ps);
            foreach (var r in await Rows(q))
            {
                int iid = Convert.ToInt32(r["ItemID"]);
                map.TryAdd(iid, ThaiItemNames.Resolve(iid, r["ItemName"]?.ToString()));
            }
        }
        return map;
    }

    async Task<List<Dictionary<string, object?>>> GetMemberCraftLogsInternal(SqlConnection c, int memberPropId)
    {
        using var q = Cmd(c, $"SELECT TOP 25 LogId,CharPropId,CharName,RecipeId,Title,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,Succeeded,KeptMaterials,DeliveryMode,CreatedUtc FROM {W}CraftLogs WHERE MemberPropId=@mid ORDER BY LogId DESC", null, P("@mid", memberPropId, SqlDbType.Int));
        return await Rows(q);
    }

    public async Task<object> GetCraftCatalog()
    {
        using var c = await Open();
        return new { recipes = await GetCraftCatalogInternal(c) };
    }

    public async Task<object> ExecuteCraft(int memberPropId, string loginId, int recipeId, int charPropId, bool useWarehouseMaterials, string clientIp)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var rq = Cmd(c, $"SELECT RecipeId,Title,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled FROM {W}CraftRecipes WITH(HOLDLOCK) WHERE RecipeId=@rid", tx, P("@rid", recipeId, SqlDbType.Int));
            var rRows = await Rows(rq);
            if (rRows.Count != 1 || !Convert.ToBoolean(rRows[0]["Enabled"]))
                throw new ApiError(404, "ไม่พบสูตรคราฟต์นี้หรือปิดใช้งานแล้ว");
            var rec = rRows[0];
            string title = rec["Title"]?.ToString() ?? $"Craft #{recipeId}";
            int resItemId = Convert.ToInt32(rec["ResultItemId"]);
            int resCount = Convert.ToInt32(rec["ResultCount"]);
            int costPt = Convert.ToInt32(rec["CostPoints"] ?? 0);
            int costOp = Convert.ToInt32(rec["CostOnlinePoints"] ?? 0);
            int costEp = Convert.ToInt32(rec["CostEventPoints"] ?? 0);
            int successRate = Math.Clamp(Convert.ToInt32(rec["SuccessRatePct"] ?? 100), 1, 100);
            bool keepMaterialsOnFail = Convert.ToBoolean(rec["KeepMaterialsOnFail"]);
            var materials = ParseAndValidateBundle(rec["MaterialsJson"]?.ToString() ?? "[]");
            var resDef = await ItemDefinition(resItemId, c, tx);
            string resItemName = ThaiItemNames.Resolve(resItemId, resDef["ItemName"]?.ToString());
            int resMaxCount = Math.Clamp(Convert.ToInt32(resDef["maxcount"]), 1, 255);
            if ((resMaxCount == 1 && resCount > 36) || ((resCount + resMaxCount - 1) / resMaxCount > 36))
                throw new ApiError(409, "จำนวนไอเทมผลลัพธ์เกินขีดจำกัดการส่งเข้าตัวละคร (สูงสุด 36 รายการ)");

            using var cq = Cmd(c, $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName, c.used FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.charPropID=@cid", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
            var cRows = await Rows(cq);
            if (cRows.Count != 1) throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");
            if (Convert.ToInt32(cRows[0]["used"]) != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
            string charName = (cRows[0]["charName"]?.ToString() ?? "").Trim();

            using var wq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,EventPoints FROM {W}PlayerWallets WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var wRow = (await Rows(wq))[0];
            if (Convert.ToInt32(wRow["PointsBalance"] ?? 0) < costPt) throw new ApiError(409, $"พอยต์ (Pt) ไม่พอ ต้องใช้ {costPt:N0} Pt");
            if (Convert.ToInt32(wRow["OnlinePoints"] ?? 0) < costOp) throw new ApiError(409, $"แต้มออนไลน์ (OP) ไม่พอ ต้องใช้ {costOp:N0} OP");
            if (Convert.ToInt32(wRow["EventPoints"] ?? 0) < costEp) throw new ApiError(409, $"แต้มกิจกรรม (EP) ไม่พอ ต้องใช้ {costEp:N0} EP");

            // Required material counts aggregated by ItemId
            var requiredMap = new Dictionary<int, int>();
            foreach (var m in materials)
            {
                requiredMap[m.ItemId] = requiredMap.GetValueOrDefault(m.ItemId) + m.Count;
            }

            // Lock pending PlayerInbox rows and check aggregate material coverage
            using var iq = Cmd(c, $"SELECT InboxId,Title,ItemsJson FROM {W}PlayerInbox WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid AND Status='pending' ORDER BY InboxId ASC", tx, P("@mid", memberPropId, SqlDbType.Int));
            var pendingInboxRows = await Rows(iq);
            var inboxHave = new Dictionary<int, int>();
            var parsedInbox = new List<(long InboxId, string OrigTitle, List<BundleItem> Items)>();
            foreach (var ir in pendingInboxRows)
            {
                var itemsList = TryParseBundle(ir["ItemsJson"]?.ToString());
                foreach (var it in itemsList) inboxHave[it.ItemId] = inboxHave.GetValueOrDefault(it.ItemId) + it.Count;
                parsedInbox.Add((Convert.ToInt64(ir["InboxId"]), ir["Title"]?.ToString() ?? "", itemsList));
            }
            bool inboxCovers = requiredMap.All(kv => inboxHave.GetValueOrDefault(kv.Key) >= kv.Value);

            string sourceMode;
            PackedRow? packedRow = null;
            if (!useWarehouseMaterials && inboxCovers)
            {
                sourceMode = "inbox";
            }
            else
            {
                if (s.GameRunning())
                    throw new ApiError(409, "เซิร์ฟเวอร์เกมกำลังเปิดอยู่ ไม่สามารถหักวัตถุดิบจากคลังในเกมโดยตรงได้ กรุณามีวัตถุดิบในกล่องของขวัญเว็บ (Inbox)");
                await ExclusivePacked(c, tx);
                packedRow = await ReadPacked(charPropId, c, tx);
                if (packedRow.Used != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
                var whData = packedRow.Fields["titem_"];
                var whHave = new Dictionary<int, int>();
                for (int sl = 0; sl < 12; sl++)
                {
                    int iid = PackedCodec.Word(whData, sl * 60);
                    int cnt = PackedCodec.Word(whData, sl * 60 + 56);
                    if (iid > 0 && cnt > 0) whHave[iid] = whHave.GetValueOrDefault(iid) + cnt;
                }
                bool whCovers = requiredMap.All(kv => whHave.GetValueOrDefault(kv.Key) >= kv.Value);
                if (!whCovers)
                    throw new ApiError(409, useWarehouseMaterials
                        ? "วัตถุดิบในคลังส่วนตัว (Warehouse) ไม่เพียงพอสำหรับสูตรคราฟต์นี้"
                        : "วัตถุดิบในกล่องของขวัญเว็บ (Inbox) และคลังส่วนตัวไม่เพียงพอสำหรับสูตรคราฟต์นี้");
                sourceMode = "warehouse";
            }

            // Roll RNG BEFORE mutating materials
            bool succeeded = RandomNumberGenerator.GetInt32(100) < successRate;

            // Always deduct currency fees
            string refId = $"CRAFT-{recipeId}-{DateTime.UtcNow:yyyyMMddHHmmss}";
            if (costPt > 0) await CreditWalletInternal(c, tx, memberPropId, loginId, -costPt, 0, "craft", refId, $"ค่าคราฟต์: {title}");
            if (costOp > 0) await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, -costOp, "craft_op", refId, $"ค่าคราฟต์: {title}");
            if (costEp > 0) await CreditEventPointsInternal(c, tx, memberPropId, loginId, -costEp, "craft_ep", refId, $"ค่าคราฟต์: {title}");

            bool keptMaterials = !succeeded && keepMaterialsOnFail;
            if (!keptMaterials)
            {
                if (sourceMode == "inbox")
                {
                    var remainingNeed = new Dictionary<int, int>(requiredMap);
                    foreach (var rowTuple in parsedInbox)
                    {
                        bool touched = false;
                        var nextItems = new List<BundleItem>();
                        foreach (var it in rowTuple.Items)
                        {
                            int need = remainingNeed.GetValueOrDefault(it.ItemId);
                            if (need > 0)
                            {
                                touched = true;
                                int take = Math.Min(need, it.Count);
                                remainingNeed[it.ItemId] = need - take;
                                int left = it.Count - take;
                                if (left > 0) nextItems.Add(it with { Count = left });
                            }
                            else
                            {
                                nextItems.Add(it);
                            }
                        }
                        if (!touched) continue;
                        if (nextItems.Count == 0)
                        {
                            string sum = $"ใช้เป็นวัตถุดิบคราฟต์: {title}";
                            if (sum.Length > 390) sum = sum[..390];
                            using var mark = Cmd(c, $"UPDATE {W}PlayerInbox SET Status='delivered',TargetCharId=@cid,TargetCharName=@cname,DeliverySummary=@sum,DeliveredUtc=GETUTCDATE() WHERE InboxId=@id AND Status='pending'", tx,
                                P("@cid", charPropId, SqlDbType.Int), P("@cname", charName, SqlDbType.NVarChar, 32),
                                P("@sum", sum, SqlDbType.NVarChar, 400), P("@id", rowTuple.InboxId, SqlDbType.BigInt));
                            await mark.ExecuteNonQueryAsync();
                        }
                        else
                        {
                            using var updInb = Cmd(c, $"UPDATE {W}PlayerInbox SET ItemsJson=@json WHERE InboxId=@id AND Status='pending'", tx,
                                P("@json", JsonSerializer.Serialize(nextItems), SqlDbType.NVarChar, -1), P("@id", rowTuple.InboxId, SqlDbType.BigInt));
                            await updInb.ExecuteNonQueryAsync();
                        }
                    }
                }
                else if (packedRow != null)
                {
                    if (s.GameRunning(bypassCache: true))
                        throw new ApiError(409, "เซิร์ฟเวอร์เกมเริ่มทำงานระหว่างคราฟต์ จึงยกเลิกรายการ");
                    var before = packedRow.Scope("inventory").ToDictionary(x => x.Key, x => x.Value.ToArray());
                    var whData = packedRow.Fields["titem_"];
                    var remainingNeed = new Dictionary<int, int>(requiredMap);
                    for (int sl = 0; sl < 12; sl++)
                    {
                        int off = sl * 60;
                        int iid = PackedCodec.Word(whData, off);
                        if (iid == 0) continue;
                        int need = remainingNeed.GetValueOrDefault(iid);
                        if (need <= 0) continue;
                        int cnt = PackedCodec.Word(whData, off + 56);
                        int take = Math.Min(need, cnt);
                        remainingNeed[iid] = need - take;
                        int left = cnt - take;
                        if (left <= 0) Array.Clear(whData, off, 60);
                        else PackedCodec.Word(whData, off + 56, left);
                    }
                    await SavePacked(c, tx, packedRow, "inventory", before,
                        new Actor(0, ("p:" + loginId)[..Math.Min(32, ("p:" + loginId).Length)], "player", clientIp),
                        "craft.consume", $"Craft #{recipeId}: {title}");
                }
            }

            string deliveryMode = "none";
            long? resultInboxId = null;
            if (succeeded)
            {
                if (s.GameRunning() && await HasItemToGameTable(c, tx))
                {
                    int servGroup = await ResolveMileageServGroup(c, tx);
                    bool hasGiftBox42502 = false;
                    try
                    {
                        using var bq = Cmd(c, $"SELECT COUNT(*) FROM {G}iteminfo WHERE ItemID=42502", tx);
                        hasGiftBox42502 = Convert.ToInt32(await bq.ExecuteScalarAsync()) > 0;
                    }
                    catch { hasGiftBox42502 = false; }

                    int max = Math.Clamp(Convert.ToInt32(resDef["maxcount"]), 1, 255);
                    var toInsert = new List<(int ItemId, int InItemId, int InItemCnt)>();
                    if (resCount == 1) toInsert.Add((resItemId, 0, 0));
                    else if (resCount > 10 && hasGiftBox42502 && max >= 2)
                    {
                        int left = resCount;
                        while (left > 0)
                        {
                            int chunk = Math.Min(left, max);
                            left -= chunk;
                            toInsert.Add((42502, resItemId, chunk));
                        }
                    }
                    else
                    {
                        for (int k = 0; k < resCount; k++) toInsert.Add((resItemId, 0, 0));
                    }
                    if (toInsert.Count > 36)
                        throw new ApiError(409, "จำนวนไอเทมผลลัพธ์เกินขีดจำกัดการส่งขณะเซิร์ฟเวอร์เปิด (สูงสุด 36 รายการ)");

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
                    foreach (var entry in toInsert)
                    {
                        if (idxIsIdentity)
                        {
                            using var ins = Cmd(c,
                                $"INSERT INTO {M}Item_to_Game(recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                                "VALUES(@rcid,@rname,@rserv,@rlid,@iid,@inid,@incnt,0,'CRAFT',@rserv,'CRAFT',0)",
                                tx,
                                P("@rcid", charPropId, SqlDbType.Int), P("@rname", safeCharName, SqlDbType.VarChar, 16),
                                P("@rserv", servGroup, SqlDbType.Int), P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                                P("@iid", entry.ItemId, SqlDbType.Int), P("@inid", entry.InItemId, SqlDbType.Int),
                                P("@incnt", entry.InItemCnt, SqlDbType.Int));
                            await ins.ExecuteNonQueryAsync();
                        }
                        else
                        {
                            nextManualIdx++;
                            using var ins = Cmd(c,
                                $"INSERT INTO {M}Item_to_Game(idx,recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                                "VALUES(@idx,@rcid,@rname,@rserv,@rlid,@iid,@inid,@incnt,0,'CRAFT',@rserv,'CRAFT',0)",
                                tx,
                                P("@idx", nextManualIdx, SqlDbType.Int),
                                P("@rcid", charPropId, SqlDbType.Int), P("@rname", safeCharName, SqlDbType.VarChar, 16),
                                P("@rserv", servGroup, SqlDbType.Int), P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                                P("@iid", entry.ItemId, SqlDbType.Int), P("@inid", entry.InItemId, SqlDbType.Int),
                                P("@incnt", entry.InItemCnt, SqlDbType.Int));
                            await ins.ExecuteNonQueryAsync();
                        }
                    }
                    deliveryMode = "online_instant";
                }
                else
                {
                    var resultBundle = new List<BundleItem> { new(resItemId, resCount, resItemName) };
                    string inbTitle = $"[คราฟต์] {resItemName} x{resCount}";
                    if (inbTitle.Length > 120) inbTitle = inbTitle[..120];
                    using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'craft',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                        P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                        P("@ref", refId, SqlDbType.VarChar, 64), P("@title", inbTitle, SqlDbType.NVarChar, 120),
                        P("@json", JsonSerializer.Serialize(resultBundle), SqlDbType.NVarChar, -1));
                    resultInboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
                    deliveryMode = "inbox";
                }
            }

            using (var log = Cmd(c,
                $"INSERT {W}CraftLogs(MemberPropId,LoginId,CharPropId,CharName,RecipeId,Title,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,Succeeded,KeptMaterials,DeliveryMode,CreatedUtc) " +
                "VALUES(@mid,@lid,@cid,@cname,@rid,@title,@cp,@co,@ce,@rate,@suc,@kept,@mode,GETUTCDATE())",
                tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@cid", charPropId, SqlDbType.Int), P("@cname", charName, SqlDbType.NVarChar, 32),
                P("@rid", recipeId, SqlDbType.Int), P("@title", title[..Math.Min(100, title.Length)], SqlDbType.NVarChar, 100),
                P("@cp", costPt, SqlDbType.Int), P("@co", costOp, SqlDbType.Int), P("@ce", costEp, SqlDbType.Int),
                P("@rate", successRate, SqlDbType.Int), P("@suc", succeeded, SqlDbType.Bit),
                P("@kept", keptMaterials, SqlDbType.Bit), P("@mode", deliveryMode, SqlDbType.VarChar, 24)))
            {
                await log.ExecuteNonQueryAsync();
            }

            using var bwq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var bwr = (await Rows(bwq))[0];
            tx.Commit();

            string msg = succeeded
                ? (deliveryMode == "online_instant"
                    ? $"คราฟต์ {resItemName} x{resCount} สำเร็จ! ส่งเข้าตัวละคร {charName} ออนไลน์ทันทีแล้ว"
                    : $"คราฟต์ {resItemName} x{resCount} สำเร็จ! ส่งเข้ากล่องของขวัญ (Inbox) แล้ว")
                : (keptMaterials
                    ? $"คราฟต์ไม่สำเร็จ ({successRate}%) — วัตถุดิบคงอยู่ครบ (หักเฉพาะค่าธรรมเนียม)"
                    : $"คราฟต์ไม่สำเร็จ ({successRate}%) — วัตถุดิบและค่าธรรมเนียมถูกใช้ไปแล้ว");

            return new
            {
                succeeded,
                keptMaterials,
                deliveryMode,
                inboxId = resultInboxId,
                recipeId,
                resultItemId = resItemId,
                resultItemName = resItemName,
                resultCount = resCount,
                pointsBalance = Convert.ToInt32(bwr["PointsBalance"] ?? 0),
                onlinePoints = Convert.ToInt32(bwr["OnlinePoints"] ?? 0),
                eventPoints = Convert.ToInt32(bwr["EventPoints"] ?? 0),
                message = msg
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<int> SaveCraftRecipe(CraftRecipeUpsert r, Actor actor)
    {
        Reason(r.Reason);
        string cat = (r.Category ?? "").Trim().ToLowerInvariant();
        if (cat is not ("weapon" or "costume" or "vehicle" or "rare" or "etc"))
            throw new ApiError(400, "หมวดหมู่คราฟต์ไม่ถูกต้อง (weapon, costume, vehicle, rare, etc)");
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อสูตรคราฟต์ต้องยาว 1–100 ตัวอักษร");
        if (r.ResultCount is < 1 or > 255) throw new ApiError(400, "จำนวนผลลัพธ์ต้องอยู่ระหว่าง 1–255");
        if (r.CostPoints is < 0 or > 10000000 || r.CostOnlinePoints is < 0 or > 10000000 || r.CostEventPoints is < 0 or > 10000000)
            throw new ApiError(400, "ค่าธรรมเนียมคราฟต์ไม่ถูกต้อง");
        if (r.SuccessRatePct is < 1 or > 100) throw new ApiError(400, "อัตราสำเร็จต้องอยู่ระหว่าง 1–100%");
        ValidateBundleList(r.Materials);
        string desc = (r.Description ?? "").Trim();
        if (desc.Length > 300) desc = desc[..300];
        string matJson = JsonSerializer.Serialize(r.Materials);

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            var resDef = await ItemDefinition(r.ResultItemId, c, tx);
            int resMax = Math.Clamp(Convert.ToInt32(resDef["maxcount"]), 1, 255);
            if (resMax == 1 && r.ResultCount > 12)
                throw new ApiError(400, "ไอเทมที่ไม่ซ้อนกัน (maxcount = 1) คราฟต์ได้ไม่เกิน 12 ชิ้นต่อสูตร");
            if ((r.ResultCount + resMax - 1) / resMax > 36)
                throw new ApiError(400, "จำนวนผลลัพธ์เกินขีดจำกัดการส่งเข้าตัวละคร (สูงสุด 36 รายการ)");
            foreach (var m in r.Materials) await ItemDefinition(m.ItemId, c, tx);
            int id;
            if (r.RecipeId == null)
            {
                using var ins = Cmd(c,
                    $"INSERT {W}CraftRecipes(Category,Title,Description,ResultItemId,ResultCount,MaterialsJson,CostPoints,CostOnlinePoints,CostEventPoints,SuccessRatePct,KeepMaterialsOnFail,Enabled,SortOrder,CreatedUtc) " +
                    "VALUES(@cat,@title,@desc,@rid,@rcnt,@mat,@cp,@co,@ce,@rate,@keep,@en,@sort,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@cat", cat, SqlDbType.VarChar, 24), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", desc, SqlDbType.NVarChar, 300), P("@rid", r.ResultItemId, SqlDbType.Int),
                    P("@rcnt", r.ResultCount, SqlDbType.Int), P("@mat", matJson, SqlDbType.NVarChar, -1),
                    P("@cp", r.CostPoints, SqlDbType.Int), P("@co", r.CostOnlinePoints, SqlDbType.Int),
                    P("@ce", r.CostEventPoints, SqlDbType.Int), P("@rate", r.SuccessRatePct, SqlDbType.Int),
                    P("@keep", r.KeepMaterialsOnFail, SqlDbType.Bit), P("@en", r.Enabled, SqlDbType.Bit),
                    P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.RecipeId.Value;
                using var upd = Cmd(c,
                    $"UPDATE {W}CraftRecipes SET Category=@cat,Title=@title,Description=@desc,ResultItemId=@rid,ResultCount=@rcnt,MaterialsJson=@mat,CostPoints=@cp,CostOnlinePoints=@co,CostEventPoints=@ce,SuccessRatePct=@rate,KeepMaterialsOnFail=@keep,Enabled=@en,SortOrder=@sort WHERE RecipeId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@cat", cat, SqlDbType.VarChar, 24), P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100),
                    P("@desc", desc, SqlDbType.NVarChar, 300), P("@rid", r.ResultItemId, SqlDbType.Int),
                    P("@rcnt", r.ResultCount, SqlDbType.Int), P("@mat", matJson, SqlDbType.NVarChar, -1),
                    P("@cp", r.CostPoints, SqlDbType.Int), P("@co", r.CostOnlinePoints, SqlDbType.Int),
                    P("@ce", r.CostEventPoints, SqlDbType.Int), P("@rate", r.SuccessRatePct, SqlDbType.Int),
                    P("@keep", r.KeepMaterialsOnFail, SqlDbType.Bit), P("@en", r.Enabled, SqlDbType.Bit),
                    P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบสูตรคราฟต์นี้");
            }
            await Audit(c, tx, actor, r.RecipeId == null ? "craft.create" : "craft.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteCraftRecipe(int recipeId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}CraftRecipes WHERE RecipeId=@id", tx, P("@id", recipeId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบสูตรคราฟต์นี้");
            await Audit(c, tx, actor, "craft.delete", recipeId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> GetMissionsForMember(int memberPropId, string loginId)
    {
        using var c = await Open();
        await EnsureWallet(c, null, memberPropId, loginId);
        return await GetMissionsForMemberInternal(c, null, memberPropId);
    }

    async Task<List<object>> GetMissionsForMemberInternal(SqlConnection c, SqlTransaction? tx, int memberPropId)
    {
        var thaiNow = DateTime.UtcNow.AddHours(7);
        var thaiToday = thaiNow.Date;
        string dailyKey = thaiToday.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture);
        int isoYear = ISOWeek.GetYear(thaiToday);
        int isoWeek = ISOWeek.GetWeekOfYear(thaiToday);
        string weeklyKey = $"{isoYear}-W{isoWeek:D2}";
        DateTime dailyStartLocal = thaiToday;
        DateTime dailyEndLocal = thaiToday.AddDays(1);
        DateTime weeklyStartLocal = ISOWeek.ToDateTime(isoYear, isoWeek, DayOfWeek.Monday);
        DateTime weeklyEndLocal = weeklyStartLocal.AddDays(7);
        DateTime minStart = dailyStartLocal < weeklyStartLocal ? dailyStartLocal : weeklyStartLocal;
        DateTime maxEnd = dailyEndLocal > weeklyEndLocal ? dailyEndLocal : weeklyEndLocal;

        using var mq = Cmd(c, $"SELECT MissionId,PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,SortOrder FROM {W}Missions WHERE Enabled=1 ORDER BY SortOrder,MissionId", tx);
        var mRows = await Rows(mq);

        using var wq = Cmd(c, $"SELECT DailyOnlineMinutes,DailyOnlineDate,WeeklyOnlineMinutes,WeeklyOnlineKey,DailyCheckinStreak FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
        var wRows = await Rows(wq);
        int dailyOnline = 0, weeklyOnline = 0, streak = 0;
        if (wRows.Count == 1)
        {
            var wr = wRows[0];
            if (wr["DailyOnlineDate"] is DateTime dd && dd.Date == thaiToday)
                dailyOnline = Convert.ToInt32(wr["DailyOnlineMinutes"] ?? 0);
            if (string.Equals(wr["WeeklyOnlineKey"]?.ToString(), weeklyKey, StringComparison.Ordinal))
                weeklyOnline = Convert.ToInt32(wr["WeeklyOnlineMinutes"] ?? 0);
            streak = Convert.ToInt32(wr["DailyCheckinStreak"] ?? 0);
        }

        var bossKills = new List<(int NpcPropId, DateTime KillTime)>();
        try
        {
            using var bkq = Cmd(c,
                $"SELECT bk.kill_npcPropID, bk.kill_Time " +
                $"FROM {G}BossKill bk JOIN {M}charname_1 cm ON cm.charpropid = bk.charPropID " +
                $"WHERE cm.propid = @mid AND bk.kill_Time >= @start AND bk.kill_Time < @end",
                tx,
                P("@mid", memberPropId, SqlDbType.Int),
                P("@start", minStart, SqlDbType.DateTime),
                P("@end", maxEnd, SqlDbType.DateTime));
            foreach (var r in await Rows(bkq))
            {
                if (r["kill_Time"] is DateTime kt)
                    bossKills.Add((Convert.ToInt32(r["kill_npcPropID"] ?? 0), kt));
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        using var clq = Cmd(c, $"SELECT MissionId,PeriodKey FROM {W}MissionClaims WHERE MemberPropId=@mid AND PeriodKey IN (@dk,@wk)", tx,
            P("@mid", memberPropId, SqlDbType.Int), P("@dk", dailyKey, SqlDbType.VarChar, 16), P("@wk", weeklyKey, SqlDbType.VarChar, 16));
        var claimedSet = (await Rows(clq)).Select(x => $"{Convert.ToInt32(x["MissionId"])}:{x["PeriodKey"]}").ToHashSet(StringComparer.Ordinal);

        var result = new List<object>(mRows.Count);
        foreach (var r in mRows)
        {
            int mid = Convert.ToInt32(r["MissionId"]);
            string periodType = (r["PeriodType"]?.ToString() ?? "daily").Trim().ToLowerInvariant();
            string missionType = (r["MissionType"]?.ToString() ?? "online_minutes").Trim().ToLowerInvariant();
            int? targetNpc = r["TargetNpcPropId"] == null ? null : Convert.ToInt32(r["TargetNpcPropId"]);
            int targetVal = Math.Max(1, Convert.ToInt32(r["TargetValue"] ?? 1));
            string periodKey = periodType == "weekly" ? weeklyKey : dailyKey;
            DateTime pStart = periodType == "weekly" ? weeklyStartLocal : dailyStartLocal;
            DateTime pEnd = periodType == "weekly" ? weeklyEndLocal : dailyEndLocal;

            int progress = missionType switch
            {
                "online_minutes" => periodType == "weekly" ? weeklyOnline : dailyOnline,
                "checkin_streak" => streak,
                "boss_kill" => bossKills.Count(k => k.KillTime >= pStart && k.KillTime < pEnd && (!targetNpc.HasValue || targetNpc.Value <= 0 || k.NpcPropId == targetNpc.Value)),
                _ => 0
            };

            bool claimed = claimedSet.Contains($"{mid}:{periodKey}");
            bool completed = progress >= targetVal;
            bool eligible = !claimed && completed;
            var bundle = TryParseBundle(r["ItemsJson"]?.ToString());

            result.Add(new
            {
                missionId = mid,
                periodType,
                periodKey,
                missionType,
                targetNpcPropId = targetNpc,
                targetValue = targetVal,
                progress,
                completed,
                claimed,
                eligible,
                title = r["Title"]?.ToString() ?? "",
                description = r["Description"]?.ToString() ?? "",
                rewardPoints = Convert.ToInt32(r["RewardPoints"] ?? 0),
                rewardOnlinePoints = Convert.ToInt32(r["RewardOnlinePoints"] ?? 0),
                rewardEventPoints = Convert.ToInt32(r["RewardEventPoints"] ?? 0),
                items = bundle.Select(b => new { itemId = b.ItemId, count = b.Count, label = b.Label ?? "" })
            });
        }
        return result;
    }

    public async Task<object> ClaimMission(int memberPropId, string loginId, int missionId)
    {
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await EnsureWallet(c, tx, memberPropId, loginId);
            using var mq = Cmd(c, $"SELECT MissionId,PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled FROM {W}Missions WITH(HOLDLOCK) WHERE MissionId=@id", tx, P("@id", missionId, SqlDbType.Int));
            var rows = await Rows(mq);
            if (rows.Count != 1 || !Convert.ToBoolean(rows[0]["Enabled"]))
                throw new ApiError(404, "ไม่พบภารกิจนี้หรือปิดใช้งานแล้ว");
            var mr = rows[0];
            string title = mr["Title"]?.ToString() ?? $"Mission #{missionId}";
            int rewardPt = Convert.ToInt32(mr["RewardPoints"] ?? 0);
            int rewardOp = Convert.ToInt32(mr["RewardOnlinePoints"] ?? 0);
            int rewardEp = Convert.ToInt32(mr["RewardEventPoints"] ?? 0);
            var bundle = TryParseBundle(mr["ItemsJson"]?.ToString());

            var evaluated = await GetMissionsForMemberInternal(c, tx, memberPropId);
            dynamic? match = null;
            foreach (dynamic m in evaluated)
            {
                if ((int)m.missionId == missionId) { match = m; break; }
            }
            if (match == null) throw new ApiError(404, "ไม่พบภารกิจนี้");
            string periodKey = (string)match.periodKey;
            if ((bool)match.claimed) throw new ApiError(409, "คุณรับรางวัลภารกิจในรอบนี้ไปแล้ว");
            if (!(bool)match.completed) throw new ApiError(409, $"ความคืบหน้ายังไม่ครบ ({(int)match.progress}/{(int)match.targetValue})");

            using var chk = Cmd(c, $"SELECT COUNT(*) FROM {W}MissionClaims WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid AND MissionId=@id AND PeriodKey=@pk", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@id", missionId, SqlDbType.Int), P("@pk", periodKey, SqlDbType.VarChar, 16));
            if (Convert.ToInt32(await chk.ExecuteScalarAsync()) > 0)
                throw new ApiError(409, "คุณรับรางวัลภารกิจในรอบนี้ไปแล้ว");

            string refId = $"MSN-{missionId}-{periodKey}";
            if (rewardPt > 0) await CreditWalletInternal(c, tx, memberPropId, loginId, rewardPt, 0, "mission", refId, $"ภารกิจ: {title}");
            if (rewardOp > 0) await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, rewardOp, "mission_op", refId, $"ภารกิจ: {title}");
            if (rewardEp > 0) await CreditEventPointsInternal(c, tx, memberPropId, loginId, rewardEp, "mission_ep", refId, $"ภารกิจ: {title}");

            long? inboxId = null;
            if (bundle.Count > 0)
            {
                string inbTitle = $"[ภารกิจ] {title}";
                if (inbTitle.Length > 120) inbTitle = inbTitle[..120];
                using var inb = Cmd(c, $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'mission',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                    P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", refId, SqlDbType.VarChar, 64), P("@title", inbTitle, SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            }

            using (var ins = Cmd(c,
                $"INSERT {W}MissionClaims(MemberPropId,LoginId,MissionId,PeriodKey,RewardPoints,RewardOnlinePoints,RewardEventPoints,InboxId,ClaimedUtc) " +
                "VALUES(@mid,@lid,@id,@pk,@rp,@ro,@re,@inb,GETUTCDATE())", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@id", missionId, SqlDbType.Int), P("@pk", periodKey, SqlDbType.VarChar, 16),
                P("@rp", rewardPt, SqlDbType.Int), P("@ro", rewardOp, SqlDbType.Int),
                P("@re", rewardEp, SqlDbType.Int), P("@inb", inboxId, SqlDbType.BigInt)))
            {
                await ins.ExecuteNonQueryAsync();
            }

            using var bwq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
            var bwr = (await Rows(bwq))[0];
            tx.Commit();

            return new
            {
                missionId,
                periodKey,
                rewardPoints = rewardPt,
                rewardOnlinePoints = rewardOp,
                rewardEventPoints = rewardEp,
                inboxId,
                pointsBalance = Convert.ToInt32(bwr["PointsBalance"] ?? 0),
                onlinePoints = Convert.ToInt32(bwr["OnlinePoints"] ?? 0),
                eventPoints = Convert.ToInt32(bwr["EventPoints"] ?? 0),
                message = $"รับรางวัลภารกิจ \"{title}\" สำเร็จ!"
            };
        }
        catch (SqlException ex) when (ex.Number is 2601 or 2627)
        {
            try { tx.Rollback(); } catch { }
            throw new ApiError(409, "คุณรับรางวัลภารกิจในรอบนี้ไปแล้ว");
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<int> SaveMission(MissionUpsert r, Actor actor)
    {
        Reason(r.Reason);
        string pt = (r.PeriodType ?? "").Trim().ToLowerInvariant();
        string mt = (r.MissionType ?? "").Trim().ToLowerInvariant();
        if (pt is not ("daily" or "weekly")) throw new ApiError(400, "รอบภารกิจต้องเป็น daily หรือ weekly");
        if (mt is not ("online_minutes" or "checkin_streak" or "boss_kill")) throw new ApiError(400, "ประเภทภารกิจไม่ถูกต้อง");
        if (r.TargetValue is < 1 or > 1000000) throw new ApiError(400, "ค่าเป้าหมายภารกิจไม่ถูกต้อง");
        if (string.IsNullOrWhiteSpace(r.Title) || r.Title.Length > 100) throw new ApiError(400, "ชื่อภารกิจต้องยาว 1–100 ตัวอักษร");
        if (r.RewardPoints is < 0 or > 10000000 || r.RewardOnlinePoints is < 0 or > 10000000 || r.RewardEventPoints is < 0 or > 10000000)
            throw new ApiError(400, "จำนวนรางวัลภารกิจไม่ถูกต้อง");
        var items = r.Items ?? [];
        if (items.Count > 0) ValidateBundleList(items);
        string desc = (r.Description ?? "").Trim();
        if (desc.Length > 300) desc = desc[..300];
        string json = JsonSerializer.Serialize(items);
        int? npcId = r.TargetNpcPropId.HasValue && r.TargetNpcPropId.Value > 0 ? r.TargetNpcPropId.Value : null;

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            foreach (var it in items) await ItemDefinition(it.ItemId, c, tx);
            int id;
            if (r.MissionId == null)
            {
                using var ins = Cmd(c,
                    $"INSERT {W}Missions(PeriodType,MissionType,TargetNpcPropId,TargetValue,Title,Description,RewardPoints,RewardOnlinePoints,RewardEventPoints,ItemsJson,Enabled,SortOrder,CreatedUtc) " +
                    "VALUES(@pt,@mt,@npc,@tv,@title,@desc,@rp,@ro,@re,@json,@en,@sort,GETUTCDATE()); SELECT CONVERT(int,SCOPE_IDENTITY());", tx,
                    P("@pt", pt, SqlDbType.VarChar, 16), P("@mt", mt, SqlDbType.VarChar, 24),
                    P("@npc", npcId, SqlDbType.Int), P("@tv", r.TargetValue, SqlDbType.Int),
                    P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100), P("@desc", desc, SqlDbType.NVarChar, 300),
                    P("@rp", r.RewardPoints, SqlDbType.Int), P("@ro", r.RewardOnlinePoints, SqlDbType.Int),
                    P("@re", r.RewardEventPoints, SqlDbType.Int), P("@json", json, SqlDbType.NVarChar, -1),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                id = Convert.ToInt32(await ins.ExecuteScalarAsync());
            }
            else
            {
                id = r.MissionId.Value;
                using var upd = Cmd(c,
                    $"UPDATE {W}Missions SET PeriodType=@pt,MissionType=@mt,TargetNpcPropId=@npc,TargetValue=@tv,Title=@title,Description=@desc,RewardPoints=@rp,RewardOnlinePoints=@ro,RewardEventPoints=@re,ItemsJson=@json,Enabled=@en,SortOrder=@sort WHERE MissionId=@id", tx,
                    P("@id", id, SqlDbType.Int), P("@pt", pt, SqlDbType.VarChar, 16), P("@mt", mt, SqlDbType.VarChar, 24),
                    P("@npc", npcId, SqlDbType.Int), P("@tv", r.TargetValue, SqlDbType.Int),
                    P("@title", r.Title.Trim(), SqlDbType.NVarChar, 100), P("@desc", desc, SqlDbType.NVarChar, 300),
                    P("@rp", r.RewardPoints, SqlDbType.Int), P("@ro", r.RewardOnlinePoints, SqlDbType.Int),
                    P("@re", r.RewardEventPoints, SqlDbType.Int), P("@json", json, SqlDbType.NVarChar, -1),
                    P("@en", r.Enabled, SqlDbType.Bit), P("@sort", r.SortOrder, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบภารกิจนี้");
            }
            await Audit(c, tx, actor, r.MissionId == null ? "mission.create" : "mission.update", id.ToString(), r.Reason.Trim(), null, r);
            tx.Commit();
            return id;
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task DeleteMission(int missionId, string reason, Actor actor)
    {
        Reason(reason);
        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var del = Cmd(c, $"DELETE FROM {W}Missions WHERE MissionId=@id", tx, P("@id", missionId, SqlDbType.Int));
            if (await del.ExecuteNonQueryAsync() != 1) throw new ApiError(404, "ไม่พบภารกิจนี้");
            await Audit(c, tx, actor, "mission.delete", missionId.ToString(), reason.Trim(), null, null);
            tx.Commit();
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> GetMemberOfficeWarehouse(int memberPropId, int charPropId)
    {
        using var c = await Open();
        using var own = Cmd(c, $"SELECT COUNT(charpropid) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
        if (Convert.ToInt32(await own.ExecuteScalarAsync()) != 1)
            throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");

        var row = await ReadPacked(charPropId, c);
        var data = row.Fields["titem_"];
        var itemIds = new HashSet<int>();
        for (int i = 0; i < 12; i++)
        {
            int iid = PackedCodec.Word(data, i * 60);
            if (iid > 0) itemIds.Add(iid);
        }
        var names = await ResolveItemNamesBatch(c, null, itemIds);
        var slots = new List<object>(12);
        for (int i = 0; i < 12; i++)
        {
            int o = i * 60;
            int iid = PackedCodec.Word(data, o);
            slots.Add(new
            {
                slot = i,
                itemId = iid,
                name = iid == 0 ? "" : names.GetValueOrDefault(iid, $"Item #{iid}"),
                serial = PackedCodec.Dword(data, o + 2).ToString(CultureInfo.InvariantCulture),
                durability = PackedCodec.Word(data, o + 8),
                count = PackedCodec.Word(data, o + 56),
                maxCount = PackedCodec.Word(data, o + 58),
                empty = iid == 0
            });
        }
        return new { charPropId = row.Id, charName = row.Name, readOnly = true, gameRunning = s.GameRunning(), slots };
    }

    async Task<List<Dictionary<string, object?>>> GetMemberRecoveryRequestsInternal(SqlConnection c, int memberPropId)
    {
        using var q = Cmd(c, $"SELECT TOP 30 RequestId,CharPropId,CharName,BackupId,ItemId,ItemCount,ItemName,Reason,Status,AdminNote,ReviewedBy,ReviewedUtc,InboxId,CreatedUtc FROM {W}RecoveryRequests WHERE MemberPropId=@mid ORDER BY RequestId DESC", null, P("@mid", memberPropId, SqlDbType.Int));
        return await Rows(q);
    }

    public async Task<object> GetRecoveryCandidates(int memberPropId, int charPropId)
    {
        using var c = await Open();
        using var own = Cmd(c, $"SELECT COUNT(charpropid) FROM {M}charname_1 WHERE propid=@mid AND charpropid=@cid", null, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
        if (Convert.ToInt32(await own.ExecuteScalarAsync()) != 1)
            throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");

        using var bq = Cmd(c, $"SELECT TOP 15 BackupId,Reason,BeforeJson,CreatedUtc FROM {W}PackedBackups WHERE CharId=@cid AND Scope='inventory' ORDER BY CreatedUtc DESC,BackupId", null, P("@cid", charPropId, SqlDbType.Int));
        var bRows = await Rows(bq);

        var rawItems = new List<(string BackupId, DateTime? CreatedUtc, string Reason, string Area, int Slot, int ItemId, int Count)>();
        var ids = new HashSet<int>();
        foreach (var br in bRows)
        {
            string bId = br["BackupId"]?.ToString() ?? "";
            DateTime? created = br["CreatedUtc"] as DateTime?;
            string reason = br["Reason"]?.ToString() ?? "";
            if (br["BeforeJson"] is not string beforeJson) continue;
            try
            {
                var snap = PackedCodec.ReadSnapshot(beforeJson);
                foreach (var areaCol in new[] { "titem_", "iitem_" })
                {
                    if (!snap.TryGetValue(areaCol, out var bytes)) continue;
                    int slotCount = bytes.Length / 60;
                    for (int i = 0; i < slotCount; i++)
                    {
                        int iid = PackedCodec.Word(bytes, i * 60);
                        int cnt = Math.Max(1, (int)PackedCodec.Word(bytes, i * 60 + 56));
                        if (iid > 0)
                        {
                            ids.Add(iid);
                            rawItems.Add((bId, created, reason, areaCol == "titem_" ? "warehouse" : "inventory", i, iid, cnt));
                        }
                    }
                }
            }
            catch { }
        }
        var names = await ResolveItemNamesBatch(c, null, ids);
        var candidates = rawItems.Select(x => new
        {
            backupId = x.BackupId,
            createdUtc = x.CreatedUtc,
            reason = x.Reason,
            area = x.Area,
            slot = x.Slot,
            itemId = x.ItemId,
            count = x.Count,
            itemName = names.GetValueOrDefault(x.ItemId, $"Item #{x.ItemId}")
        }).ToList();
        var requests = await GetMemberRecoveryRequestsInternal(c, memberPropId);
        return new { charPropId, candidates, requests };
    }

    public async Task<object> SubmitRecoveryRequest(int memberPropId, string loginId, RecoverySubmitRequest r)
    {
        Reason(r.Reason);
        if (r.ItemId is < 1 or > 65535) throw new ApiError(400, "รหัสไอเทมไม่ถูกต้อง");
        if (r.ItemCount is < 1 or > 255) throw new ApiError(400, "จำนวนไอเทมต้องอยู่ระหว่าง 1–255");
        string? backupId = string.IsNullOrWhiteSpace(r.BackupId) ? null : r.BackupId.Trim();
        if (backupId != null && !Regex.IsMatch(backupId, @"\A[A-Za-z0-9]{8,32}\z"))
            throw new ApiError(400, "รหัส BackupId ไม่ถูกต้อง");

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var cq = Cmd(c, $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName, c.used FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.charPropID=@cid", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@cid", r.CharPropId, SqlDbType.Int));
            var cRows = await Rows(cq);
            if (cRows.Count != 1) throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");
            if (Convert.ToInt32(cRows[0]["used"]) != 1) throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");
            string charName = (cRows[0]["charName"]?.ToString() ?? "").Trim();

            var def = await ItemDefinition(r.ItemId, c, tx);
            int max = Math.Clamp(Convert.ToInt32(def["maxcount"]), 1, 255);
            if (r.ItemCount > max) throw new ApiError(400, $"จำนวนไอเทมเกินค่าซ้อนสูงสุด ({max})");
            string itemName = ThaiItemNames.Resolve(r.ItemId, def["ItemName"]?.ToString());
            if (itemName.Length > 64) itemName = itemName[..64];

            if (backupId != null)
            {
                using var bq = Cmd(c, $"SELECT COUNT(*) FROM {W}PackedBackups WHERE BackupId=@bid AND CharId=@cid", tx,
                    P("@bid", backupId, SqlDbType.VarChar, 32), P("@cid", r.CharPropId, SqlDbType.Int));
                if (Convert.ToInt32(await bq.ExecuteScalarAsync()) != 1)
                    throw new ApiError(404, "ไม่พบ Snapshot สำรองของตัวละครนี้");
            }

            using var pend = Cmd(c, $"SELECT COUNT(*) FROM {W}RecoveryRequests WITH(UPDLOCK,HOLDLOCK) WHERE MemberPropId=@mid AND Status='pending'", tx, P("@mid", memberPropId, SqlDbType.Int));
            if (Convert.ToInt32(await pend.ExecuteScalarAsync()) >= 5)
                throw new ApiError(409, "คุณมีคำขอกู้คืนไอเทมรออนุมัติครบ 5 รายการแล้ว กรุณารอ GM ตรวจสอบ");

            using var ins = Cmd(c,
                $"INSERT {W}RecoveryRequests(MemberPropId,LoginId,CharPropId,CharName,BackupId,ItemId,ItemCount,ItemName,Reason,Status,CreatedUtc) " +
                "VALUES(@mid,@lid,@cid,@cname,@bid,@iid,@cnt,@iname,@reason,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                P("@mid", memberPropId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                P("@cid", r.CharPropId, SqlDbType.Int), P("@cname", charName, SqlDbType.NVarChar, 32),
                P("@bid", backupId, SqlDbType.VarChar, 32), P("@iid", r.ItemId, SqlDbType.Int),
                P("@cnt", r.ItemCount, SqlDbType.Int), P("@iname", itemName, SqlDbType.NVarChar, 64),
                P("@reason", r.Reason.Trim(), SqlDbType.NVarChar, 250));
            long requestId = Convert.ToInt64(await ins.ExecuteScalarAsync());
            tx.Commit();
            return new { requestId, status = "pending", itemId = r.ItemId, itemCount = r.ItemCount, itemName, message = $"ส่งคำขอกู้คืน \"{itemName} x{r.ItemCount}\" เรียบร้อยแล้ว รอ GM อนุมัติ" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> ReviewRecoveryRequest(long requestId, RecoveryReviewRequest r, Actor actor)
    {
        if (!string.Equals(actor.Role, "owner", StringComparison.Ordinal))
            throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถอนุมัติหรือปฏิเสธคำขอกู้คืนไอเทมได้");
        Reason(r.Reason);

        using var c = await Open(); using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var rq = Cmd(c, $"SELECT RequestId,MemberPropId,LoginId,CharPropId,CharName,ItemId,ItemCount,ItemName,Status FROM {W}RecoveryRequests WITH(UPDLOCK,HOLDLOCK) WHERE RequestId=@id", tx, P("@id", requestId, SqlDbType.BigInt));
            var rows = await Rows(rq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบคำขอกู้คืนไอเทมนี้");
            var row = rows[0];
            if ((string)row["Status"]! != "pending") throw new ApiError(409, "คำขอนี้ถูกตรวจสอบไปแล้ว");

            int memId = Convert.ToInt32(row["MemberPropId"]);
            string loginId = row["LoginId"]!.ToString()!;
            int itemId = Convert.ToInt32(row["ItemId"]);
            int itemCount = Convert.ToInt32(row["ItemCount"]);
            string itemName = ThaiItemNames.Resolve(itemId, row["ItemName"]?.ToString());
            string nextStatus = r.Approve ? "approved" : "rejected";

            long? inboxId = null;
            if (r.Approve)
            {
                var bundle = new List<BundleItem> { new(itemId, itemCount, itemName) };
                string inbTitle = $"[กู้คืนไอเทม] {itemName} x{itemCount}";
                if (inbTitle.Length > 120) inbTitle = inbTitle[..120];
                using var inb = Cmd(c,
                    $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'recover',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());", tx,
                    P("@mid", memId, SqlDbType.Int), P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", $"REC-{requestId}", SqlDbType.VarChar, 64), P("@title", inbTitle, SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
            }

            using (var upd = Cmd(c,
                $"UPDATE {W}RecoveryRequests SET Status=@st,AdminNote=@note,ReviewedBy=@rev,ReviewedUtc=GETUTCDATE(),InboxId=@inb WHERE RequestId=@id AND Status='pending'", tx,
                P("@st", nextStatus, SqlDbType.VarChar, 20), P("@note", r.Reason.Trim(), SqlDbType.NVarChar, 250),
                P("@rev", actor.Name, SqlDbType.VarChar, 32), P("@inb", inboxId, SqlDbType.BigInt),
                P("@id", requestId, SqlDbType.BigInt)))
            {
                if (await upd.ExecuteNonQueryAsync() != 1) throw new ApiError(409, "คำขอนี้ถูกตรวจสอบไปแล้ว");
            }

            await Audit(c, tx, actor, r.Approve ? "recovery.approve" : "recovery.reject", requestId.ToString(), r.Reason.Trim(), row, new { status = nextStatus, inboxId });
            tx.Commit();
            return new
            {
                requestId,
                status = nextStatus,
                inboxId,
                message = r.Approve
                    ? $"อนุมัติคำขอ #{requestId} และส่ง \"{itemName} x{itemCount}\" เข้ากล่องของขวัญผู้เล่นแล้ว"
                    : $"ปฏิเสธคำขอ #{requestId} แล้ว"
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    // =========================================================================
    // v3.1.0 Upgrade-Break Auto-Recovery System (NageBoard itemtradeYYMMDD)
    // =========================================================================

    static readonly SemaphoreSlim UpgradeSyncGate = new(1, 1);
    static readonly Regex UpgradeGradeSuffixRx = new(@"\+(\d{1,2})\s*$", RegexOptions.Compiled);
    static readonly Regex SafeTradeTableRx = new(@"\Aitemtrade\d{6}\z", RegexOptions.Compiled);
    static DateTime _lastUpgradeSyncUtc = DateTime.MinValue;

    static int ParseUpgradeGrade(string? itemName)
    {
        if (string.IsNullOrWhiteSpace(itemName)) return 0;
        var m = UpgradeGradeSuffixRx.Match(itemName.Trim());
        if (!m.Success) return 0;
        return int.TryParse(m.Groups[1].Value, out int g) ? Math.Clamp(g, 0, 10) : 0;
    }

    static string CurrencyLabelTh(string currency) => currency switch
    {
        "online" => "OP",
        "event" => "EP",
        _ => "Pt"
    };

    async Task<UpgradeRecoveryConfig> GetUpgradeRecoverySettingsInternal(SqlConnection c, SqlTransaction? tx)
    {
        using var q = Cmd(c,
            $"SELECT TOP 1 Enabled,RetentionDays,MinGrade,CurrencyType," +
            $"FeeGrade0,FeeGrade1,FeeGrade2,FeeGrade3,FeeGrade4,FeeGrade5," +
            $"FeeGrade6,FeeGrade7,FeeGrade8,FeeGrade9,FeeGrade10,UpdatedUtc " +
            $"FROM {W}UpgradeRecoverySettings WHERE Id=1", tx);
        var rows = await Rows(q);
        if (rows.Count == 0)
        {
            return new UpgradeRecoveryConfig(true, 7, 1, "points", new[] { 50, 50, 100, 150, 200, 500, 1000, 2000, 3500, 5000, 8000 }, null);
        }
        var r = rows[0];
        var fees = new int[11];
        for (int i = 0; i <= 10; i++)
            fees[i] = Math.Max(0, Convert.ToInt32(r[$"FeeGrade{i}"] ?? 0));
        string cur = (r["CurrencyType"]?.ToString() ?? "points").Trim().ToLowerInvariant();
        if (cur is not ("points" or "online" or "event")) cur = "points";
        return new UpgradeRecoveryConfig(
            Convert.ToBoolean(r["Enabled"]),
            Math.Clamp(Convert.ToInt32(r["RetentionDays"] ?? 7), 1, 30),
            Math.Clamp(Convert.ToInt32(r["MinGrade"] ?? 1), 0, 10),
            cur,
            fees,
            r["UpdatedUtc"] as DateTime?);
    }

    async Task<int> InsertSingleItemToGameAsync(SqlConnection c, SqlTransaction tx, int charPropId, string charName, string loginId, int itemId, string senderTag)
    {
        int servGroup = await ResolveMileageServGroup(c, tx);
        bool idxIsIdentity = true;
        try
        {
            using var idChk = Cmd(c, $"SELECT TOP 1 CONVERT(int, c.is_identity) FROM [{s.MemberDatabase}].sys.columns c WHERE c.object_id = OBJECT_ID(N'{M}Item_to_Game') AND c.name = N'idx'", tx);
            var idObj = await idChk.ExecuteScalarAsync();
            if (idObj != null && idObj != DBNull.Value) idxIsIdentity = Convert.ToInt32(idObj) == 1;
        }
        catch { idxIsIdentity = true; }

        string safeCharName = charName.Length <= 16 ? charName : charName[..16];
        string safeLogin = loginId.Length <= 16 ? loginId : loginId[..16];
        string safeSender = senderTag.Length <= 16 ? senderTag : senderTag[..16];

        if (idxIsIdentity)
        {
            using var ins = Cmd(c,
                $"INSERT INTO {M}Item_to_Game(recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                "VALUES(@rcid,@rname,@rserv,@rlid,@iid,0,0,0,@sname,@rserv,@sname,0); SELECT CONVERT(int, SCOPE_IDENTITY());",
                tx,
                P("@rcid", charPropId, SqlDbType.Int),
                P("@rname", safeCharName, SqlDbType.VarChar, 16),
                P("@rserv", servGroup, SqlDbType.Int),
                P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                P("@iid", itemId, SqlDbType.Int),
                P("@sname", safeSender, SqlDbType.VarChar, 16));
            var scObj = await ins.ExecuteScalarAsync();
            if (scObj == null || scObj == DBNull.Value)
            {
                using var fb = Cmd(c, $"SELECT ISNULL(MAX(idx), 0) FROM {M}Item_to_Game WHERE recv_charid=@rcid AND recv_serv=@rserv", tx,
                    P("@rcid", charPropId, SqlDbType.Int), P("@rserv", servGroup, SqlDbType.Int));
                return Convert.ToInt32(await fb.ExecuteScalarAsync());
            }
            return Convert.ToInt32(scObj);
        }
        else
        {
            using var mxq = Cmd(c, $"SELECT ISNULL(MAX(idx), 0) + 1 FROM {M}Item_to_Game WITH(TABLOCKX,HOLDLOCK)", tx);
            int nextIdx = Convert.ToInt32(await mxq.ExecuteScalarAsync());
            using var ins = Cmd(c,
                $"INSERT INTO {M}Item_to_Game(idx,recv_charid,recv_name,recv_serv,recv_loginid,itemid,in_itemid,in_itemcnt,send_charid,send_name,send_serv,send_loginid,period) " +
                "VALUES(@idx,@rcid,@rname,@rserv,@rlid,@iid,0,0,0,@sname,@rserv,@sname,0)",
                tx,
                P("@idx", nextIdx, SqlDbType.Int),
                P("@rcid", charPropId, SqlDbType.Int),
                P("@rname", safeCharName, SqlDbType.VarChar, 16),
                P("@rserv", servGroup, SqlDbType.Int),
                P("@rlid", safeLogin, SqlDbType.VarChar, 16),
                P("@iid", itemId, SqlDbType.Int),
                P("@sname", safeSender, SqlDbType.VarChar, 16));
            await ins.ExecuteNonQueryAsync();
            return nextIdx;
        }
    }

    public async Task<UpgradeBreakSyncResult> SyncUpgradeBreaksAsync(bool force = false, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(s.BoardDatabase))
            return new UpgradeBreakSyncResult(0, 0, 0);

        if (!force && (DateTime.UtcNow - _lastUpgradeSyncUtc) < TimeSpan.FromSeconds(5))
            return new UpgradeBreakSyncResult(0, 0, 0);

        if (!await UpgradeSyncGate.WaitAsync(TimeSpan.FromSeconds(10), ct))
            return new UpgradeBreakSyncResult(0, 0, 0);

        try
        {
            if (!force && (DateTime.UtcNow - _lastUpgradeSyncUtc) < TimeSpan.FromSeconds(5))
                return new UpgradeBreakSyncResult(0, 0, 0);

            using var c = await Open();
            using var dbChk = Cmd(c, "SELECT DB_ID(@dbn)", null, P("@dbn", s.BoardDatabase, SqlDbType.NVarChar, 128));
            var dbIdObj = await dbChk.ExecuteScalarAsync(ct);
            if (dbIdObj == null || dbIdObj == DBNull.Value)
                return new UpgradeBreakSyncResult(0, 0, 0);

            var cfg = await GetUpgradeRecoverySettingsInternal(c, null);

            // Mark expired entries first
            int expiredCount;
            using (var expCmd = Cmd(c, $"UPDATE {W}UpgradeBreakLogs SET Status='expired' WHERE Status='available' AND ExpiresUtc <= GETUTCDATE()"))
            {
                expiredCount = await expCmd.ExecuteNonQueryAsync(ct);
            }

            // Backfill legacy garbled (????) or non-Thai item names in UpgradeBreakLogs using ThaiItemNames
            using (var bfq = Cmd(c, $"SELECT BreakId,ItemId,ItemName FROM {W}UpgradeBreakLogs WHERE ItemName LIKE N'%??%' OR ItemName COLLATE Latin1_General_BIN LIKE N'%[^ -~]%'"))
            {
                foreach (var bf in await Rows(bfq))
                {
                    long bid = Convert.ToInt64(bf["BreakId"]);
                    int biid = Convert.ToInt32(bf["ItemId"]);
                    string oldName = bf["ItemName"]?.ToString() ?? "";
                    string thName = ThaiItemNames.Resolve(biid, oldName);
                    if (thName.Length > 80) thName = thName[..80];
                    if (!string.Equals(thName, oldName, StringComparison.Ordinal))
                    {
                        using var bfu = Cmd(c, $"UPDATE {W}UpgradeBreakLogs SET ItemName=@nm WHERE BreakId=@id", null,
                            P("@nm", thName, SqlDbType.NVarChar, 80), P("@id", bid, SqlDbType.BigInt));
                        await bfu.ExecuteNonQueryAsync(ct);
                    }
                }
            }

            // Detect SQL Server local timezone offset (AFK-98-179 = +420 min = UTC+7)
            DateTime localNow;
            int offsetMin;
            using (var tzCmd = Cmd(c, "SELECT GETDATE() AS LocalNow, DATEDIFF(MINUTE, GETUTCDATE(), GETDATE()) AS OffsetMin"))
            {
                var tzRows = await Rows(tzCmd);
                localNow = tzRows.Count == 1 && tzRows[0]["LocalNow"] is DateTime dt ? dt : DateTime.UtcNow.AddHours(7);
                offsetMin = tzRows.Count == 1 ? Convert.ToInt32(tzRows[0]["OffsetMin"] ?? 420) : 420;
            }

            var candidateTables = new List<string>(cfg.RetentionDays + 1);
            for (int d = 0; d <= cfg.RetentionDays; d++)
            {
                string tbl = "itemtrade" + localNow.Date.AddDays(-d).ToString("yyMMdd", CultureInfo.InvariantCulture);
                if (SafeTradeTableRx.IsMatch(tbl)) candidateTables.Add(tbl);
            }
            if (candidateTables.Count == 0)
            {
                _lastUpgradeSyncUtc = DateTime.UtcNow;
                return new UpgradeBreakSyncResult(0, 0, expiredCount);
            }

            var tblParams = candidateTables.Select((t, i) => P($"@tb{i}", t, SqlDbType.NVarChar, 64)).ToArray();
            var existingTables = new List<string>();
            using (var tq = Cmd(c,
                $"SELECT TABLE_NAME FROM [{s.BoardDatabase}].INFORMATION_SCHEMA.TABLES " +
                $"WHERE TABLE_SCHEMA='dbo' AND TABLE_NAME IN ({string.Join(",", tblParams.Select(p => p.ParameterName))}) " +
                "ORDER BY TABLE_NAME ASC", null, tblParams))
            {
                foreach (var r in await Rows(tq))
                {
                    string tn = r["TABLE_NAME"]?.ToString() ?? "";
                    if (SafeTradeTableRx.IsMatch(tn)) existingTables.Add(tn);
                }
            }

            int insertedCount = 0;
            DateTime nowUtc = DateTime.UtcNow;

            foreach (var tbl in existingTables)
            {
                ct.ThrowIfCancellationRequested();
                // Double-check strict whitelist regex before dynamic table identifier interpolation
                if (!SafeTradeTableRx.IsMatch(tbl)) continue;

                using var rq = Cmd(c,
                    $"SELECT t.ii, t.logTime, t.propCharID, RTRIM(t.nameChar) AS nameChar, t.itemid, t.prodid, t.map, " +
                    $"m.propid AS MemberPropId, RTRIM(l.id_loginid) AS LoginId, RTRIM(ISNULL(i.ItemName,'')) AS ItemName " +
                    $"FROM {B}[{tbl}] t " +
                    $"JOIN {M}charname_1 m ON m.charpropid = t.propCharID " +
                    $"JOIN {M}chr_log_info l ON l.propid = m.propid " +
                    $"LEFT JOIN {G}iteminfo i ON i.ItemID = t.itemid " +
                    $"WHERE t.logCode = 17 AND t.recvCharID = 0 AND t.itemid > 0 AND t.propCharID > 0 " +
                    $"ORDER BY t.ii ASC");
                var breakRows = await Rows(rq);

                foreach (var br in breakRows)
                {
                    int ii = Convert.ToInt32(br["ii"]);
                    string eventKey = $"{tbl}:{ii}";
                    DateTime logLocal = br["logTime"] is DateTime ldt ? ldt : localNow;
                    DateTime brokenUtc = DateTime.SpecifyKind(logLocal.AddMinutes(-offsetMin), DateTimeKind.Utc);
                    DateTime expiresUtc = brokenUtc.AddDays(cfg.RetentionDays);
                    string initialStatus = expiresUtc <= nowUtc ? "expired" : "available";
                    int memberPropId = Convert.ToInt32(br["MemberPropId"]);
                    string loginId = (br["LoginId"]?.ToString() ?? "").Trim();
                    if (loginId.Length > 16) loginId = loginId[..16];
                    int charPropId = Convert.ToInt32(br["propCharID"]);
                    string charName = (br["nameChar"]?.ToString() ?? "").Trim();
                    if (charName.Length > 32) charName = charName[..32];
                    int itemId = Convert.ToInt32(br["itemid"]);
                    string rawItemName = (br["ItemName"]?.ToString() ?? "").Trim();
                    string itemName = ThaiItemNames.Resolve(itemId, rawItemName);
                    if (itemName.Length > 80) itemName = itemName[..80];
                    int grade = ParseUpgradeGrade(itemName);
                    long prodId = br["prodid"] == null ? 0 : Convert.ToInt64(br["prodid"]);
                    int mapId = br["map"] == null ? 0 : Convert.ToInt32(br["map"]);

                    using var ins = Cmd(c,
                        $"IF NOT EXISTS (SELECT 1 FROM {W}UpgradeBreakLogs WHERE EventKey=@ek) " +
                        $"INSERT INTO {W}UpgradeBreakLogs(" +
                        "EventKey,SourceTable,SourceRowId,MemberPropId,LoginId,CharPropId,CharName," +
                        "ItemId,ItemName,UpgradeGrade,ProdId,MapId,BrokenUtc,ExpiresUtc,Status,CreatedUtc) " +
                        "VALUES(@ek,@tbl,@srid,@mid,@lid,@cid,@cname,@iid,@iname,@grade,@prod,@map,@butc,@eutc,@st,GETUTCDATE())",
                        null,
                        P("@ek", eventKey, SqlDbType.VarChar, 64),
                        P("@tbl", tbl, SqlDbType.VarChar, 32),
                        P("@srid", ii, SqlDbType.Int),
                        P("@mid", memberPropId, SqlDbType.Int),
                        P("@lid", loginId, SqlDbType.VarChar, 16),
                        P("@cid", charPropId, SqlDbType.Int),
                        P("@cname", charName, SqlDbType.NVarChar, 32),
                        P("@iid", itemId, SqlDbType.Int),
                        P("@iname", itemName, SqlDbType.NVarChar, 80),
                        P("@grade", (byte)grade, SqlDbType.TinyInt),
                        P("@prod", prodId, SqlDbType.BigInt),
                        P("@map", mapId, SqlDbType.Int),
                        P("@butc", brokenUtc, SqlDbType.DateTime),
                        P("@eutc", expiresUtc, SqlDbType.DateTime),
                        P("@st", initialStatus, SqlDbType.VarChar, 20));
                    int aff = await ins.ExecuteNonQueryAsync(ct);
                    if (aff > 0) insertedCount++;
                }
            }

            _lastUpgradeSyncUtc = DateTime.UtcNow;
            return new UpgradeBreakSyncResult(existingTables.Count, insertedCount, expiredCount);
        }
        finally
        {
            UpgradeSyncGate.Release();
        }
    }

    public async Task<object> GetMemberUpgradeBreaks(int memberPropId)
    {
        try { await SyncUpgradeBreaksAsync(force: false); } catch { }

        using var c = await Open();
        var cfg = await GetUpgradeRecoverySettingsInternal(c, null);

        using var wq = Cmd(c, $"SELECT PointsBalance,OnlinePoints,EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@mid", null, P("@mid", memberPropId, SqlDbType.Int));
        var wRows = await Rows(wq);
        int pt = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["PointsBalance"] ?? 0) : 0;
        int op = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["OnlinePoints"] ?? 0) : 0;
        int ep = wRows.Count == 1 ? Convert.ToInt32(wRows[0]["EventPoints"] ?? 0) : 0;

        using var bq = Cmd(c,
            $"SELECT TOP 50 BreakId,CharPropId,CharName,ItemId,ItemName,UpgradeGrade,ProdId,MapId," +
            $"BrokenUtc,ExpiresUtc,Status,FeeCurrency,FeeAmount,DeliveryMode,TargetCharName,MailIdx,InboxId,RecoveredUtc " +
            $"FROM {W}UpgradeBreakLogs WHERE MemberPropId=@mid " +
            $"ORDER BY CASE WHEN Status='available' THEN 0 ELSE 1 END, BreakId DESC",
            null, P("@mid", memberPropId, SqlDbType.Int));
        var rows = await Rows(bq);
        var nowUtc = DateTime.UtcNow;

        var breaks = rows.Select(r =>
        {
            int grade = Convert.ToInt32(r["UpgradeGrade"] ?? 0);
            string status = (r["Status"]?.ToString() ?? "expired").Trim().ToLowerInvariant();
            DateTime brokenUtc = r["BrokenUtc"] is DateTime bd ? DateTime.SpecifyKind(bd, DateTimeKind.Utc) : nowUtc;
            DateTime expiresUtc = r["ExpiresUtc"] is DateTime ed ? DateTime.SpecifyKind(ed, DateTimeKind.Utc) : nowUtc;
            if (status == "available" && expiresUtc <= nowUtc) status = "expired";
            int remainingMinutes = status == "available" ? Math.Max(0, (int)(expiresUtc - nowUtc).TotalMinutes) : 0;
            int feeAmount = status == "recovered" && r["FeeAmount"] != null ? Convert.ToInt32(r["FeeAmount"]) : cfg.FeeForGrade(grade);
            string feeCurrency = status == "recovered" && r["FeeCurrency"] != null ? r["FeeCurrency"]!.ToString()! : cfg.CurrencyType;
            bool canRecover = cfg.Enabled && status == "available" && grade >= cfg.MinGrade && expiresUtc > nowUtc;
            return new
            {
                breakId = r["BreakId"],
                charPropId = Convert.ToInt32(r["CharPropId"] ?? 0),
                charName = r["CharName"]?.ToString() ?? "",
                itemId = Convert.ToInt32(r["ItemId"] ?? 0),
                itemName = ThaiItemNames.Resolve(Convert.ToInt32(r["ItemId"] ?? 0), r["ItemName"]?.ToString()),
                upgradeGrade = grade,
                brokenUtc = brokenUtc.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture),
                expiresUtc = expiresUtc.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture),
                remainingMinutes,
                remainingHours = (remainingMinutes + 59) / 60,
                status,
                feeAmount,
                feeCurrency,
                canRecover,
                deliveryMode = r["DeliveryMode"]?.ToString() ?? "",
                targetCharName = r["TargetCharName"]?.ToString() ?? "",
                mailIdx = r["MailIdx"],
                inboxId = r["InboxId"]
            };
        }).ToList();

        return new
        {
            enabled = cfg.Enabled,
            retentionDays = cfg.RetentionDays,
            minGrade = cfg.MinGrade,
            currencyType = cfg.CurrencyType,
            fees = cfg.Fees,
            wallet = new { pointsBalance = pt, onlinePoints = op, eventPoints = ep },
            breaks
        };
    }

    public async Task<object> RecoverUpgradeBreak(int memberPropId, string loginId, long breakId, int? targetCharPropId, string clientIp)
    {
        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            var cfg = await GetUpgradeRecoverySettingsInternal(c, tx);
            if (!cfg.Enabled)
                throw new ApiError(409, "ระบบกู้คืนของตีแตกปิดใช้งานชั่วคราว");

            using var bq = Cmd(c,
                $"SELECT BreakId,MemberPropId,LoginId,CharPropId,CharName,ItemId,ItemName,UpgradeGrade,BrokenUtc,ExpiresUtc,Status " +
                $"FROM {W}UpgradeBreakLogs WITH(UPDLOCK,HOLDLOCK) WHERE BreakId=@id",
                tx, P("@id", breakId, SqlDbType.BigInt));
            var rows = await Rows(bq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบรายการไอเทมตีแตกนี้");
            var row = rows[0];
            if (Convert.ToInt32(row["MemberPropId"]) != memberPropId)
                throw new ApiError(403, "รายการไอเทมนี้ไม่ได้อยู่ในบัญชีของคุณ");

            string status = (row["Status"]?.ToString() ?? "").Trim().ToLowerInvariant();
            if (status == "recovered") throw new ApiError(409, "ไอเทมนี้ถูกกู้คืนไปแล้ว");
            if (status != "available") throw new ApiError(409, "รายการนี้หมดอายุหรือถูกยกเลิกแล้ว");

            DateTime expiresUtc = row["ExpiresUtc"] is DateTime ed ? DateTime.SpecifyKind(ed, DateTimeKind.Utc) : DateTime.MinValue;
            if (expiresUtc <= DateTime.UtcNow)
            {
                using var markExp = Cmd(c, $"UPDATE {W}UpgradeBreakLogs SET Status='expired' WHERE BreakId=@id AND Status='available'", tx, P("@id", breakId, SqlDbType.BigInt));
                await markExp.ExecuteNonQueryAsync();
                tx.Commit();
                throw new ApiError(409, "รายการนี้หมดเวลากู้คืนแล้ว");
            }

            int grade = Convert.ToInt32(row["UpgradeGrade"] ?? 0);
            if (grade < cfg.MinGrade)
                throw new ApiError(400, $"ระบบเปิดให้กู้คืนเฉพาะไอเทมระดับ +{cfg.MinGrade} ขึ้นไปเท่านั้น");

            int itemId = Convert.ToInt32(row["ItemId"]);
            string itemName = ThaiItemNames.Resolve(itemId, row["ItemName"]?.ToString());
            int origCharId = Convert.ToInt32(row["CharPropId"]);

            // Validate item still exists in NAGE.dbo.iteminfo
            await ItemDefinition(itemId, c, tx);

            // Resolve delivery character (preferred target -> original char -> first active char of account)
            int deliverCharId = 0;
            string deliverCharName = "";
            if (targetCharPropId is > 0)
            {
                using var tcq = Cmd(c,
                    $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName, c.used FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.charPropID=@cid",
                    tx, P("@mid", memberPropId, SqlDbType.Int), P("@cid", targetCharPropId.Value, SqlDbType.Int));
                var tRows = await Rows(tcq);
                if (tRows.Count != 1) throw new ApiError(403, "ตัวละครที่เลือกไม่ได้อยู่ในบัญชีของคุณ");
                if (Convert.ToInt32(tRows[0]["used"]) != 1) throw new ApiError(409, "ตัวละครที่เลือกไม่ได้อยู่ในสถานะใช้งาน");
                deliverCharId = Convert.ToInt32(tRows[0]["charPropID"]);
                deliverCharName = (tRows[0]["charName"]?.ToString() ?? "").Trim();
            }
            else
            {
                using var ocq = Cmd(c,
                    $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.used=1 ORDER BY CASE WHEN c.charPropID=@orig THEN 0 ELSE 1 END, c.Lv DESC",
                    tx, P("@mid", memberPropId, SqlDbType.Int), P("@orig", origCharId, SqlDbType.Int));
                var oRows = await Rows(ocq);
                if (oRows.Count != 1) throw new ApiError(409, "ไม่พบตัวละครที่ใช้งานได้สำหรับรับไอเทมในบัญชีนี้");
                deliverCharId = Convert.ToInt32(oRows[0]["charPropID"]);
                deliverCharName = (oRows[0]["charName"]?.ToString() ?? "").Trim();
            }

            await EnsureWallet(c, tx, memberPropId, loginId);
            int fee = cfg.FeeForGrade(grade);
            string currency = cfg.CurrencyType;
            string refId = $"UBRK-{breakId}";
            string ledgerNote = $"กู้คืนของตีแตก: {itemName} (+{grade})";

            int balanceAfter;
            int onlineBalanceAfter;
            int eventBalanceAfter;
            if (fee > 0)
            {
                if (currency == "online")
                {
                    onlineBalanceAfter = await CreditOnlinePointsInternal(c, tx, memberPropId, loginId, -fee, "upgrade_recover_op", refId, ledgerNote);
                    balanceAfter = await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                    eventBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                }
                else if (currency == "event")
                {
                    eventBalanceAfter = await CreditEventPointsInternal(c, tx, memberPropId, loginId, -fee, "upgrade_recover_ep", refId, ledgerNote);
                    balanceAfter = await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                    onlineBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                }
                else
                {
                    balanceAfter = await CreditWalletInternal(c, tx, memberPropId, loginId, -fee, 0, "upgrade_recover", refId, ledgerNote);
                    onlineBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                    eventBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                }
            }
            else
            {
                balanceAfter = await ScalarIntAsync(c, tx, $"SELECT PointsBalance FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                onlineBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT OnlinePoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
                eventBalanceAfter = await ScalarIntAsync(c, tx, $"SELECT EventPoints FROM {W}PlayerWallets WHERE MemberPropId=@id", P("@id", memberPropId, SqlDbType.Int));
            }

            string deliveryMode;
            int? mailIdx = null;
            long? inboxId = null;
            if (s.GameRunning() && await HasItemToGameTable(c, tx))
            {
                mailIdx = await InsertSingleItemToGameAsync(c, tx, deliverCharId, deliverCharName, loginId, itemId, "RECOVER");
                deliveryMode = "online_mail";
            }
            else
            {
                var bundle = new List<BundleItem> { new(itemId, 1, itemName) };
                string inbTitle = $"[กู้ของตีแตก] {itemName}";
                if (inbTitle.Length > 120) inbTitle = inbTitle[..120];
                using var inb = Cmd(c,
                    $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'upgrade_recover',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());",
                    tx,
                    P("@mid", memberPropId, SqlDbType.Int),
                    P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", refId, SqlDbType.VarChar, 64),
                    P("@title", inbTitle, SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
                deliveryMode = "inbox";
            }

            string recoveredBy = ("p:" + loginId);
            if (recoveredBy.Length > 32) recoveredBy = recoveredBy[..32];

            using (var upd = Cmd(c,
                $"UPDATE {W}UpgradeBreakLogs SET Status='recovered',FeeCurrency=@cur,FeeAmount=@fee,DeliveryMode=@dmode,TargetCharId=@cid,TargetCharName=@cname,MailIdx=@midx,InboxId=@inb,RecoveredBy=@by,RecoveredUtc=GETUTCDATE() " +
                $"WHERE BreakId=@id AND Status='available'",
                tx,
                P("@cur", currency, SqlDbType.VarChar, 16),
                P("@fee", fee, SqlDbType.Int),
                P("@dmode", deliveryMode, SqlDbType.VarChar, 24),
                P("@cid", deliverCharId, SqlDbType.Int),
                P("@cname", deliverCharName, SqlDbType.NVarChar, 32),
                P("@midx", mailIdx, SqlDbType.Int),
                P("@inb", inboxId, SqlDbType.BigInt),
                P("@by", recoveredBy, SqlDbType.VarChar, 32),
                P("@id", breakId, SqlDbType.BigInt)))
            {
                if (await upd.ExecuteNonQueryAsync() != 1)
                    throw new ApiError(409, "รายการนี้ถูกกู้คืนไปแล้ว");
            }

            await Audit(c, tx, new Actor(0, recoveredBy, "player", clientIp), "upgrade_recovery.recover", breakId.ToString(),
                $"กู้ของตีแตก {itemName} (ใช้ {fee} {CurrencyLabelTh(currency)})", row,
                new { itemId, grade, fee, currency, deliveryMode, deliverCharId, deliverCharName, mailIdx, inboxId });

            tx.Commit();
            string destMsg = deliveryMode == "online_mail"
                ? $"ส่งเข้าเมลตัวละคร {deliverCharName} แล้ว (รับในเกมได้ทันที!)"
                : "ส่งเข้ากล่องของขวัญ (MAIL) แล้ว";
            return new
            {
                breakId,
                itemId,
                itemName,
                upgradeGrade = grade,
                feeAmount = fee,
                feeCurrency = currency,
                deliveryMode,
                mailIdx,
                inboxId,
                targetCharName = deliverCharName,
                balanceAfter,
                onlineBalanceAfter,
                eventPointsBalanceAfter = eventBalanceAfter,
                message = $"กู้คืน \"{itemName}\" สำเร็จ (ใช้ {fee:N0} {CurrencyLabelTh(currency)}) — {destMsg}"
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> SaveUpgradeRecoverySettings(UpgradeRecoverySettingsUpdate r, Actor actor)
    {
        if (!string.Equals(actor.Role, "owner", StringComparison.Ordinal))
            throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถแก้ไขตั้งค่ากู้ของตีแตกได้");
        Reason(r.Reason);
        if (r.RetentionDays is < 1 or > 30) throw new ApiError(400, "จำนวนวันเก็บประวัติต้องอยู่ระหว่าง 1–30 วัน");
        if (r.MinGrade is < 0 or > 10) throw new ApiError(400, "ระดับบวกขั้นต่ำต้องอยู่ระหว่าง 0–10");
        string currency = (r.CurrencyType ?? "points").Trim().ToLowerInvariant();
        if (currency is not ("points" or "online" or "event"))
            throw new ApiError(400, "สกุลเงินต้องเป็น points, online หรือ event");
        int[] fees = new[]
        {
            r.FeeGrade0, r.FeeGrade1, r.FeeGrade2, r.FeeGrade3, r.FeeGrade4, r.FeeGrade5,
            r.FeeGrade6, r.FeeGrade7, r.FeeGrade8, r.FeeGrade9, r.FeeGrade10
        };
        for (int i = 0; i <= 10; i++)
        {
            if (fees[i] is < 0 or > 1000000)
                throw new ApiError(400, $"ค่ากู้คืนสำหรับ +{i} ต้องอยู่ระหว่าง 0–1,000,000");
        }

        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            var before = await GetUpgradeRecoverySettingsInternal(c, tx);
            using var upd = Cmd(c,
                $"IF EXISTS(SELECT 1 FROM {W}UpgradeRecoverySettings WHERE Id=1) " +
                $"UPDATE {W}UpgradeRecoverySettings SET Enabled=@en,RetentionDays=@days,MinGrade=@mg,CurrencyType=@cur," +
                $"FeeGrade0=@f0,FeeGrade1=@f1,FeeGrade2=@f2,FeeGrade3=@f3,FeeGrade4=@f4,FeeGrade5=@f5," +
                $"FeeGrade6=@f6,FeeGrade7=@f7,FeeGrade8=@f8,FeeGrade9=@f9,FeeGrade10=@f10,UpdatedUtc=GETUTCDATE() WHERE Id=1 " +
                $"ELSE INSERT {W}UpgradeRecoverySettings(Id,Enabled,RetentionDays,MinGrade,CurrencyType," +
                $"FeeGrade0,FeeGrade1,FeeGrade2,FeeGrade3,FeeGrade4,FeeGrade5,FeeGrade6,FeeGrade7,FeeGrade8,FeeGrade9,FeeGrade10,UpdatedUtc) " +
                $"VALUES(1,@en,@days,@mg,@cur,@f0,@f1,@f2,@f3,@f4,@f5,@f6,@f7,@f8,@f9,@f10,GETUTCDATE())",
                tx,
                P("@en", r.Enabled, SqlDbType.Bit),
                P("@days", r.RetentionDays, SqlDbType.Int),
                P("@mg", (byte)r.MinGrade, SqlDbType.TinyInt),
                P("@cur", currency, SqlDbType.VarChar, 16),
                P("@f0", fees[0], SqlDbType.Int), P("@f1", fees[1], SqlDbType.Int), P("@f2", fees[2], SqlDbType.Int),
                P("@f3", fees[3], SqlDbType.Int), P("@f4", fees[4], SqlDbType.Int), P("@f5", fees[5], SqlDbType.Int),
                P("@f6", fees[6], SqlDbType.Int), P("@f7", fees[7], SqlDbType.Int), P("@f8", fees[8], SqlDbType.Int),
                P("@f9", fees[9], SqlDbType.Int), P("@f10", fees[10], SqlDbType.Int));
            await upd.ExecuteNonQueryAsync();
            await Audit(c, tx, actor, "upgrade_recovery.settings", "1", r.Reason.Trim(), before.ToDto(), r);
            tx.Commit();
            return new { message = "บันทึกตั้งค่าระบบกู้ของตีแตกเรียบร้อยแล้ว" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> AdminGrantUpgradeBreak(long breakId, string reason, Actor actor)
    {
        if (!string.Equals(actor.Role, "owner", StringComparison.Ordinal))
            throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถกู้ของให้ผู้เล่นฟรีได้");
        Reason(reason);

        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var bq = Cmd(c,
                $"SELECT BreakId,MemberPropId,LoginId,CharPropId,CharName,ItemId,ItemName,UpgradeGrade,Status " +
                $"FROM {W}UpgradeBreakLogs WITH(UPDLOCK,HOLDLOCK) WHERE BreakId=@id",
                tx, P("@id", breakId, SqlDbType.BigInt));
            var rows = await Rows(bq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบรายการไอเทมตีแตกนี้");
            var row = rows[0];
            if ((string)row["Status"]! == "recovered")
                throw new ApiError(409, "รายการนี้ถูกกู้คืนไปแล้ว");

            int memberPropId = Convert.ToInt32(row["MemberPropId"]);
            string loginId = (row["LoginId"]?.ToString() ?? "").Trim();
            int origCharId = Convert.ToInt32(row["CharPropId"]);
            int itemId = Convert.ToInt32(row["ItemId"]);
            string itemName = ThaiItemNames.Resolve(itemId, row["ItemName"]?.ToString());
            await ItemDefinition(itemId, c, tx);

            using var ocq = Cmd(c,
                $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName FROM {M}charname_1 m JOIN {G}CharInfo c ON c.charPropID=m.charpropid WHERE m.propid=@mid AND c.used=1 ORDER BY CASE WHEN c.charPropID=@orig THEN 0 ELSE 1 END, c.Lv DESC",
                tx, P("@mid", memberPropId, SqlDbType.Int), P("@orig", origCharId, SqlDbType.Int));
            var oRows = await Rows(ocq);
            if (oRows.Count != 1) throw new ApiError(409, "ไม่พบตัวละครที่ใช้งานได้ในบัญชีนี้");
            int deliverCharId = Convert.ToInt32(oRows[0]["charPropID"]);
            string deliverCharName = (oRows[0]["charName"]?.ToString() ?? "").Trim();

            string deliveryMode;
            int? mailIdx = null;
            long? inboxId = null;
            if (s.GameRunning() && await HasItemToGameTable(c, tx))
            {
                mailIdx = await InsertSingleItemToGameAsync(c, tx, deliverCharId, deliverCharName, loginId, itemId, "GMRECOV");
                deliveryMode = "online_mail";
            }
            else
            {
                var bundle = new List<BundleItem> { new(itemId, 1, itemName) };
                string inbTitle = $"[GM กู้ของตีแตก] {itemName}";
                if (inbTitle.Length > 120) inbTitle = inbTitle[..120];
                using var inb = Cmd(c,
                    $"INSERT {W}PlayerInbox(MemberPropId,LoginId,SourceKind,SourceRef,Title,ItemsJson,Status,CreatedUtc) VALUES(@mid,@lid,'upgrade_recover',@ref,@title,@json,'pending',GETUTCDATE()); SELECT CONVERT(bigint,SCOPE_IDENTITY());",
                    tx,
                    P("@mid", memberPropId, SqlDbType.Int),
                    P("@lid", loginId, SqlDbType.VarChar, 16),
                    P("@ref", $"UBRK-GM-{breakId}", SqlDbType.VarChar, 64),
                    P("@title", inbTitle, SqlDbType.NVarChar, 120),
                    P("@json", JsonSerializer.Serialize(bundle), SqlDbType.NVarChar, -1));
                inboxId = Convert.ToInt64(await inb.ExecuteScalarAsync());
                deliveryMode = "inbox";
            }

            using (var upd = Cmd(c,
                $"UPDATE {W}UpgradeBreakLogs SET Status='recovered',FeeCurrency='gm_free',FeeAmount=0,DeliveryMode=@dmode,TargetCharId=@cid,TargetCharName=@cname,MailIdx=@midx,InboxId=@inb,RecoveredBy=@by,RecoveredUtc=GETUTCDATE(),Note=@note " +
                $"WHERE BreakId=@id AND Status IN('available','expired')",
                tx,
                P("@dmode", deliveryMode, SqlDbType.VarChar, 24),
                P("@cid", deliverCharId, SqlDbType.Int),
                P("@cname", deliverCharName, SqlDbType.NVarChar, 32),
                P("@midx", mailIdx, SqlDbType.Int),
                P("@inb", inboxId, SqlDbType.BigInt),
                P("@by", actor.Name, SqlDbType.VarChar, 32),
                P("@note", reason.Trim(), SqlDbType.NVarChar, 250),
                P("@id", breakId, SqlDbType.BigInt)))
            {
                if (await upd.ExecuteNonQueryAsync() != 1)
                    throw new ApiError(409, "รายการนี้ถูกกู้คืนไปแล้ว");
            }

            await Audit(c, tx, actor, "upgrade_recovery.gm_grant", breakId.ToString(), reason.Trim(), row,
                new { deliveryMode, deliverCharId, deliverCharName, mailIdx, inboxId });
            tx.Commit();
            return new
            {
                breakId,
                status = "recovered",
                deliveryMode,
                mailIdx,
                inboxId,
                message = deliveryMode == "online_mail"
                    ? $"GM กู้คืน \"{itemName}\" ส่งเข้าเมลตัวละคร {deliverCharName} แล้ว"
                    : $"GM กู้คืน \"{itemName}\" ส่งเข้ากล่องของขวัญ (MAIL) แล้ว"
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> AdminExpireUpgradeBreak(long breakId, string reason, Actor actor)
    {
        if (!string.Equals(actor.Role, "owner", StringComparison.Ordinal))
            throw new ApiError(403, "เฉพาะ owner เท่านั้นที่สามารถยกเลิกรายการกู้ของตีแตกได้");
        Reason(reason);

        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var bq = Cmd(c, $"SELECT BreakId,ItemName,Status FROM {W}UpgradeBreakLogs WITH(UPDLOCK,HOLDLOCK) WHERE BreakId=@id", tx, P("@id", breakId, SqlDbType.BigInt));
            var rows = await Rows(bq);
            if (rows.Count != 1) throw new ApiError(404, "ไม่พบรายการไอเทมตีแตกนี้");
            if ((string)rows[0]["Status"]! != "available")
                throw new ApiError(409, "ยกเลิกได้เฉพาะรายการสถานะ available เท่านั้น");

            using var upd = Cmd(c,
                $"UPDATE {W}UpgradeBreakLogs SET Status='expired',RecoveredBy=@by,Note=@note WHERE BreakId=@id AND Status='available'",
                tx, P("@by", actor.Name, SqlDbType.VarChar, 32), P("@note", reason.Trim(), SqlDbType.NVarChar, 250), P("@id", breakId, SqlDbType.BigInt));
            if (await upd.ExecuteNonQueryAsync() != 1)
                throw new ApiError(409, "รายการนี้ถูกเปลี่ยนสถานะไปแล้ว");

            await Audit(c, tx, actor, "upgrade_recovery.gm_expire", breakId.ToString(), reason.Trim(), rows[0], new { status = "expired" });
            tx.Commit();
            return new { breakId, status = "expired", message = $"ยกเลิกรายการ #{breakId} แล้ว" };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<object> PromoteCharacterToSHero(int memberPropId, string loginId, int charPropId, string clientIp)
    {
        const int RequiredLevel = 180;
        const int RequiredZenni = 50_000_000;

        if (charPropId <= 0) throw new ApiError(400, "กรุณาเลือกตัวละครที่ต้องการเลื่อนขั้น");

        using var c = await Open();
        using var tx = c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using var cq = Cmd(c,
                $"SELECT TOP 1 c.charPropID, RTRIM(c.charName) AS charName, c.Lv, ISNULL(c.hero,0) AS hero, c.money, c.used, c.glogin, c.glogout " +
                $"FROM {M}charname_1 m JOIN {G}CharInfo c WITH(UPDLOCK,HOLDLOCK) ON c.charPropID=m.charpropid " +
                $"WHERE m.propid=@mid AND c.charPropID=@cid",
                tx, P("@mid", memberPropId, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
            var rows = await Rows(cq);
            if (rows.Count != 1) throw new ApiError(403, "ตัวละครนี้ไม่ได้อยู่ในบัญชีของคุณ");

            var row = rows[0];
            if (Convert.ToInt32(row["used"]) != 1)
                throw new ApiError(409, "ตัวละครนี้ไม่ได้อยู่ในสถานะใช้งาน");

            string charName = (row["charName"]?.ToString() ?? "").Trim();
            int lv = Convert.ToInt32(row["Lv"]);
            int hero = Convert.ToInt32(row["hero"] ?? 0);
            long money = Convert.ToInt64(row["money"] ?? 0);

            if (hero >= 2)
                throw new ApiError(409, $"ตัวละคร {charName} เป็น S-Hero อยู่แล้ว");

            bool isOnline = false;
            if (s.GameRunning())
            {
                using var oq = Cmd(c, $"SELECT COUNT(propid) FROM {M}LoginTable WITH(HOLDLOCK) WHERE propid=@mid", tx, P("@mid", memberPropId, SqlDbType.Int));
                isOnline = Convert.ToInt32(await oq.ExecuteScalarAsync()) > 0;
            }

            // If ONLINE (typical in-game F10 click): auto-queue for instant promotion right after Logout!
            if (isOnline)
            {
                string queuedMsg;
                if (hero < 1)
                    queuedMsg = $"จองคิวให้ {charName} แล้ว — คำเตือน: ในระบบยังไม่เป็น Hero (ต้องเป็น Hero + Lv.180+ + 50M Zenni) หากเพิ่งทำเควส Hero ให้ปิดเกมรอ 5 วิ";
                else if (lv < RequiredLevel)
                    queuedMsg = $"จองคิวให้ {charName} แล้ว — คำเตือน: ล่าสุดในระบบ Lv.{lv} (ต้อง Lv.180+ และมี 50M Zenni) หากอัปถึง 180 แล้วปิดเกมรอ 5 วิ";
                else if (money < RequiredZenni)
                    queuedMsg = $"จองคิวให้ {charName} แล้ว — คำเตือน: เงินล่าสุดในระบบ {money:N0} Zenni (ต้องมี 50M Zenni) หากเตรียมครบแล้วปิดเกมรอ 5 วิ";
                else
                    queuedMsg = $"จองคิวเลื่อนขั้น S-Hero ให้ {charName} แล้ว! ปิดเกม (Logout) รอ 5 วิแล้วเข้าใหม่ จะเป็น S-Hero ทันที";

                using var pq = Cmd(c,
                    $"SELECT TOP 1 QueueId FROM {W}PendingSHeroPromotions WITH(UPDLOCK,HOLDLOCK) WHERE CharPropId=@cid AND Status='pending'",
                    tx, P("@cid", charPropId, SqlDbType.Int));
                if (await pq.ExecuteScalarAsync() != null)
                {
                    tx.Commit();
                    return new
                    {
                        queued = true,
                        charPropId,
                        charName,
                        message = queuedMsg
                    };
                }

                string note = (hero < 1)
                    ? "รอออกจากเกม (คำเตือน: ในระบบยังไม่เป็น Hero ต้องเป็น Hero + Lv.180+ + 50M Zenni)"
                    : (lv < RequiredLevel)
                        ? $"รอออกจากเกม (คำเตือน: ล่าสุดในระบบ Lv.{lv} ต้อง Lv.180+)"
                        : (money < RequiredZenni)
                            ? $"รอออกจากเกม (คำเตือน: เงินล่าสุดในระบบ {money:N0} Zenni ต้อง 50M)"
                            : "รอออกจากเกมเพื่อเลื่อนขั้น S-Hero (Lv.180+, Hero, 50M Zenni)";
                using var ins = Cmd(c,
                    $"INSERT INTO {W}PendingSHeroPromotions (MemberPropId, LoginId, CharPropId, CharName, Status, Note, ClientIp) " +
                    $"VALUES (@mid, @lid, @cid, @cnm, 'pending', @note, @ip)",
                    tx,
                    P("@mid", memberPropId, SqlDbType.Int),
                    P("@lid", loginId, SqlDbType.VarChar, 32),
                    P("@cid", charPropId, SqlDbType.Int),
                    P("@cnm", charName, SqlDbType.NVarChar, 32),
                    P("@note", note, SqlDbType.NVarChar, 250),
                    P("@ip", clientIp, SqlDbType.VarChar, 64));
                await ins.ExecuteNonQueryAsync();
                tx.Commit();

                return new
                {
                    queued = true,
                    charPropId,
                    charName,
                    message = queuedMsg
                };
            }

            // OFFLINE: validate fresh flushed CharInfo and promote immediately
            if (hero < 1)
                throw new ApiError(400, $"ตัวละคร {charName} ต้องเป็น Hero ก่อนจึงจะเลื่อนขั้นเป็น S-Hero ได้");
            if (lv < RequiredLevel)
                throw new ApiError(400, $"ต้องมีเลเวลอย่างน้อย {RequiredLevel} (ปัจจุบัน Lv.{lv})");
            if (money < RequiredZenni)
                throw new ApiError(400, $"ต้องใช้เงินในตัว {RequiredZenni:N0} Zenni (ปัจจุบันมี {money:N0})");

            using var upd = Cmd(c,
                $"UPDATE {G}CharInfo SET hero=2, money=money-@cost WHERE charPropID=@cid AND ISNULL(hero,0)=1 AND money>=@cost",
                tx, P("@cost", RequiredZenni, SqlDbType.Int), P("@cid", charPropId, SqlDbType.Int));
            if (await upd.ExecuteNonQueryAsync() != 1)
                throw new ApiError(409, "ไม่สามารถเลื่อนขั้นได้ กรุณาลองใหม่อีกครั้ง");

            using var clr = Cmd(c,
                $"UPDATE {W}PendingSHeroPromotions SET Status='completed', Note=N'เลื่อนขั้นเป็น S-Hero สำเร็จ (-50,000,000 Zenni)', ProcessedUtc=SYSUTCDATETIME() " +
                $"WHERE CharPropId=@cid AND Status='pending'",
                tx, P("@cid", charPropId, SqlDbType.Int));
            await clr.ExecuteNonQueryAsync();

            var actor = new Actor(memberPropId, loginId, "player", clientIp);
            await Audit(c, tx, actor, "member.promote.shero", charPropId.ToString(), $"Promote {charName} to S-Hero (cost {RequiredZenni:N0} Zenni)",
                new { charName, lv, hero, money }, new { charName, lv, hero = 2, money = money - RequiredZenni });
            tx.Commit();

            return new
            {
                queued = false,
                charPropId,
                charName,
                hero = 2,
                remainingMoney = money - RequiredZenni,
                message = $"ยินดีด้วย! {charName} เลื่อนขั้นเป็น S-Hero เรียบร้อยแล้ว (-{RequiredZenni:N0} Zenni)"
            };
        }
        catch { try { tx.Rollback(); } catch { } throw; }
    }

    public async Task<(int Completed, int Failed, int Expired)> ProcessPendingSHeroPromotionsAsync(CancellationToken ct)
    {
        const int RequiredLevel = 180;
        const int RequiredZenni = 50_000_000;
        int completed = 0, failed = 0, expired = 0;

        List<(long QueueId, int MemberPropId, string LoginId, int CharPropId, string CharName, string ClientIp, int AgeSec)> pendingList;
        using (var c = await Open())
        {
            using var expCmd = Cmd(c,
                $"UPDATE {W}PendingSHeroPromotions SET Status='expired', Note=N'หมดเวลา (ไม่ได้ออกจากเกมภายใน 24 ชม.)', ProcessedUtc=SYSUTCDATETIME() " +
                $"WHERE Status='pending' AND RequestedUtc < DATEADD(hour,-24,SYSUTCDATETIME())");
            expired = await expCmd.ExecuteNonQueryAsync();

            using var sel = Cmd(c,
                $"SELECT TOP 20 QueueId, MemberPropId, LoginId, CharPropId, CharName, ISNULL(ClientIp,'') AS ClientIp, " +
                $"DATEDIFF(second, RequestedUtc, SYSUTCDATETIME()) AS AgeSec " +
                $"FROM {W}PendingSHeroPromotions WHERE Status='pending' ORDER BY QueueId ASC");
            var rows = await Rows(sel);
            if (rows.Count == 0) return (0, 0, expired);

            pendingList = rows.Select(r => (
                Convert.ToInt64(r["QueueId"]),
                Convert.ToInt32(r["MemberPropId"]),
                (r["LoginId"]?.ToString() ?? "").Trim(),
                Convert.ToInt32(r["CharPropId"]),
                (r["CharName"]?.ToString() ?? "").Trim(),
                (r["ClientIp"]?.ToString() ?? "").Trim(),
                Convert.ToInt32(r["AgeSec"] ?? 0)
            )).ToList();
        }

        foreach (var item in pendingList)
        {
            if (ct.IsCancellationRequested) break;
            using var c = await Open();
            using var tx = c.BeginTransaction(IsolationLevel.Serializable);
            try
            {
                if (s.GameRunning())
                {
                    using var oq = Cmd(c, $"SELECT COUNT(propid) FROM {M}LoginTable WITH(HOLDLOCK) WHERE propid=@mid", tx, P("@mid", item.MemberPropId, SqlDbType.Int));
                    if (Convert.ToInt32(await oq.ExecuteScalarAsync()) > 0)
                    {
                        tx.Rollback();
                        continue;
                    }
                    // Authoritative offline check is LoginTable == 0; if glogin > glogout (stale Alt+F4/crash),
                    // wait 5s after RequestedUtc so map_*.exe has time to flush cleanly.
                    using var sq = Cmd(c,
                        $"SELECT CASE WHEN glogout IS NOT NULL AND (glogin IS NULL OR glogin<=glogout) THEN 1 ELSE 0 END FROM {G}CharInfo WHERE charPropID=@cid",
                        tx, P("@cid", item.CharPropId, SqlDbType.Int));
                    bool isSettled = Convert.ToInt32(await sq.ExecuteScalarAsync()) == 1;
                    if (!isSettled && item.AgeSec < 5)
                    {
                        tx.Rollback();
                        continue;
                    }
                }

                // Re-lock queue row
                using var qq = Cmd(c, $"SELECT Status FROM {W}PendingSHeroPromotions WITH(UPDLOCK,HOLDLOCK) WHERE QueueId=@qid", tx, P("@qid", item.QueueId, SqlDbType.BigInt));
                var qStatus = (await qq.ExecuteScalarAsync())?.ToString();
                if (!string.Equals(qStatus, "pending", StringComparison.OrdinalIgnoreCase))
                {
                    tx.Rollback();
                    continue;
                }

                using var cq = Cmd(c,
                    $"SELECT TOP 1 Lv, ISNULL(hero,0) AS hero, money, used FROM {G}CharInfo WITH(UPDLOCK,HOLDLOCK) WHERE charPropID=@cid",
                    tx, P("@cid", item.CharPropId, SqlDbType.Int));
                var cRows = await Rows(cq);
                if (cRows.Count != 1)
                {
                    using var fu = Cmd(c, $"UPDATE {W}PendingSHeroPromotions SET Status='failed', Note=N'ไม่พบตัวละคร', ProcessedUtc=SYSUTCDATETIME() WHERE QueueId=@qid", tx, P("@qid", item.QueueId, SqlDbType.BigInt));
                    await fu.ExecuteNonQueryAsync();
                    tx.Commit();
                    failed++;
                    continue;
                }

                var cr = cRows[0];
                int used = Convert.ToInt32(cr["used"]);
                int lv = Convert.ToInt32(cr["Lv"]);
                int hero = Convert.ToInt32(cr["hero"] ?? 0);
                long money = Convert.ToInt64(cr["money"] ?? 0);

                string? failNote = null;
                if (hero >= 2)
                {
                    using var cu = Cmd(c, $"UPDATE {W}PendingSHeroPromotions SET Status='completed', Note=N'เป็น S-Hero อยู่แล้ว', ProcessedUtc=SYSUTCDATETIME() WHERE QueueId=@qid", tx, P("@qid", item.QueueId, SqlDbType.BigInt));
                    await cu.ExecuteNonQueryAsync();
                    tx.Commit();
                    completed++;
                    continue;
                }
                else if (used != 1) failNote = "ตัวละครไม่ได้อยู่ในสถานะใช้งาน";
                else if (hero < 1) failNote = "ไม่ผ่านเงื่อนไข: ตัวละครยังไม่ได้เป็น Hero";
                else if (lv < RequiredLevel) failNote = $"ไม่ผ่านเงื่อนไข: เลเวลต้อง {RequiredLevel}+ (ปัจจุบัน Lv.{lv})";
                else if (money < RequiredZenni) failNote = $"ไม่ผ่านเงื่อนไข: เงินในตัวต้อง {RequiredZenni:N0} Zenni (ปัจจุบัน {money:N0})";

                if (failNote != null)
                {
                    using var fu = Cmd(c, $"UPDATE {W}PendingSHeroPromotions SET Status='failed', Note=@note, ProcessedUtc=SYSUTCDATETIME() WHERE QueueId=@qid", tx,
                        P("@note", failNote, SqlDbType.NVarChar, 250), P("@qid", item.QueueId, SqlDbType.BigInt));
                    await fu.ExecuteNonQueryAsync();
                    tx.Commit();
                    failed++;
                    continue;
                }

                using var upd = Cmd(c,
                    $"UPDATE {G}CharInfo SET hero=2, money=money-@cost WHERE charPropID=@cid AND ISNULL(hero,0)=1 AND money>=@cost",
                    tx, P("@cost", RequiredZenni, SqlDbType.Int), P("@cid", item.CharPropId, SqlDbType.Int));
                if (await upd.ExecuteNonQueryAsync() != 1)
                {
                    tx.Rollback();
                    continue;
                }

                using var okCmd = Cmd(c,
                    $"UPDATE {W}PendingSHeroPromotions SET Status='completed', Note=N'เลื่อนขั้นเป็น S-Hero สำเร็จ (-50,000,000 Zenni)', ProcessedUtc=SYSUTCDATETIME() WHERE QueueId=@qid",
                    tx, P("@qid", item.QueueId, SqlDbType.BigInt));
                await okCmd.ExecuteNonQueryAsync();

                var actor = new Actor(item.MemberPropId, item.LoginId, "player", item.ClientIp);
                await Audit(c, tx, actor, "member.promote.shero.auto", item.CharPropId.ToString(),
                    $"Auto-promoted {item.CharName} to S-Hero on logout (-{RequiredZenni:N0} Zenni)",
                    new { charName = item.CharName, lv, hero, money }, new { charName = item.CharName, lv, hero = 2, money = money - RequiredZenni });
                tx.Commit();
                completed++;
            }
            catch
            {
                try { tx.Rollback(); } catch { }
                throw;
            }
        }
        return (completed, failed, expired);
    }
}

public record PromoteSHeroRequest(int CharPropId);
