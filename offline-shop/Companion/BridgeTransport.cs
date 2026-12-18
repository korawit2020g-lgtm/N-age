using System.Diagnostics;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Security;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Runtime.InteropServices;
using System.Security.Authentication;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Threading.Channels;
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
    void SetExpectedProcessId(int? processId) { }
}

// Bridge guard failures with fixed, user-facing Thai text.
internal class BridgeStateException(string message) : InvalidOperationException(message);
// The Gateway definitively refused the detach (shop not active): nothing was
// retained, so local retained-session state may be cleared.
internal sealed class DetachRejectedException(string message) : BridgeStateException(message);

// Shape-checked accessors: wrong-shape Gateway JSON never throws raw .NET
// InvalidOperationException text into the UI; it reads as "missing".
internal static class GatewayJson
{
    internal static string? Text(JsonNode? node, string key)
    {
        try { return node is JsonObject o && o[key] is JsonValue v && v.TryGetValue<string>(out var s) ? s : null; }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException) { return null; }
    }
    internal static bool? Flag(JsonNode? node, string key)
    {
        try { return node is JsonObject o && o[key] is JsonValue v && v.TryGetValue<bool>(out var b) ? b : null; }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException) { return null; }
    }
}

internal static class RetainedSessionClient
{
    internal static HttpClient CreateClient(CompanionConfig config, Uri? isolatedTestOrigin, TimeSpan timeout, int maximumResponseBytes)
    {
        var handler = new HttpClientHandler
        {
            AllowAutoRedirect = false,
            UseCookies = false,
            CheckCertificateRevocationList = true,
            SslProtocols = SslProtocols.Tls12 | SslProtocols.Tls13
        };
        handler.ServerCertificateCustomValidationCallback = (_, cert, chain, errors) =>
            RegistrationCertificate.Accept(cert, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow);
        try
        {
            return new HttpClient(handler, disposeHandler: true)
            { BaseAddress = Origin(config, isolatedTestOrigin), Timeout = timeout, MaxResponseContentBufferSize = maximumResponseBytes };
        }
        catch { handler.Dispose(); throw; }
    }
    internal static async Task ProbeAsync(CompanionConfig config, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null)
    {
        using var client = CreateClient(config, isolatedTestOrigin, TimeSpan.FromSeconds(8), 16384);
        using var response = await client.GetAsync("/health", cancellationToken);
        response.EnsureSuccessStatusCode();
        var value = JsonNode.Parse(await response.Content.ReadAsStringAsync(cancellationToken), documentOptions: new JsonDocumentOptions { MaxDepth = 8 });
        if (GatewayJson.Text(value, "status") != "prototype" || GatewayJson.Flag(value, "enginePlaytested") != false)
            throw new GatewayProtocolException("ที่อยู่นี้ไม่ใช่ Gateway ชุดทดลอง กรุณาตรวจพอร์ต8444และไฟล์ตั้งค่าจาก Server");
    }
    internal static Uri Origin(CompanionConfig config, Uri? isolatedTestOrigin = null)
    {
        var configured = config.GatewayUri();
        if (isolatedTestOrigin is null)
        {
            bool isIpLiteral = configured.HostNameType is UriHostNameType.IPv4 or UriHostNameType.IPv6 ||
                               IPAddress.TryParse(configured.DnsSafeHost, out _);
            if (isIpLiteral && string.IsNullOrEmpty(config.CertificateSha256) &&
                Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE") != "1")
                throw new CompanionException("การเชื่อมต่อ Gateway ผ่าน IP โดยตรงต้องระบุ CertificateSha256 ใน Nage9-Offline-Shop.json");
            return configured;
        }
        if (Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE") != "1" ||
            isolatedTestOrigin.Scheme != "http" || !isolatedTestOrigin.IsLoopback ||
            isolatedTestOrigin.AbsolutePath != "/" || isolatedTestOrigin.UserInfo != "" || isolatedTestOrigin.Query != "" || isolatedTestOrigin.Fragment != "")
            throw new InvalidOperationException("ตัวทดสอบใช้ HTTP ได้เฉพาะ loopback ที่แยกไว้");
        return isolatedTestOrigin;
    }
    static async Task<JsonNode> RequestAsync(HttpClient client, string token, bool close, CancellationToken cancellationToken)
    {
        if (token.Length != 43 || token.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not '-' and not '_'))
            throw new BridgeStateException("ข้อมูลเซสชันร้านไม่ถูกต้อง");
        using var request = new HttpRequestMessage(close ? HttpMethod.Post : HttpMethod.Get, close ? "/session/close" : "/session/status");
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        using var response = await client.SendAsync(request, cancellationToken);
        if (response.StatusCode is HttpStatusCode.Unauthorized or HttpStatusCode.NotFound)
            throw new SessionUnavailableException("ไม่พบเซสชันร้านเดิม อาจปิดไปแล้วหรือ Gateway เริ่มใหม่");
        if (!response.IsSuccessStatusCode) throw new IOException("Gateway ยังไม่พร้อม กรุณาตรวจรายงานฝั่ง Server");
        var value = JsonNode.Parse(await response.Content.ReadAsStringAsync(cancellationToken), documentOptions: new JsonDocumentOptions { MaxDepth = 12 });
        return value as JsonObject ?? throw new GatewayProtocolException("ข้อมูลตอบกลับจาก Gateway ไม่ครบ");
    }
    static async Task<JsonNode> RequestAsync(CompanionConfig config, string token, bool close, CancellationToken cancellationToken, Uri? isolatedTestOrigin)
    {
        using var client = CreateClient(config, isolatedTestOrigin, TimeSpan.FromSeconds(12), 65536);
        return await RequestAsync(client, token, close, cancellationToken);
    }
    internal static Task<JsonNode> StatusAsync(HttpClient client, string token, CancellationToken cancellationToken) =>
        RequestAsync(client, token, false, cancellationToken);
    internal static Task<JsonNode> StatusAsync(CompanionConfig config, string token, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null) =>
        RequestAsync(config, token, false, cancellationToken, isolatedTestOrigin);
    internal static async Task CloseAsync(CompanionConfig config, string token, CancellationToken cancellationToken, Uri? isolatedTestOrigin = null) =>
        _ = await RequestAsync(config, token, true, cancellationToken, isolatedTestOrigin);
}
internal sealed class SessionUnavailableException(string message) : IOException(message);
// Gateway answered, but with a body of the wrong shape (not transient).
internal sealed class GatewayProtocolException(string message) : IOException(message);

