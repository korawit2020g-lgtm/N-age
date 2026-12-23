using System.Collections.Concurrent;
using System.Globalization;
using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Text;
using System.Text.Json;

namespace NageWeb;

public sealed record TmwConfig(
    bool Enabled,
    string ApiUrl,
    string User,
    string Password,
    string ConId,
    string PromptPayType,
    string PromptPayNo,
    string PromptPayName,
    string Accode,
    string AccountNo,
    bool DummyMode,
    int PointsPerBaht,
    int MinTopupBaht);

public sealed record TmwCreateResult(
    string IdPay,
    int AmountBaht,
    decimal AmountExact,
    string AmountExactText,
    string QrBase64,
    int TimeOutSec);

public sealed record TmwConfirmResult(
    bool Ok,
    int ConfirmedBaht,
    string Ref1,
    string DatePay,
    string Message);

public static class TmwClient
{
    const int MaxApiBytes = 512 * 1024; // 512 KB (QR PNG base64 is typically ~10-40 KB)
    static readonly ConcurrentDictionary<string, SemaphoreSlim> ConfirmLocks = new(StringComparer.Ordinal);

    static readonly HttpClient Http = new(new SocketsHttpHandler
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
                throw new InvalidOperationException("Blocked non-public TMWeasy endpoint.");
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
        Timeout = TimeSpan.FromSeconds(20)
    };

    public static SemaphoreSlim GetConfirmLock(string idPay) =>
        ConfirmLocks.GetOrAdd(idPay, static _ => new SemaphoreSlim(1, 1));

    static string BuildQueryUrl(string baseUrl, Dictionary<string, string> query)
    {
        var sb = new StringBuilder(baseUrl.Trim());
        sb.Append(baseUrl.Contains('?') ? '&' : '?');
        bool first = true;
        foreach (var kv in query)
        {
            if (!first) sb.Append('&');
            first = false;
            sb.Append(Uri.EscapeDataString(kv.Key));
            sb.Append('=');
            sb.Append(Uri.EscapeDataString(kv.Value ?? ""));
        }
        return sb.ToString();
    }

    static string ReadStringProp(JsonElement root, string name)
    {
        if (!root.TryGetProperty(name, out var el)) return "";
        return el.ValueKind switch
        {
            JsonValueKind.String => (el.GetString() ?? "").Trim(),
            JsonValueKind.Number => el.GetRawText(),
            JsonValueKind.True => "1",
            JsonValueKind.False => "0",
            _ => ""
        };
    }

