using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageRegister;

namespace NageOfflineCompanion;

internal sealed record BridgeView(string Stage, bool ShopActive, bool Detached, string Message);
internal interface IBridgeTransport : IAsyncDisposable
{
    BridgeView State { get; }
    string? SessionToken { get; }
    event Action<BridgeView>? Changed;
    Task StartAsync(CancellationToken cancellationToken);
    Task DetachAsync(CancellationToken cancellationToken);
}

internal static class RetainedSessionClient
{
    internal static async Task ProbeAsync(CompanionConfig config, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null)
    {
        using var handler = new HttpClientHandler { AllowAutoRedirect = false, UseCookies = false };
        handler.ServerCertificateCustomValidationCallback = (_, cert, chain, errors) =>
            RegistrationCertificate.Accept(cert, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow);
        using var client = new HttpClient(handler) { BaseAddress = Origin(config, isolatedTestOrigin), Timeout = TimeSpan.FromSeconds(8), MaxResponseContentBufferSize = 16384 };
        using var response = await client.GetAsync("/health", cancellationToken);
        response.EnsureSuccessStatusCode();
        var value = JsonNode.Parse(await response.Content.ReadAsStringAsync(cancellationToken), documentOptions: new JsonDocumentOptions { MaxDepth = 8 });
        if (value?["status"]?.ToString() != "prototype" || value["enginePlaytested"]?.GetValue<bool>() != false)
            throw new IOException("ที่อยู่นี้ไม่ใช่ Gateway ชุดทดลอง กรุณาตรวจพอร์ต8444และไฟล์ตั้งค่าจาก Server");
    }
    internal static Uri Origin(CompanionConfig config, Uri? isolatedTestOrigin = null)
    {
        if (isolatedTestOrigin is null) return config.GatewayUri();
        if (Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE") != "1" ||
            isolatedTestOrigin.Scheme != "http" || !isolatedTestOrigin.IsLoopback ||
            isolatedTestOrigin.AbsolutePath != "/" || isolatedTestOrigin.UserInfo != "" || isolatedTestOrigin.Query != "" || isolatedTestOrigin.Fragment != "")
            throw new InvalidOperationException("ตัวทดสอบใช้ HTTP ได้เฉพาะ loopback ที่แยกไว้");
        return isolatedTestOrigin;
    }
    static async Task<JsonNode> RequestAsync(CompanionConfig config, string token, bool close, CancellationToken cancellationToken, Uri? isolatedTestOrigin)
    {
        if (token.Length != 43 || token.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not '-' and not '_'))
            throw new InvalidOperationException("ข้อมูลเซสชันร้านไม่ถูกต้อง");
        using var handler = new HttpClientHandler { AllowAutoRedirect = false, UseCookies = false };
        handler.ServerCertificateCustomValidationCallback = (_, cert, chain, errors) =>
            RegistrationCertificate.Accept(cert, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow);
        using var client = new HttpClient(handler) { BaseAddress = Origin(config, isolatedTestOrigin), Timeout = TimeSpan.FromSeconds(12), MaxResponseContentBufferSize = 65536 };
        using var request = new HttpRequestMessage(close ? HttpMethod.Post : HttpMethod.Get, close ? "/session/close" : "/session/status");
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        using var response = await client.SendAsync(request, cancellationToken);
        if (response.StatusCode is HttpStatusCode.Unauthorized or HttpStatusCode.NotFound)
            throw new SessionUnavailableException("ไม่พบเซสชันร้านเดิม อาจปิดไปแล้วหรือ Gateway เริ่มใหม่");
        if (!response.IsSuccessStatusCode) throw new IOException("Gateway ยังไม่พร้อม กรุณาตรวจรายงานฝั่ง Server");
        return JsonNode.Parse(await response.Content.ReadAsStringAsync(cancellationToken), documentOptions: new JsonDocumentOptions { MaxDepth = 12 })
            ?? throw new IOException("ข้อมูลตอบกลับจาก Gateway ไม่ครบ");
    }
    internal static Task<JsonNode> StatusAsync(CompanionConfig config, string token, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null) =>
        RequestAsync(config, token, false, cancellationToken, isolatedTestOrigin);
    internal static async Task CloseAsync(CompanionConfig config, string token, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null) =>
        _ = await RequestAsync(config, token, true, cancellationToken, isolatedTestOrigin);
}
internal sealed class SessionUnavailableException(string message) : IOException(message);

