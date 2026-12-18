using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using Microsoft.AspNetCore.Hosting.Server;
using Microsoft.AspNetCore.Hosting.Server.Features;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.AspNetCore.Builder;
using Microsoft.AspNetCore.Hosting;
using Microsoft.AspNetCore.Http;
using System.Net.WebSockets;
using System.Text;
using NageOfflineCompanion;
using NageOfflineShop.Gateway;

var checks = new List<string>();
void Check(bool ok, string name) { if (!ok) throw new Exception("FAIL: " + name); checks.Add(name); }
async Task Wait(Func<bool> condition)
{ using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(8)); while (!condition()) await Task.Delay(20, stop.Token); }
async Task<byte[]> Read(NetworkStream stream, int count)
{ var buffer = new byte[count]; using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(5)); await stream.ReadExactlyAsync(buffer, stop.Token); return buffer; }
async Task Eof(NetworkStream stream,string message="upstream closes through the native disconnect path")
{ using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(5)); var buffer = new byte[1]; Check(await stream.ReadAsync(buffer, stop.Token) == 0, message); }
async Task OpenWithoutData(NetworkStream stream,string message)
{
    using var stop = new CancellationTokenSource(250);bool open=false;
    try { int count=await stream.ReadAsync(new byte[1],stop.Token); if(count==0)throw new EndOfStreamException("FAIL: "+message+" (socket closed)"); }
    catch(OperationCanceledException) { open=true; }
    Check(open,message);
}
string root = Path.GetFullPath(args[0]);
string? oldMode = Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE");
Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", "1");
var listener = new TcpListener(IPAddress.Loopback, 0); listener.Start();
int upstreamPort = ((IPEndPoint)listener.LocalEndpoint).Port;
await using var app = GatewayApplication.Build(new GatewaySettings { ListenUrl = "http://127.0.0.1:0", UpstreamHost = "127.0.0.1", UpstreamPort = upstreamPort, Testing = true });
try
{
    await app.StartAsync();
    var origin = new Uri(app.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single());
    var config = new CompanionConfig("https://localhost:8444");
    // Strict production endpoint policy is tested before the isolated override.
    try { _ = new BridgeTransport(config, new Uri("http://example.invalid")); throw new Exception("remote HTTP test bypass"); } catch (InvalidOperationException) { Check(true, "internal HTTP test transport cannot target a remote host"); }
    Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", null);
    try { _ = new BridgeTransport(config, origin); throw new Exception("ungated test bypass"); } catch (InvalidOperationException) { Check(true, "internal HTTP fixture requires explicit environment gate"); }
    Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", "1");
    using var deadline = new CancellationTokenSource(TimeSpan.FromSeconds(40)); var ct = deadline.Token;
    byte[] opaque = [4, 0, 0xA1, 0xB2, 0xC3, 0xD4];
    await using (var bridge = new BridgeTransport(config, origin))
    {
        await bridge.StartAsync(ct); Check(bridge.State.Stage == "waiting", "local listener is ready before the game would launch");
        using (var probe = new TcpClient()) { await probe.ConnectAsync(IPAddress.Loopback, 17001, ct); }
        await Task.Delay(600, ct);
        Check(bridge.State.Stage == "waiting" && !listener.Pending(), "a local probe that closes without data does not consume the game slot or open a tunnel");
        var accepted = listener.AcceptTcpClientAsync(ct).AsTask();
        using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);
        using var native = await accepted; var serverStream = native.GetStream(); var clientStream = game.GetStream();
        await Wait(() => bridge.SessionToken is not null);
        Check(bridge.SessionToken!.Length == 43 && bridge.State.Stage == "attached", "transport obtains an owned random session capability");
        await clientStream.WriteAsync(opaque, ct); Check((await Read(serverStream, opaque.Length)).SequenceEqual(opaque), "encrypted client bytes are passed exactly without decrypting or rewriting");
        await serverStream.WriteAsync(opaque, ct); Check((await Read(clientStream, opaque.Length)).SequenceEqual(opaque), "ordinary server bytes are passed exactly to the game");
        bool rejected = false; try { await bridge.DetachAsync(ct); } catch (InvalidOperationException) { rejected = true; }
        Check(rejected && !bridge.State.Detached, "detaching before a successful shop ACK is rejected and does not authorize a game stop");
        byte[] ack = [2, 0, 0x7E, 0x2A];
        await serverStream.WriteAsync(ack.AsMemory(0, 1), ct); await serverStream.WriteAsync(ack.AsMemory(1, 2), ct); await serverStream.WriteAsync(ack.AsMemory(3), ct);
        Check((await Read(clientStream, ack.Length)).SequenceEqual(ack), "split native shop ACK is delivered intact");
        await Wait(() => bridge.State.ShopActive); Check(bridge.State.ShopActive, "authoritative gateway status enables the shop action");
        var status = await RetainedSessionClient.StatusAsync(config, bridge.SessionToken!, ct, origin);
        Check(status["state"]!.ToString() == "attached" && status["shopActive"]!.GetValue<bool>(), "authenticated control status belongs to this attached session");
        await bridge.DetachAsync(ct);
        Check(bridge.State.Detached && bridge.State.Stage == "detached", "detach returns only after the authoritative C-to-S gate is closed");
        string token = bridge.SessionToken!;
        await OpenWithoutData(clientStream,"successful detach keeps the native game socket open until the owned game stops");
        await clientStream.WriteAsync(opaque,ct);
        await OpenWithoutData(clientStream,"native game writes after successful detach do not trigger premature socket cleanup");
        status = await RetainedSessionClient.StatusAsync(config, token, ct, origin);
        Check(status["state"]!.ToString() == "detached", "server session stays retained while the detached native game socket remains open");
        await OpenWithoutData(serverStream,"post-detach client bytes are discarded and no heartbeat or logout bytes reach upstream");
        await serverStream.WriteAsync(opaque, ct); await Task.Delay(50, ct);
        await OpenWithoutData(clientStream,"server traffic is drained without reaching the detached native game");
        Check((await RetainedSessionClient.StatusAsync(config, token, ct, origin))["state"]!.ToString() == "detached", "server traffic is drained while native game shutdown is pending");
        game.Client.Shutdown(SocketShutdown.Send);
        await Eof(clientStream,"native game EOF permits local socket cleanup after confirmed detach");
        await OpenWithoutData(serverStream,"native game EOF leaves the confirmed offline upstream retained");
        bool wrong = false; try { _ = await RetainedSessionClient.StatusAsync(config, new string('x', 43), ct, origin); } catch (SessionUnavailableException) { wrong = true; }
        Check(wrong, "another bearer cannot inspect or claim the retained session");
        await RetainedSessionClient.CloseAsync(config, token, ct, origin); await Eof(serverStream);
        status=await RetainedSessionClient.StatusAsync(config,token,ct,origin);
        Check(status["state"]!.ToString()=="closed"&&status["closeReason"]!.ToString()=="explicit-owner-close","closed owner capability returns bounded diagnostics rather than disappearing");
        await RetainedSessionClient.CloseAsync(config,token,ct,origin);
        Check((await RetainedSessionClient.StatusAsync(config,token,ct,origin))["state"]!.ToString()=="closed","closing the same owned tombstone again is idempotent");
    }
    // Unexpected game loss must use normal cleanup even after opening a shop.
    await using (var bridge = new BridgeTransport(config, origin))
    {
        await bridge.StartAsync(ct); var accepted = listener.AcceptTcpClientAsync(ct).AsTask();
        using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct); using var native = await accepted;
        await Wait(() => bridge.SessionToken is not null); await native.GetStream().WriteAsync(new byte[] { 2, 0, 0x7E, 0x2A }, ct);
        _ = await Read(game.GetStream(), 4); await Wait(() => bridge.State.ShopActive); game.Dispose();
        await Eof(native.GetStream()); await Wait(() => bridge.State.Stage == "closed" || bridge.State.Stage == "error");
        Check(!bridge.State.Detached, "network/game loss never silently becomes offline shop mode");
    }
    foreach (string recoveryState in new[] { "detached", "attached", "unavailable" })
    {
        // A lost response is resolved only by an authenticated status from the
        // same test server. An attached/ambiguous status never permits a kill.
        var builder = WebApplication.CreateBuilder(); builder.WebHost.UseUrls("http://127.0.0.1:0");
        await using var fault = builder.Build(); fault.UseWebSockets();
        fault.MapGet("/health", () => Results.Json(new { status = "prototype", enginePlaytested = false }));
        bool acceptedDetach=recoveryState=="detached";
        string token = new('z', 43); string remoteState = "attached";
        var detachRequested=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var allowRecovery=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        long afterDetachBytes=0;
        fault.MapGet("/session/status", async (HttpContext c) =>
        {
            if(c.Request.Headers.Authorization.ToString()!="Bearer "+token)return Results.Unauthorized();
            if(detachRequested.Task.IsCompleted)await allowRecovery.Task.WaitAsync(c.RequestAborted);
            return remoteState=="unavailable"?Results.StatusCode(503):Results.Json(new { state=remoteState,shopActive=true });
        });
        fault.MapGet("/tunnel", async (HttpContext c) =>
        {
            using var ws = await c.WebSockets.AcceptWebSocketAsync();
            await ws.SendAsync(Encoding.UTF8.GetBytes("{\"type\":\"ready\",\"token\":\"" + token + "\"}"), WebSocketMessageType.Text, true, c.RequestAborted);
            var input = new byte[1024]; var response = await ws.ReceiveAsync(input.AsMemory(), c.RequestAborted);
            if (response.MessageType == WebSocketMessageType.Text){remoteState=recoveryState;detachRequested.TrySetResult();}
            await ws.CloseOutputAsync(WebSocketCloseStatus.NormalClosure, "test-dropped-ack", c.RequestAborted);
            try
            {
                while(true)
                {
                    response=await ws.ReceiveAsync(input.AsMemory(),c.RequestAborted);
                    if(response.MessageType==WebSocketMessageType.Close)break;
                    if(response.MessageType==WebSocketMessageType.Binary)Interlocked.Add(ref afterDetachBytes,response.Count);
                }
            }
            catch(Exception e)when(e is WebSocketException or OperationCanceledException or ObjectDisposedException){}
        });
        await fault.StartAsync();
        var faultOrigin = new Uri(fault.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single());
        await using (var bridge = new BridgeTransport(config, faultOrigin))
        {
            await bridge.StartAsync(ct); using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);var gameStream=game.GetStream();
            await Wait(() => bridge.SessionToken is not null);
            var detach=bridge.DetachAsync(ct);await Wait(()=>detachRequested.Task.IsCompleted);
            await OpenWithoutData(gameStream,"lost ACK keeps native game socket open while authoritative recovery is unresolved: "+recoveryState);
            await gameStream.WriteAsync(opaque,ct);await Task.Delay(100,ct);
            Check(Interlocked.Read(ref afterDetachBytes)==0,"game bytes written while a detach is unresolved are held, never sent after the detach intent: "+recoveryState);
            Check(!bridge.State.Detached,"unresolved detach recovery never claims offline mode: "+recoveryState);
            allowRecovery.TrySetResult();
            bool returned = false; try { await detach; returned = true; } catch (IOException) { }
            Check(returned == acceptedDetach && bridge.State.Detached == acceptedDetach,
                acceptedDetach ? "lost detach ACK recovers only from authoritative detached status" : "lost ACK with "+recoveryState+" status never authorizes stopping the game");
            if(acceptedDetach)
            {
                await OpenWithoutData(gameStream,"authoritative lost-ACK recovery preserves the native socket until game shutdown");
                await gameStream.WriteAsync(opaque,ct);
                await OpenWithoutData(gameStream,"post-detach native bytes are discarded after authoritative lost-ACK recovery");
                Check(Interlocked.Read(ref afterDetachBytes)==0,"lost-ACK recovery never forwards post-detach client bytes to the WebSocket");
                game.Client.Shutdown(SocketShutdown.Send);
                await Eof(gameStream,"mock native EOF completes local cleanup after authoritative lost-ACK recovery");
                Check(bridge.State.Detached,"native EOF after confirmed lost-ACK recovery preserves offline authorization");
            }
            else
            {
                await Eof(gameStream,"unconfirmed lost-ACK recovery closes the broken local tunnel: "+recoveryState);
                Check(!bridge.State.Detached,"failed recovery remains outside offline mode after cleanup: "+recoveryState);
            }
        }
        await fault.StopAsync();
    }
    // Poll honours an authoritative closed state and treats wrong-shape status as an error.
    foreach (var (statusJson, expected) in new[] { ("{\"state\":\"closed\",\"shopActive\":false,\"closeReason\":\"upstream-eof\"}", "closed"), ("{\"state\":7,\"shopActive\":\"yes\"}", "error"), ("[\"attached\"]", "error") })
    {
        var (fx, fxOrigin, fxState) = await Fixture(statusJson);
        await using (fx)
        await using (var bridge = new BridgeTransport(config, fxOrigin))
        {
            await bridge.StartAsync(ct); using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);
            await Wait(() => bridge.SessionToken is not null);
            await Wait(() => bridge.State.Stage == expected);
            Check(!bridge.State.ShopActive && !bridge.State.Detached, "status poll reports " + expected + " without enabling detach for " + statusJson);
            await Task.Delay(2300, ct);
            Check(bridge.State.Stage == expected, "later polls do not overwrite the " + expected + " stage");
        }
    }
    // Game EOF while a detach reply is missing resolves the detach promptly.
    {
        var (fx, fxOrigin, fxState) = await Fixture("{\"state\":\"attached\",\"shopActive\":true}");
        await using (fx)
        await using (var bridge = new BridgeTransport(config, fxOrigin))
        {
            await bridge.StartAsync(ct); using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct); var gameStream = game.GetStream();
            await Wait(() => bridge.SessionToken is not null);
            var detach = bridge.DetachAsync(ct); await fxState.DetachRequested.Task.WaitAsync(TimeSpan.FromSeconds(5), ct);
            await gameStream.WriteAsync(opaque, ct); await Task.Delay(100, ct);
            Check(Interlocked.Read(ref fxState.AfterDetach) == 0, "game bytes during a pending detach never follow the detach intent onto the WebSocket");
            var clock = System.Diagnostics.Stopwatch.StartNew();
            game.Client.Shutdown(SocketShutdown.Send);
            bool failed = false; try { await detach; } catch (IOException) { failed = true; }
            Check(failed && !bridge.State.Detached, "game loss during a pending detach with attached status never claims offline mode");
            Check(clock.Elapsed < TimeSpan.FromSeconds(8), "game loss during a pending detach resolves without waiting for the 12-second reply timeout");
            Check(Interlocked.Read(ref fxState.AfterDetach) == 0, "held game bytes are discarded when the game is gone");
        }
    }
    // Loopback bridge PID enforcement rejects non-matching processes while keeping listener open,
    // and accepts the exact expected process ID.
    await using (var bridge = new BridgeTransport(config, origin, expectedPid: Environment.ProcessId + 99999, enforceProcessId: true))
    {
        await bridge.StartAsync(ct);
        using (var impostor = new TcpClient())
        {
            await impostor.ConnectAsync(IPAddress.Loopback, 17001, ct);
            bool rejectedByPid = false;
            try
            {
                await impostor.GetStream().WriteAsync(opaque, ct);
                using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(5));
                rejectedByPid = await impostor.GetStream().ReadAsync(new byte[1], stop.Token) == 0;
            }
            catch (Exception e) when (e is IOException or SocketException) { rejectedByPid = true; }
            Check(rejectedByPid, "impostor loopback client with wrong PID is rejected immediately");
        }
        await Task.Delay(150, ct);
        Check(bridge.State.Stage == "waiting" && !listener.Pending(), "PID rejection keeps bridge listener open and opens no upstream tunnel");
    }
    await using (var bridge = new BridgeTransport(config, origin, expectedPid: Environment.ProcessId, enforceProcessId: true))
    {
        await bridge.StartAsync(ct);
        var accepted = listener.AcceptTcpClientAsync(ct).AsTask();
        using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);
        using var native = await accepted;
        await Wait(() => bridge.SessionToken is not null && bridge.State.Stage == "attached");
        Check(bridge.State.Stage == "attached", "loopback client matching expected PID is accepted into the tunnel");
    }
    // End-to-end Companion <-> Gateway X-Gateway-Token tunnel authentication.
    const string tunnelSecret = "transport-shared-secret-token-v250-ok";
    await using (var authApp = GatewayApplication.Build(new GatewaySettings { ListenUrl = "http://127.0.0.1:0", UpstreamHost = "127.0.0.1", UpstreamPort = upstreamPort, TunnelAuthToken = tunnelSecret, Testing = true }))
    {
        await authApp.StartAsync(ct);
        var authOrigin = new Uri(authApp.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single());
        var wrongCfg = new CompanionConfig("https://localhost:8444", TunnelAuthToken: "wrong-secret");
        await using (var badBridge = new BridgeTransport(wrongCfg, authOrigin))
        {
            await badBridge.StartAsync(ct);
            using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);
            await game.GetStream().WriteAsync(opaque, ct);
            await Wait(() => badBridge.State.Stage == "error" || badBridge.State.Stage == "closed");
            Check(badBridge.SessionToken is null && !listener.Pending(), "Companion with wrong TunnelAuthToken is rejected with 401 and opens no upstream");
        }
        var goodCfg = new CompanionConfig("https://localhost:8444", TunnelAuthToken: tunnelSecret);
        await using (var goodBridge = new BridgeTransport(goodCfg, authOrigin))
        {
            await goodBridge.StartAsync(ct);
            var accepted = listener.AcceptTcpClientAsync(ct).AsTask();
            using var game = new TcpClient(); await game.ConnectAsync(IPAddress.Loopback, 17001, ct);
            using var native = await accepted;
            await Wait(() => goodBridge.SessionToken is not null && goodBridge.State.Stage == "attached");
            await game.GetStream().WriteAsync(opaque, ct);
            Check((await Read(native.GetStream(), opaque.Length)).SequenceEqual(opaque), "Companion with matching TunnelAuthToken authenticates and tunnels opaque bytes");
        }
        await authApp.StopAsync(ct);
    }
    await app.StopAsync();
    var report = new { status = "PASS", checks = checks.Count, passed = checks, actualGatewayAndCompanionSockets = true,
        nativeGameExecuted = false, actualTradingVerified = false, productionTlsVerified = false, sqlModified = false };
    File.WriteAllText(Path.Combine(root, ".staging/offline-shop-transport-qa.json"), JsonSerializer.Serialize(report, new JsonSerializerOptions { WriteIndented = true }));
    Console.WriteLine(JsonSerializer.Serialize(new { status = "PASS", checks = checks.Count }));
}
finally { listener.Stop(); await app.StopAsync(); Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE", oldMode); }

static async Task<(WebApplication app, Uri origin, FixtureState state)> Fixture(string statusJson)
{
    var state = new FixtureState(); string token = new('y', 43);
    var builder = WebApplication.CreateBuilder(); builder.WebHost.UseUrls("http://127.0.0.1:0");
    var fx = builder.Build(); fx.UseWebSockets();
    fx.MapGet("/health", () => Results.Json(new { status = "prototype", enginePlaytested = false }));
    fx.MapGet("/session/status", (HttpContext c) => c.Request.Headers.Authorization.ToString() != "Bearer " + token ? Results.Unauthorized() : Results.Content(statusJson, "application/json"));
    fx.MapGet("/tunnel", async (HttpContext c) =>
    {
        using var ws = await c.WebSockets.AcceptWebSocketAsync();
        await ws.SendAsync(Encoding.UTF8.GetBytes("{\"type\":\"ready\",\"token\":\"" + token + "\"}"), WebSocketMessageType.Text, true, c.RequestAborted);
        var input = new byte[1024];
        try
        {
            while (true)
            {
                var r = await ws.ReceiveAsync(input.AsMemory(), c.RequestAborted);
                if (r.MessageType == WebSocketMessageType.Close) break;
                if (r.MessageType == WebSocketMessageType.Text) state.DetachRequested.TrySetResult();
                else if (state.DetachRequested.Task.IsCompleted) Interlocked.Add(ref state.AfterDetach, r.Count);
            }
        }
        catch (Exception e) when (e is WebSocketException or OperationCanceledException or ObjectDisposedException) { }
    });
    await fx.StartAsync();
    return (fx, new Uri(fx.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single()), state);
}

sealed class FixtureState
{
    public readonly TaskCompletionSource DetachRequested = new(TaskCreationOptions.RunContinuationsAsynchronously);
    public long AfterDetach;
}