    static int ReadIntProp(JsonElement root, string name, int fallback = 0)
    {
        var s = ReadStringProp(root, name);
        if (int.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out int v)) return v;
        if (decimal.TryParse(s, NumberStyles.Number, CultureInfo.InvariantCulture, out decimal d)) return (int)Math.Floor(d);
        return fallback;
    }

    static decimal ReadDecimalProp(JsonElement root, string name, decimal fallback = 0m)
    {
        var s = ReadStringProp(root, name);
        return decimal.TryParse(s, NumberStyles.Number, CultureInfo.InvariantCulture, out decimal d) ? d : fallback;
    }

    static async Task<JsonDocument> CallJsonAsync(string baseUrl, Dictionary<string, string> query, CancellationToken ct)
    {
        await Db.ValidateSlipVerifyEndpointAsync(baseUrl, requireDnsResolution: true);
        var url = BuildQueryUrl(baseUrl, query);
        using var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.UserAgent.ParseAdd("Nage9WebAdmin-PromptPay/2.6");
        using var resp = await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
        if (!resp.IsSuccessStatusCode)
            throw new ApiError(502, $"เซิร์ฟเวอร์ TMWeasy ตอบกลับ HTTP {(int)resp.StatusCode} กรุณาลองใหม่");

        using var stream = await resp.Content.ReadAsStreamAsync(ct);
        using var ms = new MemoryStream(8192);
        var buf = new byte[4096];
        int total = 0;
        while (true)
        {
            int n = await stream.ReadAsync(buf, 0, Math.Min(buf.Length, MaxApiBytes - total + 1), ct);
            if (n == 0) break;
            total += n;
            if (total > MaxApiBytes)
                throw new ApiError(502, "ข้อมูลตอบกลับจาก TMWeasy มีขนาดใหญ่เกินกำหนด");
            ms.Write(buf, 0, n);
        }
        var raw = Encoding.UTF8.GetString(ms.ToArray()).Trim();
        int idx = raw.IndexOf('{');
        if (idx > 0) raw = raw[idx..];
        try
        {
            return JsonDocument.Parse(raw);
        }
        catch
        {
            throw new ApiError(502, "รูปแบบข้อมูลจาก TMWeasy ไม่ถูกต้อง กรุณาลองใหม่");
        }
    }

    public static async Task<TmwCreateResult> CreatePayAsync(TmwConfig cfg, string loginId, int amountBaht, CancellationToken ct = default)
    {
        if (!cfg.Enabled)
            throw new ApiError(503, "ระบบเติมเงิน QR อัตโนมัติปิดใช้งานชั่วคราว");
        if (string.IsNullOrWhiteSpace(cfg.User) || string.IsNullOrWhiteSpace(cfg.Password) ||
            string.IsNullOrWhiteSpace(cfg.ConId) || string.IsNullOrWhiteSpace(cfg.PromptPayNo))
            throw new ApiError(503, "ยังตั้งค่า TMWeasy API ในหน้า WebAdmin ไม่ครบถ้วน");

        using var createDoc = await CallJsonAsync(cfg.ApiUrl, new Dictionary<string, string>
        {
            ["username"] = cfg.User,
            ["password"] = cfg.Password,
            ["con_id"] = cfg.ConId,
            ["amount"] = amountBaht.ToString(CultureInfo.InvariantCulture),
            ["ref1"] = loginId,
            ["method"] = "create_pay"
        }, ct);

        var cRoot = createDoc.RootElement;
        if (ReadStringProp(cRoot, "status") != "1")
        {
            var err = ReadStringProp(cRoot, "msg");
            throw new ApiError(502, string.IsNullOrEmpty(err) ? "สร้างรายการ QR Code ไม่สำเร็จ" : err);
        }
        var idPay = ReadStringProp(cRoot, "id_pay");
        if (string.IsNullOrWhiteSpace(idPay) || idPay.Length > 64)
            throw new ApiError(502, "ไม่ได้รับรหัส id_pay จาก TMWeasy");

        using var detailDoc = await CallJsonAsync(cfg.ApiUrl, new Dictionary<string, string>
        {
            ["username"] = cfg.User,
            ["password"] = cfg.Password,
            ["con_id"] = cfg.ConId,
            ["id_pay"] = idPay,
            ["type"] = string.IsNullOrWhiteSpace(cfg.PromptPayType) ? "03" : cfg.PromptPayType,
            ["promptpay_id"] = cfg.PromptPayNo,
            ["method"] = "detail_pay"
        }, ct);

        var dRoot = detailDoc.RootElement;
        if (ReadStringProp(dRoot, "status") != "1")
        {
            var err = ReadStringProp(dRoot, "msg");
            throw new ApiError(502, string.IsNullOrEmpty(err) ? "ดึงภาพ QR Code จาก TMWeasy ไม่สำเร็จ" : err);
        }

        decimal satang = ReadDecimalProp(dRoot, "amount_check", amountBaht * 100m);
        decimal exactBaht = Math.Round(satang / 100m, 2, MidpointRounding.AwayFromZero);
        string exactText = exactBaht.ToString("0.00", CultureInfo.InvariantCulture);
        string qrBase64 = ReadStringProp(dRoot, "qr_image_base64");
        int timeoutSec = ReadIntProp(dRoot, "time_out", 600);
        if (timeoutSec <= 0) timeoutSec = 600;
        if (string.IsNullOrWhiteSpace(qrBase64))
            throw new ApiError(502, "ไม่ได้รับภาพ QR Code จาก TMWeasy");

        return new TmwCreateResult(idPay, amountBaht, exactBaht, exactText, qrBase64, timeoutSec);
    }

    public static async Task<TmwConfirmResult> ConfirmPayAsync(TmwConfig cfg, string idPay, string clientIp, CancellationToken ct = default)
    {
        using var doc = await CallJsonAsync(cfg.ApiUrl, new Dictionary<string, string>
        {
            ["username"] = cfg.User,
            ["password"] = cfg.Password,
            ["con_id"] = cfg.ConId,
            ["id_pay"] = idPay,
            ["accode"] = cfg.Accode ?? "",
            ["account_no"] = cfg.AccountNo ?? "",
            ["ip"] = string.IsNullOrWhiteSpace(clientIp) ? "127.0.0.1" : clientIp,
            ["method"] = "confirm"
        }, ct);

        var root = doc.RootElement;
        bool ok = ReadStringProp(root, "status") == "1";
        string msg = ReadStringProp(root, "msg");
        if (!ok)
            return new TmwConfirmResult(false, 0, "", "", string.IsNullOrEmpty(msg) ? "ยังไม่พบยอดโอนเงิน กรุณารอสักครู่แล้วกดตรวจสอบอีกครั้ง" : msg);

        int amount = ReadIntProp(root, "amount", 0);
        string ref1 = ReadStringProp(root, "ref1");
        string datePay = ReadStringProp(root, "date_pay");
        return new TmwConfirmResult(true, amount, ref1, datePay, string.IsNullOrEmpty(msg) ? "ยืนยันยอดโอนสำเร็จ" : msg);
    }

    public static async Task CancelPayAsync(TmwConfig cfg, string idPay, CancellationToken ct = default)
    {
        try
        {
            using var _ = await CallJsonAsync(cfg.ApiUrl, new Dictionary<string, string>
            {
                ["username"] = cfg.User,
                ["password"] = cfg.Password,
                ["con_id"] = cfg.ConId,
                ["id_pay"] = idPay,
                ["method"] = "cancel"
            }, ct);
        }
        catch { }
    }
}