// Opaque game bytes are tunneled without decrypting, replaying, synthesizing or
// filtering native packets. Only our separate WebSocket text controls are new.
internal sealed class BridgeTransport(CompanionConfig config, Uri? isolatedTestOrigin = null) : IBridgeTransport
{
    readonly Uri origin = RetainedSessionClient.Origin(config, isolatedTestOrigin);
    readonly CancellationTokenSource lifetime = new();
    readonly SemaphoreSlim sendLock = new(1, 1);
    readonly TaskCompletionSource ready = new(TaskCreationOptions.RunContinuationsAsynchronously);
    TaskCompletionSource? detachReply;
    TaskCompletionSource? detachResolution;
    TcpListener? listener;
    TcpClient? local;
    ClientWebSocket? socket;
    Task? run;
    volatile bool detached;
    bool started, disposed;
    public string? SessionToken { get; private set; }
    public BridgeView State { get; private set; } = new("waiting", false, false, "ยังไม่ได้เริ่มตัวเชื่อมต่อ");
    public event Action<BridgeView>? Changed;

    void Update(string stage, bool shopActive, string message)
    {
        if (detached && stage != "detached") return;
        State = new(stage, shopActive, detached, message);
        try { Changed?.Invoke(State); } catch { /* UI observer cannot change socket ownership. */ }
    }
    public async Task StartAsync(CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        if (started || disposed) throw new InvalidOperationException("ตัวเชื่อมต่อนี้เริ่มไปแล้ว");
        if (config.LocalPort != 17001) throw new InvalidOperationException("Client ชุดทดลองนี้ใช้พอร์ตในเครื่อง17001เท่านั้น");
        // Probe TLS, the configured pin and the service type before launching
        // the native game, so a bad Gateway does not strand a login ticket.
        await RetainedSessionClient.ProbeAsync(config, cancellationToken, isolatedTestOrigin);
        listener = new TcpListener(IPAddress.Loopback, config.LocalPort);
        listener.ExclusiveAddressUse = true;
        listener.Start(1); started = true;
        Update("waiting", false, "ตัวเชื่อมต่อพร้อม รอเกมเชื่อมเข้าฝั่ง Agent");
        run = RunAsync(lifetime.Token);
    }
    async Task RunAsync(CancellationToken cancellationToken)
    {
        Task? input = null, output = null, poll = null;
        try
        {
            local = await listener!.AcceptTcpClientAsync(cancellationToken);
            listener.Stop(); local.NoDelay = true;
            socket = new ClientWebSocket();
            socket.Options.KeepAliveInterval = TimeSpan.FromSeconds(20);
            socket.Options.RemoteCertificateValidationCallback = (_, certificate, chain, errors) =>
            {
                using var copy = certificate is null ? null : new System.Security.Cryptography.X509Certificates.X509Certificate2(certificate);
                return RegistrationCertificate.Accept(copy, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow);
            };
            var wsUri = new UriBuilder(origin) { Scheme = origin.Scheme == "https" ? "wss" : "ws", Path = "/tunnel" }.Uri;
            Update("connecting", false, "กำลังเชื่อม Gateway สำหรับชุดทดลอง");
            await socket.ConnectAsync(wsUri, cancellationToken);
            output = ReceiveAsync(cancellationToken);
            await ready.Task.WaitAsync(TimeSpan.FromSeconds(12), cancellationToken);
            input = ForwardNativeAsync(cancellationToken); poll = PollAsync(cancellationToken);
            await Task.WhenAny(input, output);
            if (detachResolution is { Task.IsCompleted: false } resolving)
            {
                // Let the independent HTTP status resolve a lost detach ACK
                // before closing the native game's local socket.
                if (output.IsCompleted)
                    detachReply?.TrySetException(new IOException("การตอบกลับฝากร้านขาด กำลังตรวจสถานะจาก Gateway"));
                await resolving.Task.WaitAsync(cancellationToken);
            }
            // The form stops only the child it owns, after DetachAsync confirms
            // success. Keep its socket open until that child actually exits.
            if (detached) await input;
            if (input.IsFaulted) await input;
            if (!detached && output.IsFaulted) await output;
        }
        catch (OperationCanceledException) when (lifetime.IsCancellationRequested) { }
        catch (Exception e) when (e is IOException or WebSocketException or SocketException or TimeoutException or JsonException or HttpRequestException)
        {
            ready.TrySetException(new IOException("เชื่อม Gateway ไม่สำเร็จ ตรวจพอร์ต ใบรับรอง และการตั้งค่า Server"));
            detachReply?.TrySetException(new IOException("ยังยืนยันโหมดออฟไลน์ไม่ได้ จึงไม่ปิดเกมให้อัตโนมัติ"));
            if (!detached) Update("error", false, "การเชื่อมต่อชุดทดลองขาด ตรวจ Gateway และใบรับรองก่อนลองใหม่");
        }
        finally
        {
            lifetime.Cancel(); local?.Dispose(); listener?.Stop(); socket?.Abort(); socket?.Dispose();
            foreach (var task in new[] { input, output, poll })
                if (task is not null) try { await task; } catch { }
            detachReply?.TrySetException(new IOException("การเชื่อมต่อปิดก่อนยืนยันฝากร้าน"));
            if (!detached && State.Stage != "error") Update("closed", false, "การเชื่อมต่อเกมปิดตามปกติ ร้านไม่ได้ถูกฝากไว้");
        }
    }
    async Task ForwardNativeAsync(CancellationToken cancellationToken)
    {
        byte[] buffer = new byte[32768]; var stream = local!.GetStream();
        while (true)
        {
            int count = await stream.ReadAsync(buffer, cancellationToken); if (count == 0) return;
            await sendLock.WaitAsync(cancellationToken);
            try
            {
                if (!detached) await socket!.SendAsync(buffer.AsMemory(0, count), WebSocketMessageType.Binary, true, cancellationToken);
            }
            finally { sendLock.Release(); }
        }
    }
    async Task ReceiveAsync(CancellationToken cancellationToken)
    {
        byte[] buffer = new byte[32768]; using var text = new MemoryStream();
        while (socket!.State is WebSocketState.Open or WebSocketState.CloseSent)
        {
            var message = await socket.ReceiveAsync(buffer.AsMemory(), cancellationToken);
            if (message.MessageType == WebSocketMessageType.Close) return;
            if (message.MessageType == WebSocketMessageType.Binary)
            {
                if (text.Length != 0) throw new IOException("ชนิดข้อความ Gateway ไม่ตรงลำดับ");
                if (!detached) await local!.GetStream().WriteAsync(buffer.AsMemory(0, message.Count), cancellationToken);
                continue;
            }
            if (text.Length + message.Count > 8192) throw new IOException("ข้อความควบคุม Gateway ใหญ่เกินขอบเขต");
            text.Write(buffer, 0, message.Count); if (!message.EndOfMessage) continue;
            var value = JsonNode.Parse(text.GetBuffer().AsSpan(0, (int)text.Length), documentOptions: new JsonDocumentOptions { MaxDepth = 8 }); text.SetLength(0);
            switch (value?["type"]?.ToString())
            {
                case "ready":
                    string? token = value["token"]?.ToString();
                    if (SessionToken is not null || token is null || token.Length != 43 || token.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not '-' and not '_')) throw new IOException("ข้อมูลเซสชันไม่ถูกต้อง");
                    SessionToken = token; Update("attached", false, "เชื่อมเกมผ่าน Gateway แล้ว ตั้งร้านในเกมตามปกติ"); ready.TrySetResult(); break;
                case "detached":
                    if (detachReply is null || detachReply.Task.IsCompleted) throw new IOException("Gateway ยืนยันโหมดออฟไลน์โดยไม่ได้ร้องขอ");
                    detached = true; Update("detached", true, "Gateway ยืนยันคงการเชื่อมต่อร้านแล้ว ปิดเฉพาะเกมที่ตัวช่วยเปิดได้");
                    detachReply.TrySetResult(); return;
                case "detach-rejected":
                    detachReply?.TrySetException(new InvalidOperationException("ยังไม่พบการเปิดร้านที่ Server ยืนยัน กรุณาตั้งร้านในเกมก่อน")); break;
            }
        }
    }
    async Task PollAsync(CancellationToken cancellationToken)
    {
        while (!cancellationToken.IsCancellationRequested && !detached)
        {
            try
            {
                var status = await RetainedSessionClient.StatusAsync(config, SessionToken!, cancellationToken, isolatedTestOrigin);
                if (!detached)
                {
                    bool active = status["shopActive"]?.GetValue<bool>() == true;
                    Update("attached", active, active ? "Server ยืนยันว่าร้านเปิดอยู่ สามารถกดฝากร้านและออกเกมได้" : "เชื่อมเกมแล้ว กรุณาตั้งร้านในเกมก่อนฝากร้าน");
                }
            }
            catch (Exception e) when (e is HttpRequestException or IOException or JsonException) { /* Detach endpoint remains authoritative. */ }
            await Task.Delay(TimeSpan.FromSeconds(2), cancellationToken);
        }
    }
    public async Task DetachAsync(CancellationToken cancellationToken)
    {
        if (disposed || detached || !ready.Task.IsCompletedSuccessfully || socket?.State != WebSocketState.Open)
            throw new InvalidOperationException("ยังเชื่อมเกมไม่ครบ จึงฝากร้านไม่ได้");
        if (detachReply is { Task.IsCompleted: false }) throw new InvalidOperationException("กำลังรอ Server ยืนยันฝากร้าน");
        var pending = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously); detachReply = pending;
        var resolution = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously); detachResolution = resolution;
        try
        {
            try
            {
                await sendLock.WaitAsync(cancellationToken);
                try { await socket.SendAsync(Encoding.UTF8.GetBytes("{\"type\":\"detach\"}"), WebSocketMessageType.Text, true, cancellationToken); }
                finally { sendLock.Release(); }
                // A cancelled caller cannot turn an ambiguous reply into
                // permission to stop the native game.
                await pending.Task.WaitAsync(TimeSpan.FromSeconds(12));
            }
            catch (Exception e) when (e is IOException or TimeoutException or WebSocketException or SocketException)
            {
                var status = await RetainedSessionClient.StatusAsync(config, SessionToken!, cancellationToken, isolatedTestOrigin);
                if (status["state"]?.ToString() != "detached") throw new IOException("Gateway ยังไม่ยืนยันฝากร้าน จึงไม่ปิดเกมให้อัตโนมัติ");
                detached = true; Update("detached", true, "ตรวจยืนยันจาก Gateway ว่าคงการเชื่อมต่อร้านแล้ว");
            }
        }
        finally { resolution.TrySetResult(); }
    }
    public async ValueTask DisposeAsync()
    {
        if (disposed) return; disposed = true; lifetime.Cancel(); listener?.Stop(); local?.Dispose(); socket?.Abort();
        if (run is not null) try { await run; } catch { }
        lifetime.Dispose(); sendLock.Dispose();
    }
}