// Opaque game bytes are tunneled without decrypting, replaying, synthesizing or
// filtering native packets. Only our separate WebSocket text controls are new.
internal sealed class BridgeTransport : IBridgeTransport
{
    internal static readonly TimeSpan ConnectTimeout = TimeSpan.FromSeconds(15);
    internal static readonly TimeSpan ProbeWindow = TimeSpan.FromMilliseconds(300);
    internal static readonly TimeSpan InputLossGrace = TimeSpan.FromSeconds(3);
    readonly CompanionConfig config;
    readonly Uri? isolatedTestOrigin;
    readonly Uri origin;
    readonly bool enforceExpectedPid;
    readonly TaskCompletionSource<int> expectedPidReady = new(TaskCreationOptions.RunContinuationsAsynchronously);
    readonly CancellationTokenSource lifetime = new();
    readonly SemaphoreSlim sendLock = new(1, 1);
    readonly object updateGate = new();
    readonly TaskCompletionSource ready = new(TaskCreationOptions.RunContinuationsAsynchronously);
    volatile TaskCompletionSource? detachReply;
    volatile TaskCompletionSource? detachResolution;
    // Incomplete while a detach request is unresolved. Local game bytes are
    // held (not sent, not dropped) until the Gateway accepts or refuses.
    volatile TaskCompletionSource? forwardGate;
    volatile TcpListener? listener;
    volatile TcpClient? local;
    volatile ClientWebSocket? socket;
    volatile HttpClient? pollClient;
    volatile Task? run, sendLoop;
    volatile bool detached, started, disposed;
    volatile string? sessionToken;
    volatile BridgeView state = new("waiting", false, false, "ยังไม่ได้เริ่มตัวเชื่อมต่อ");

