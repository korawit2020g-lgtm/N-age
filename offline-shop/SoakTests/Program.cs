using System.Buffers.Binary;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using System.Text.Json.Nodes;
using Microsoft.AspNetCore.Hosting.Server;
using Microsoft.AspNetCore.Hosting.Server.Features;
using Microsoft.Extensions.DependencyInjection;
using NageOfflineCompanion;
using NageOfflineShop.Gateway;

// This is a real-time transport soak. The upstream is synthetic: it does not
// execute N-age native logic, enforce map timeouts, access SQL or sell an item.
string root=Path.GetFullPath(args.Length>0?args[0]:Environment.CurrentDirectory);
string output=Path.Combine(root,".staging/offline-soak-qa/report.json");
var checks=new List<string>();var checkpoints=new List<object>();
var elapsed=Stopwatch.StartNew();var retention=new Stopwatch();
var startedUtc=DateTimeOffset.UtcNow;
string? previousMode=Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE");
Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE","1");
using var deadline=new CancellationTokenSource(TimeSpan.FromSeconds(190));var ct=deadline.Token;
var upstream=new TcpListener(IPAddress.Loopback,0);upstream.Start();
await using var gateway=GatewayApplication.Build(new GatewaySettings
{
    Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamHost="127.0.0.1",
    UpstreamPort=((IPEndPoint)upstream.LocalEndpoint).Port,MaxSessions=4
});
MockPlayer? seller=null,buyer=null;
Uri? origin=null;var config=new CompanionConfig("https://localhost:8444");
string result="FAIL";string? failureType=null,failureMessage=null;
void Check(bool condition,string description)
{if(!condition)throw new InvalidDataException(description);checks.Add(description);}
async Task Wait(Func<bool> condition)
{
    using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(8));
    while(!condition())await Task.Delay(20,timeout.Token);
}
async Task ReadExact(NetworkStream stream,ReadOnlyMemory<byte> expected,string description)
{
    var received=new byte[expected.Length];using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);
    timeout.CancelAfter(TimeSpan.FromSeconds(5));await stream.ReadExactlyAsync(received,timeout.Token);
    Check(received.AsSpan().SequenceEqual(expected.Span),description);
}
async Task Eof(NetworkStream stream,string description)
{
    using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(5));
    Check(await stream.ReadAsync(new byte[1],timeout.Token)==0,description);
}
async Task NoNativeInput(NetworkStream stream,string description)
{
    using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(250);
    bool held=false;
    try
    {
        int count=await stream.ReadAsync(new byte[1],timeout.Token);
        throw new InvalidDataException(count==0?description+": upstream closed":description+": unexpected application bytes");
    }
    catch(OperationCanceledException)when(!ct.IsCancellationRequested){held=true;}
    Check(held,description);
}
async Task<JsonNode> Status(MockPlayer player)=>await RetainedSessionClient.StatusAsync(config,player.Token,ct,origin);
byte[] Frame(ushort opcode,int size=2)
{
    var data=new byte[size+2];BinaryPrimitives.WriteUInt16LittleEndian(data,(ushort)size);
    BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(2),opcode);return data;
}
async Task<MockPlayer> Connect(string role)
{
    var bridge=new BridgeTransport(config,origin);TcpClient? game=null,native=null;
    try
    {
        await bridge.StartAsync(ct);var accepted=upstream.AcceptTcpClientAsync(ct).AsTask();
        game=new TcpClient{NoDelay=true};await game.ConnectAsync(IPAddress.Loopback,17001,ct);
        native=await accepted;native.NoDelay=true;
        await Wait(()=>bridge.SessionToken!=null&&bridge.State.Stage=="attached");
        Check(bridge.SessionToken!.Length==43,role+" obtains a separate random session capability");
        return new(bridge,game,native,bridge.SessionToken);
    }
    catch{game?.Dispose();native?.Dispose();await bridge.DisposeAsync();throw;}
}
async Task BuyerTraffic(MockPlayer player,string description)
{
    byte[] request=[4,0,0xa1,0xb2,0xc3,0xd4];
    await player.GameStream.WriteAsync(request,ct);await ReadExact(player.NativeStream,request,description+": opaque request arrives exactly");
    var response=Frame(0x2a80,6);await player.NativeStream.WriteAsync(response,ct);
    await ReadExact(player.GameStream,response,description+": synthetic shop-shaped response arrives exactly");
}
try
{
    await gateway.StartAsync(ct);
    origin=new(gateway.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single());
    var hub=gateway.Services.GetRequiredService<SessionHub>();
    seller=await Connect("seller");buyer=await Connect("buyer");
    Check(hub.Count==2,"seller and buyer have two independent simultaneous upstream sessions");
    var sellerInitial=await Status(seller);var buyerInitial=await Status(buyer);
    Check(seller.Token!=buyer.Token&&sellerInitial["sessionId"]!.ToString()!=buyerInitial["sessionId"]!.ToString(),"seller and buyer session ownership is distinct");
    await BuyerTraffic(buyer,"initial buyer");
    var ack=Frame(0x2a7e);await seller.NativeStream.WriteAsync(ack,ct);
    await ReadExact(seller.GameStream,ack,"seller receives native shop-open ACK unchanged");
    await Wait(()=>seller.Bridge.State.ShopActive);
    await seller.Bridge.DetachAsync(ct);Check(seller.Bridge.State.Detached,"seller detach is explicitly confirmed");
    // Simulate an owned game process exit without executing any native game.
    seller.Game.Client.Shutdown(SocketShutdown.Send);
    await Eof(seller.GameStream,"seller mock native EOF allows local socket cleanup");retention.Start();
    Check((await Status(seller))["state"]!.ToString()=="detached","seller upstream remains detached after mock game exit");
    Console.WriteLine("SOAK START: real Companion/Gateway sockets; synthetic backend; no native game, SQL or actual sale.");
    foreach(int targetSeconds in new[]{0,20,40,60,80,100,120,131})
    {
        var wait=TimeSpan.FromSeconds(targetSeconds)-retention.Elapsed;if(wait>TimeSpan.Zero)await Task.Delay(wait,ct);
        if(targetSeconds is 40 or 80)
        {
            string oldBuyerToken=buyer.Token;
            buyer.Game.Client.Shutdown(SocketShutdown.Send);await Eof(buyer.NativeStream,"buyer disconnect closes only its own upstream");
            await buyer.DisposeAsync();buyer=null;await Wait(()=>hub.Count==1);
            var closedBuyer=await RetainedSessionClient.StatusAsync(config,oldBuyerToken,ct,origin);
            Check(closedBuyer["state"]!.ToString()=="closed","disconnected buyer has an owner-specific closed tombstone");
            buyer=await Connect("reconnected buyer");
            Check(buyer.Token!=oldBuyerToken&&buyer.Token!=seller.Token,"buyer reconnect obtains a new capability without taking seller ownership");
        }
        await BuyerTraffic(buyer,"buyer at "+targetSeconds+"s");
        // These are synthetic protocol-shaped bytes, not an executed trade.
        var syntheticTrade=Frame(0x2a8d,15);await seller.NativeStream.WriteAsync(syntheticTrade,ct);
        if(targetSeconds is 60 or 100)await seller.NativeStream.WriteAsync(new byte[]{0,0,1,0,0xab},ct);
        await NoNativeInput(seller.NativeStream,"seller upstream stays open with no replayed heartbeat/logout at "+targetSeconds+"s");
        var status=await Status(seller);
        Check(status["state"]!.ToString()=="detached"&&status["shopActive"]!.GetValue<bool>(),"seller remains detached and shop-armed at "+targetSeconds+"s");
        Check(hub.Count==2,"buyer activity/reconnect leaves exactly two independent sessions at "+targetSeconds+"s");
        checkpoints.Add(new{targetSeconds,retainedElapsedSeconds=retention.Elapsed.TotalSeconds,
            sellerState=status["state"]!.ToString(),shopActive=status["shopActive"]!.GetValue<bool>(),
            serverFrames=status["serverFrames"]!.GetValue<long>(),bytesServerToClient=status["bytesServerToClient"]!.GetValue<long>(),
            lastServerOpcode=status["lastServerOpcode"]?.ToString(),activeSessions=hub.Count});
        Console.WriteLine($"SOAK CHECKPOINT {retention.Elapsed.TotalSeconds:F1}s: seller detached, buyer attached; synthetic data drained.");
    }
    retention.Stop();Check(retention.Elapsed>=TimeSpan.FromSeconds(130),"seller was retained for at least 130 seconds of real elapsed time");
    var beforeClose=await Status(seller);
    Check(beforeClose["serverFrames"]!.GetValue<long>()==13&&beforeClose["lastServerOpcode"]!.ToString()=="2A8D","all synthetic trade and short native frames were drained while seller was offline");
    await RetainedSessionClient.CloseAsync(config,seller.Token,ct,origin);
    await Eof(seller.NativeStream,"explicit owner close cleanly terminates the soaked seller upstream");
    var finalSeller=await Status(seller);
    Check(finalSeller["state"]!.ToString()=="closed"&&finalSeller["closeReason"]!.ToString()=="explicit-owner-close","soaked seller retains an explicit owner-close diagnostic");
    Check((await Status(buyer))["state"]!.ToString()=="attached","closing seller leaves buyer connected");
    buyer.Game.Client.Shutdown(SocketShutdown.Send);await Eof(buyer.NativeStream,"final buyer cleanup closes its upstream normally");
    await buyer.DisposeAsync();buyer=null;await Wait(()=>hub.Count==0);
    Check(hub.Count==0,"all session reservations are released after the soak");result="PASS";
}
catch(Exception exception)
{
    failureType=exception.GetType().Name;failureMessage=exception.Message;
    Console.Error.WriteLine("SOAK FAIL: "+failureType+": "+failureMessage);
}
finally
{
    retention.Stop();if(buyer!=null)await buyer.DisposeAsync();if(seller!=null)await seller.DisposeAsync();
    await gateway.StopAsync(CancellationToken.None);upstream.Stop();
    Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE",previousMode);elapsed.Stop();
    var report=new{status=result,startedUtc,completedUtc=DateTimeOffset.UtcNow,elapsedSeconds=elapsed.Elapsed.TotalSeconds,
        retainedElapsedSeconds=retention.Elapsed.TotalSeconds,minimumRequiredRetainedSeconds=130,
        checks=checks.Count,passed=checks,checkpoints,failureType,failureMessage,
        actualCompanionBridgeUsed=true,actualGatewayUsed=true,realElapsedSoak=true,syntheticBackend=true,
        sellerAndBuyerIndependentSessions=true,buyerReconnects=2,nativeGameExecuted=false,nativeMapTimeoutPatchTested=false,
        sqlReadOrWritten=false,actualPlayerAccountsUsed=false,actualShopVisibilityVerified=false,actualSaleVerified=false,
        remoteServerWritten=false,productionTlsTested=false,capabilityTokensLogged=false,
        scope="Loopback Companion/Gateway transport retention only; synthetic TCP backend has no native map timeout, item state, SQL or real sale."};
    Directory.CreateDirectory(Path.GetDirectoryName(output)!);
    await File.WriteAllTextAsync(output,JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true}));
    Console.WriteLine(JsonSerializer.Serialize(new{status=result,checks=checks.Count,retainedElapsedSeconds=retention.Elapsed.TotalSeconds,report=output}));
}
if(result!="PASS")Environment.ExitCode=1;

sealed class MockPlayer(BridgeTransport bridge,TcpClient game,TcpClient native,string token):IAsyncDisposable
{
    internal BridgeTransport Bridge {get;}=bridge;
    internal TcpClient Game {get;}=game;
    internal NetworkStream GameStream {get;}=game.GetStream();
    internal NetworkStream NativeStream {get;}=native.GetStream();
    internal string Token {get;}=token;
    public async ValueTask DisposeAsync(){Game.Dispose();await Bridge.DisposeAsync();native.Dispose();}
}