    internal BridgeTransport(CompanionConfig config, Uri? isolatedTestOrigin = null, int? expectedPid = null, bool? enforceProcessId = null)
    {
        this.config = config;
        this.isolatedTestOrigin = isolatedTestOrigin;
        origin = RetainedSessionClient.Origin(config, isolatedTestOrigin);
        enforceExpectedPid = enforceProcessId ?? (expectedPid is > 0 || isolatedTestOrigin is null);
        if (expectedPid is > 0) expectedPidReady.TrySetResult(expectedPid.Value);
    }

    public string? SessionToken => sessionToken;
    public BridgeView State => state;
    public event Action<BridgeView>? Changed;

    public void SetExpectedProcessId(int? processId)
    {
        if (processId is > 0) expectedPidReady.TrySetResult(processId.Value);
    }

    void Update(string stage, bool shopActive, string message, string? onlyFromStage = null)
    {
        lock (updateGate)
        {
            if (detached && stage != "detached") return;
            if (onlyFromStage is not null && state.Stage != onlyFromStage) return;
            state = new(stage, shopActive, detached, message);
            try { Changed?.Invoke(state); } catch { /* UI observer cannot change socket ownership. */ }
        }
    }
    public async Task StartAsync(CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        if (started || disposed) throw new BridgeStateException("ตัวเชื่อมต่อนี้เริ่มไปแล้ว");
        if (config.LocalPort != 17001) throw new BridgeStateException("Client ชุดทดลองนี้ใช้พอร์ตในเครื่อง17001เท่านั้น");
        // Probe TLS, the configured pin and the service type before launching
        // the native game, so a bad Gateway does not strand a login ticket.
        await RetainedSessionClient.ProbeAsync(config, cancellationToken, isolatedTestOrigin);
        var bound = new TcpListener(IPAddress.Loopback, config.LocalPort);
        bound.ExclusiveAddressUse = true;
        bound.Start(4); listener = bound; started = true;
        Update("waiting", false, "ตัวเชื่อมต่อพร้อม รอเกมเชื่อมเข้าฝั่ง Agent");
        run = RunAsync(lifetime.Token);
    }
    // A local probe (port scanner, stray connect) that closes without sending
    // anything must not consume the single game slot. When an expected game PID
    // is enforced, any connection not owned by that exact process is rejected
    // immediately while keeping the listener open for the real N-Age-Play.exe.
    async Task<TcpClient> AcceptGameAsync(CancellationToken cancellationToken)
    {
        int? requiredPid = enforceExpectedPid
            ? await expectedPidReady.Task.WaitAsync(cancellationToken)
            : null;
        while (true)
        {
            var candidate = await listener!.AcceptTcpClientAsync(cancellationToken);
            if (requiredPid is > 0)
            {
                int? ownerPid = TryGetLoopbackClientProcessId(candidate.Client);
                if (ownerPid != requiredPid.Value)
                {
                    candidate.Dispose();
                    continue;
                }
            }
            bool closedEmpty;
            try { closedEmpty = await ClosedWithoutDataAsync(candidate.Client, ProbeWindow, cancellationToken); }
            catch { candidate.Dispose(); throw; }
            if (!closedEmpty) return candidate;
            candidate.Dispose();
        }
    }

    private const int AfInet = 2;
    private const int TcpTableOwnerPidConnections = 4;
    private const uint NoError = 0;
    private const uint ErrorInsufficientBuffer = 122;

    [StructLayout(LayoutKind.Sequential)]
    private struct MibTcpRowOwnerPid
    {
        public uint State;
        public uint LocalAddr;
        public uint LocalPort;
        public uint RemoteAddr;
        public uint RemotePort;
        public uint OwningPid;
    }

    [DllImport("iphlpapi.dll", SetLastError = true)]
    private static extern uint GetExtendedTcpTable(
        IntPtr pTcpTable,
        ref int dwOutBufLen,
        bool sort,
        int ipVersion,
        int tblClass,
        uint reserved);

    internal static int? TryGetLoopbackClientProcessId(Socket acceptedSocket)
    {
        if (acceptedSocket.LocalEndPoint is not IPEndPoint localEndPoint ||
            acceptedSocket.RemoteEndPoint is not IPEndPoint remoteEndPoint)
            return null;

        IPAddress serverIp = localEndPoint.Address.IsIPv4MappedToIPv6 ? localEndPoint.Address.MapToIPv4() : localEndPoint.Address;
        IPAddress clientIp = remoteEndPoint.Address.IsIPv4MappedToIPv6 ? remoteEndPoint.Address.MapToIPv4() : remoteEndPoint.Address;
        if (serverIp.AddressFamily != AddressFamily.InterNetwork || clientIp.AddressFamily != AddressFamily.InterNetwork)
            return null;

        uint expectedClientAddr = BitConverter.ToUInt32(clientIp.GetAddressBytes(), 0);
        uint expectedServerAddr = BitConverter.ToUInt32(serverIp.GetAddressBytes(), 0);
        int expectedClientPort = remoteEndPoint.Port;
        int expectedServerPort = localEndPoint.Port;

        int bufferLength = 0;
        uint result = GetExtendedTcpTable(IntPtr.Zero, ref bufferLength, false, AfInet, TcpTableOwnerPidConnections, 0);
        if (result != ErrorInsufficientBuffer && result != NoError) return null;

        for (int attempt = 0; attempt < 4; attempt++)
        {
            if (bufferLength < sizeof(int)) return null;
            IntPtr buffer = Marshal.AllocHGlobal(bufferLength);
            try
            {
                result = GetExtendedTcpTable(buffer, ref bufferLength, false, AfInet, TcpTableOwnerPidConnections, 0);
                if (result == ErrorInsufficientBuffer) continue;
                if (result != NoError) return null;

                int rowCount = Marshal.ReadInt32(buffer);
                int rowSize = Marshal.SizeOf<MibTcpRowOwnerPid>();
                IntPtr rowPtr = IntPtr.Add(buffer, sizeof(int));
                for (int i = 0; i < rowCount; i++)
                {
                    var row = Marshal.PtrToStructure<MibTcpRowOwnerPid>(rowPtr);
                    int rowLocalPort = ((int)(row.LocalPort & 0xFF) << 8) | (int)((row.LocalPort >> 8) & 0xFF);
                    int rowRemotePort = ((int)(row.RemotePort & 0xFF) << 8) | (int)((row.RemotePort >> 8) & 0xFF);
                    if (row.LocalAddr == expectedClientAddr &&
                        rowLocalPort == expectedClientPort &&
                        row.RemoteAddr == expectedServerAddr &&
                        rowRemotePort == expectedServerPort)
                    {
                        return unchecked((int)row.OwningPid);
                    }
                    rowPtr = IntPtr.Add(rowPtr, rowSize);
                }
                return null;
            }
            finally { Marshal.FreeHGlobal(buffer); }
        }
        return null;
    }

    static async Task<bool> ClosedWithoutDataAsync(Socket candidate, TimeSpan window, CancellationToken cancellationToken)
    {
        var clock = Stopwatch.StartNew();
        while (clock.Elapsed < window)
        {
            try
            {
                // Readable with nothing buffered means FIN/RST: closed empty.
                if (candidate.Poll(0, SelectMode.SelectRead)) return candidate.Available == 0;
            }
            catch (SocketException) { return true; }
            await Task.Delay(25, cancellationToken);
        }
        return false;
    }
    async Task RunAsync(CancellationToken cancellationToken)
    {
        Task? input = null, output = null, poll = null;
        HttpMessageInvoker? wsInvoker = null;
        try
        {
            var game = await AcceptGameAsync(cancellationToken); local = game;
            listener?.Stop(); game.NoDelay = true;
            var ws = new ClientWebSocket(); socket = ws;
            ws.Options.KeepAliveInterval = TimeSpan.FromSeconds(20);
            ws.Options.KeepAliveTimeout = TimeSpan.FromSeconds(60);
            if (!string.IsNullOrEmpty(config.TunnelAuthToken))
                ws.Options.SetRequestHeader("X-Gateway-Token", config.TunnelAuthToken);
            var wsHandler = new SocketsHttpHandler
            {
                AllowAutoRedirect = false,
                UseCookies = false,
                SslOptions = new SslClientAuthenticationOptions
                {
                    EnabledSslProtocols = SslProtocols.Tls12 | SslProtocols.Tls13,
                    CertificateRevocationCheckMode = isolatedTestOrigin is null && !origin.IsLoopback
                        ? X509RevocationMode.Online
                        : X509RevocationMode.NoCheck,
                    RemoteCertificateValidationCallback = (_, certificate, chain, errors) =>
                    {
                        using var copy = certificate is null ? null : new X509Certificate2(certificate);
                        return RegistrationCertificate.Accept(copy, chain, errors, config.CertificateSha256, DateTimeOffset.UtcNow);
                    }
                }
            };
            wsInvoker = new HttpMessageInvoker(wsHandler, disposeHandler: true);
            var wsUri = new UriBuilder(origin) { Scheme = origin.Scheme == "https" ? "wss" : "ws", Path = "/tunnel" }.Uri;
            Update("connecting", false, "กำลังเชื่อม Gateway สำหรับชุดทดลอง");
            using (var connect = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken))
            {
                connect.CancelAfter(ConnectTimeout);
                try { await ws.ConnectAsync(wsUri, wsInvoker, connect.Token); }
                catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
                { throw new TimeoutException("เชื่อม Gateway ไม่ทันเวลา"); }
            }
            output = ReceiveAsync(cancellationToken);
            await Task.WhenAny(ready.Task, output).WaitAsync(TimeSpan.FromSeconds(12), cancellationToken);
            if (!ready.Task.IsCompleted) { await output; throw new IOException("Gateway ปิดการเชื่อมต่อก่อนพร้อมใช้งาน"); }
            input = ForwardNativeAsync(cancellationToken); poll = PollAsync(cancellationToken);
            await Task.WhenAny(input, output);
            if (detachResolution is { Task.IsCompleted: false } resolving)
            {
                // Let the reply or the independent HTTP status resolve the detach
                // before closing the native game's local socket. If the game side
                // ended first, give the reply only a short grace period.
                var reply = detachReply;
                if (!output.IsCompleted && reply is not null)
                    await Task.WhenAny(output, reply.Task, Task.Delay(InputLossGrace, cancellationToken));
                if (reply is { Task.IsCompleted: false })
                    reply.TrySetException(new IOException("การตอบกลับฝากร้านขาด กำลังตรวจสถานะจาก Gateway"));
                await resolving.Task.WaitAsync(cancellationToken);
            }
            // The form stops only the child it owns, after DetachAsync confirms
            // success. Keep its socket open until that child actually exits.
            if (detached) await input;
            if (input.IsFaulted) await input;
            if (!detached && output.IsFaulted) await output;
        }
        catch (OperationCanceledException) when (lifetime.IsCancellationRequested) { }
        catch (Exception e) when (e is IOException or WebSocketException or SocketException or TimeoutException or JsonException or HttpRequestException or InvalidOperationException or OperationCanceledException)
        {
            ready.TrySetException(new IOException("เชื่อม Gateway ไม่สำเร็จ ตรวจพอร์ต ใบรับรอง และการตั้งค่า Server"));
            detachReply?.TrySetException(new IOException("ยังยืนยันโหมดออฟไลน์ไม่ได้ จึงไม่ปิดเกมให้อัตโนมัติ"));
            if (!detached) Update("error", false, "การเชื่อมต่อชุดทดลองขาด ตรวจ Gateway และใบรับรองก่อนลองใหม่");
        }
        finally
        {
            lifetime.Cancel(); local?.Dispose(); listener?.Stop(); socket?.Abort(); socket?.Dispose(); wsInvoker?.Dispose();
            foreach (var task in new[] { input, output, poll, sendLoop })
                if (task is not null) try { await task; } catch { }
            detachReply?.TrySetException(new IOException("การเชื่อมต่อปิดก่อนยืนยันฝากร้าน"));
            if (!detached && state.Stage is not ("error" or "closed")) Update("closed", false, "การเชื่อมต่อเกมปิดตามปกติ ร้านไม่ได้ถูกฝากไว้");
        }
    }
    async Task ForwardNativeAsync(CancellationToken cancellationToken)
    {
        // Reading the game socket and sending to the WebSocket are decoupled, so
        // game EOF is observed even while a detach holds outgoing bytes.
        var channel = Channel.CreateBounded<byte[]>(new BoundedChannelOptions(64)
        { SingleReader = true, SingleWriter = true, FullMode = BoundedChannelFullMode.Wait });
        var sender = SendNativeAsync(channel, cancellationToken); sendLoop = sender;
        byte[] buffer = new byte[32768]; var stream = local!.GetStream();
        try
        {
            while (true)
            {
                int count = await stream.ReadAsync(buffer, cancellationToken); if (count == 0) break;
                // After an accepted detach, post-detach game bytes are drained
                // and discarded; they never reach the closing WebSocket.
                if (detached) continue;
                await channel.Writer.WriteAsync(buffer.AsSpan(0, count).ToArray(), cancellationToken);
            }
        }
        catch (ChannelClosedException) { await sender; throw; }
        finally { channel.Writer.TryComplete(); }
        // Normal EOF flushes the game's final bytes; EOF during a pending detach
        // returns at once so the detach is resolved promptly.
        if (sender.IsFaulted || forwardGate is not { Task.IsCompleted: false }) await sender;
    }
    async Task SendNativeAsync(Channel<byte[]> channel, CancellationToken cancellationToken)
    {
        try
        {
            await foreach (var chunk in channel.Reader.ReadAllAsync(cancellationToken))
            {
                while (!detached)
                {
                    Task? hold = null;
                    await sendLock.WaitAsync(cancellationToken);
                    try
                    {
                        if (detached) break;
                        // Held (not sent, not dropped) while a detach is unresolved.
                        if (forwardGate is { Task.IsCompleted: false } gate) hold = gate.Task;
                        else
                        {
                            try { await socket!.SendAsync(chunk, WebSocketMessageType.Binary, true, cancellationToken); }
                            catch (Exception e) when (detached && e is WebSocketException or IOException or ObjectDisposedException) { }
                            break;
                        }
                    }
                    finally { sendLock.Release(); }
                    await hold!.WaitAsync(cancellationToken);
                }
            }
        }
        catch (Exception e) { channel.Writer.TryComplete(e); throw; }
    }
    async Task ReceiveAsync(CancellationToken cancellationToken)
    {
        byte[] buffer = new byte[32768]; using var text = new MemoryStream();
        var ws = socket!;
        while (ws.State is WebSocketState.Open or WebSocketState.CloseSent)
        {
            var message = await ws.ReceiveAsync(buffer.AsMemory(), cancellationToken);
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
            if (value is not JsonObject) throw new IOException("ข้อความควบคุมจาก Gateway ไม่ถูกต้อง");
            switch (GatewayJson.Text(value, "type"))
            {
                case "ready":
                    string? token = GatewayJson.Text(value, "token");
                    if (sessionToken is not null || token is null || token.Length != 43 || token.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not '-' and not '_')) throw new IOException("ข้อมูลเซสชันไม่ถูกต้อง");
                    sessionToken = token; Update("attached", false, "เชื่อมเกมผ่าน Gateway แล้ว ตั้งร้านในเกมตามปกติ"); ready.TrySetResult(); break;
                case "detached":
                    var reply = detachReply;
                    if (reply is null || reply.Task.IsCompleted) throw new IOException("Gateway ยืนยันโหมดออฟไลน์โดยไม่ได้ร้องขอ");
                    detached = true; Update("detached", true, "Gateway ยืนยันคงการเชื่อมต่อร้านแล้ว ปิดเฉพาะเกมที่ตัวช่วยเปิดได้");
                    reply.TrySetResult(); return;
                case "detach-rejected":
                    detachReply?.TrySetException(new DetachRejectedException("ยังไม่พบการเปิดร้านที่ Server ยืนยัน กรุณาตั้งร้านในเกมก่อน")); break;
            }
        }
    }
    async Task PollAsync(CancellationToken cancellationToken)
    {
        var client = RetainedSessionClient.CreateClient(config, isolatedTestOrigin, TimeSpan.FromSeconds(12), 65536);
        pollClient = client;
        try
        {
            while (!cancellationToken.IsCancellationRequested && !detached)
            {
                try
                {
                    var status = await RetainedSessionClient.StatusAsync(client, sessionToken!, cancellationToken);
                    if (detached || cancellationToken.IsCancellationRequested) return;
                    string? remote = GatewayJson.Text(status, "state");
                    bool? active = GatewayJson.Flag(status, "shopActive");
                    if (remote == "closed")
                    {
                        Update("closed", false, "Server ปิดเซสชันนี้แล้ว ร้านไม่ได้ถูกฝากไว้ โปรดรอ Server บันทึกก่อนเข้าใหม่", "attached");
                        return;
                    }
                    if (remote is not ("attached" or "detached") || active is null)
                    {
                        Update("error", false, "ข้อมูลสถานะจาก Gateway ไม่ถูกต้อง จึงยังไม่อนุญาตให้ฝากร้าน", "attached");
                        return;
                    }
                    // A "detached" status without our ACK is resolved only by DetachAsync.
                    if (remote == "attached")
                        Update("attached", active.Value, active.Value ? "Server ยืนยันว่าร้านเปิดอยู่ สามารถกดฝากร้านและออกเกมได้" : "เชื่อมเกมแล้ว กรุณาตั้งร้านในเกมก่อนฝากร้าน", "attached");
                }
                catch (SessionUnavailableException)
                {
                    Update("closed", false, "Server ไม่พบเซสชันนี้แล้ว ร้านไม่ได้ถูกฝากไว้", "attached");
                    return;
                }
                catch (GatewayProtocolException)
                {
                    Update("error", false, "ข้อมูลสถานะจาก Gateway ไม่ถูกต้อง จึงยังไม่อนุญาตให้ฝากร้าน", "attached");
                    return;
                }
                catch (Exception e) when (e is HttpRequestException or IOException or JsonException) { /* Transient; detach endpoint remains authoritative. */ }
                catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested) { /* HTTP timeout is transient. */ }
                await Task.Delay(TimeSpan.FromSeconds(2), cancellationToken);
            }
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { }
        finally { pollClient = null; client.Dispose(); }
    }
    public async Task DetachAsync(CancellationToken cancellationToken)
    {
        var ws = socket;
        if (disposed || detached || !ready.Task.IsCompletedSuccessfully || ws?.State != WebSocketState.Open)
            throw new BridgeStateException("ยังเชื่อมเกมไม่ครบ จึงฝากร้านไม่ได้");
        if (detachReply is { Task.IsCompleted: false }) throw new BridgeStateException("กำลังรอ Server ยืนยันฝากร้าน");
        var pending = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var resolution = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var gate = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        try
        {
            try
            {
                await sendLock.WaitAsync(cancellationToken);
                try
                {
                    // Close the forward gate under the send lock, before the
                    // request leaves: no game byte can follow the detach intent.
                    detachReply = pending; detachResolution = resolution; forwardGate = gate;
                    await ws.SendAsync(Encoding.UTF8.GetBytes("{\"type\":\"detach\"}"), WebSocketMessageType.Text, true, cancellationToken);
                }
                finally { sendLock.Release(); }
                // A cancelled caller cannot turn an ambiguous reply into
                // permission to stop the native game.
                await pending.Task.WaitAsync(TimeSpan.FromSeconds(12));
            }
            catch (Exception e) when (e is IOException or TimeoutException or WebSocketException or SocketException)
            {
                var status = await RetainedSessionClient.StatusAsync(config, sessionToken!, cancellationToken, isolatedTestOrigin);
                if (GatewayJson.Text(status, "state") != "detached") throw new IOException("Gateway ยังไม่ยืนยันฝากร้าน จึงไม่ปิดเกมให้อัตโนมัติ");
                detached = true; Update("detached", true, "ตรวจยืนยันจาก Gateway ว่าคงการเชื่อมต่อร้านแล้ว");
            }
        }
        finally
        {
            resolution.TrySetResult();
            // Accepted: `detached` is already set, so held bytes are discarded.
            // Refused/unconfirmed: held bytes resume in their original order.
            gate.TrySetResult();
        }
    }
    public async ValueTask DisposeAsync()
    {
        if (disposed) return; disposed = true; lifetime.Cancel(); listener?.Stop(); local?.Dispose(); socket?.Abort();
        var running = run;
        if (running is not null) try { await running; } catch { }
        pollClient?.Dispose();
        lifetime.Dispose();
        // sendLock is intentionally not disposed: a concurrent DetachAsync may
        // still hold it, and SemaphoreSlim without AvailableWaitHandle owns no
        // unmanaged resources.
    }
}
