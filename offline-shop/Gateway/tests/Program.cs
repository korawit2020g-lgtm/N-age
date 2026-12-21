using System.Buffers.Binary;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Microsoft.AspNetCore.Hosting.Server;
using Microsoft.AspNetCore.Hosting.Server.Features;
using Microsoft.Extensions.DependencyInjection;
using NageOfflineShop.Gateway;

var checks=new List<string>();
void Check(bool ok,string message){if(!ok)throw new Exception(message);checks.Add(message);}
void Reject(Action action,string message){try{action();}catch(InvalidOperationException){Check(true,message);return;}throw new Exception(message);}
byte[] Frame(ushort opcode,int payloadBytes=2)
{
    var b=new byte[payloadBytes+2];BinaryPrimitives.WriteUInt16LittleEndian(b,(ushort)payloadBytes);BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(2),opcode);return b;
}
using var all=new CancellationTokenSource(TimeSpan.FromSeconds(45));
var ct=all.Token;
string? previous=Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE");
Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE",null);
Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0"}.Validate(),"HTTP fixture rejected without explicit environment gate");
Reject(()=>new GatewaySettings{ListenUrl="http://127.0.0.1:0"}.Validate(),"production HTTP is rejected");
Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE","1");
Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://0.0.0.0:7443"}.Validate(),"testing wildcard HTTP is rejected");
Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamHost="203.0.113.77"}.Validate(),"remote upstream address rejected");
var parser=new NativeFrames(64);
var success=Frame(0x2a7e);
for(int n=0;n<success.Length-1;n++)Check(parser.Feed(success.AsSpan(n,1)).Count==0,"partial native success frame remains incomplete at byte"+n);
Check(parser.Feed(success.AsSpan(success.Length-1)).SequenceEqual(new[]{true}),"split header/payload recognizes exact success ACK");
Check(parser.Feed(Frame(0x2a7f,4)).Count==0,"create failure does not arm shop");
Check(parser.Feed(Frame(0x2a7e,4)).Count==0,"wrong-sized success opcode does not arm shop");
Check(parser.Feed(Frame(0x2a80,6)).Count==0,"unidentified world shop-close broadcast is ignored");
Check(parser.Feed(Frame(0x2a82)).SequenceEqual(new[]{false}),"exact own close ACK clears shop");
bool invalid=false;try{new NativeFrames(64).Feed(new byte[]{65,0});}catch(InvalidDataException){invalid=true;}Check(invalid,"oversized native frame rejected before payload allocation");
var shortFrames=new NativeFrames(64);
Check(shortFrames.Feed(new byte[]{0,0}).Count==0&&shortFrames.Count==1&&shortFrames.LastOpcode==null,"zero-payload native frame is valid and has no opcode");
Check(shortFrames.Feed(new byte[]{1,0}).Count==0&&shortFrames.Count==1,"one-byte native payload waits for its byte");
Check(shortFrames.Feed(new byte[]{0xab}.Concat(success).ToArray()).SequenceEqual(new[]{true})&&shortFrames.Count==3&&shortFrames.LastOpcode==0x2a7e,"short native frames preserve alignment of a following exact shop ACK");
var clock=new TestClock();var history=new ClosedSessionHistory(clock);
GatewaySessionStatus ClosedStatus()=>new("safe-id","closed",false,true,false,clock.GetUtcNow(),null,clock.GetUtcNow(),"upstream-eof",3,4,2,"2A82");
for(int n=0;n<=ClosedSessionHistory.Capacity;n++)history.Remember(n.ToString("X64"),ClosedStatus(),"owner"+n);
Check(history.Count==1000,"closed-session history remains bounded at 1000 entries");
Check(history.Find(0.ToString("X64"))==null&&history.Find(1000.ToString("X64"))!=null,"history cap removes oldest diagnostics while retaining newest");
clock.Advance(TimeSpan.FromMinutes(15)-TimeSpan.FromTicks(1));
Check(history.Find(1000.ToString("X64"))?.CloseReason=="upstream-eof","closed diagnostics survive until the 15-minute boundary");
clock.Advance(TimeSpan.FromTicks(1));
Check(history.Find(1000.ToString("X64"))==null&&history.Count==0,"closed diagnostics expire at 15 minutes");
var flood=new ClosedSessionHistory(clock);
GatewaySessionStatus RetainedStatus()=>ClosedStatus() with{DetachedUtc=clock.GetUtcNow(),CloseReason="shop-close-ack"};
flood.Remember("VICTIM-RETAINED",RetainedStatus(),"203.0.113.1");
flood.Remember("VICTIM-ORDINARY",ClosedStatus(),"203.0.113.1");
for(int n=0;n<ClosedSessionHistory.Capacity*3;n++)flood.Remember("FLOOD"+n,ClosedStatus(),"198.51.100.9");
Check(flood.Count==ClosedSessionHistory.PerOwnerCapacity+2,"one address cannot hold more than its per-address ordinary tombstone budget");
Check(flood.Find("VICTIM-ORDINARY")!=null&&flood.Find("VICTIM-RETAINED")!=null,"single-address open/close flood cannot evict other owners' closed diagnostics");
Check(flood.Find("FLOOD0")==null&&flood.Find("FLOOD"+(ClosedSessionHistory.Capacity*3-1))!=null,"per-address cap evicts that address's own oldest tombstones");
for(int n=0;n<ClosedSessionHistory.Capacity*2;n++)flood.Remember("SPREAD"+n,ClosedStatus(),"spread-"+n);
Check(flood.Count==ClosedSessionHistory.Capacity&&flood.Find("VICTIM-RETAINED")!=null,"many-address flood evicts ordinary tombstones before retained-shop diagnostics");
var retainedFlood=new ClosedSessionHistory(clock);
retainedFlood.Remember("VICTIM-RET-1",RetainedStatus(),"203.0.113.1");
for(int n=0;n<ClosedSessionHistory.PerOwnerRetainedCapacity*3;n++)retainedFlood.Remember("FLOOD-RET-"+n,RetainedStatus(),"198.51.100.9");
Check(retainedFlood.Count==ClosedSessionHistory.PerOwnerRetainedCapacity+1,"one address cannot hold more than its per-address retained tombstone budget");
Check(retainedFlood.Find("VICTIM-RET-1")!=null,"single-address retained tombstone flood cannot evict another owner's retained diagnostics");
Check(retainedFlood.Find("FLOOD-RET-0")==null&&retainedFlood.Find("FLOOD-RET-"+(ClosedSessionHistory.PerOwnerRetainedCapacity*3-1))!=null,"per-address retained cap evicts that address's own oldest retained tombstones");
clock.Advance(ClosedSessionHistory.Retention);
Check(flood.Count==0&&retainedFlood.Count==0,"retained and ordinary diagnostics both expire at the retention boundary");

var listener=new TcpListener(IPAddress.Loopback,0);listener.Start();
int port=((IPEndPoint)listener.LocalEndpoint).Port;
var settings=new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,MaxSessions=2,MaxClientMessageBytes=1024,MaxServerPayloadBytes=64};
await using var app=GatewayApplication.Build(settings);
var peers=new List<TcpClient>();var sockets=new List<ClientWebSocket>();
try
{
    await app.StartAsync(ct);
    string url=app.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
    using var http=new HttpClient{BaseAddress=new Uri(url)};
    var hub=app.Services.GetRequiredService<SessionHub>();
    async Task<(ClientWebSocket ws,TcpClient peer,string token)> Connect(string? at=null)
    {
        var accept=listener.AcceptTcpClientAsync(ct).AsTask();var ws=new ClientWebSocket();sockets.Add(ws);
        await ws.ConnectAsync(new Uri((at??url).Replace("http:","ws:",StringComparison.Ordinal)+"/tunnel"),ct);
        var peer=await accept;peer.NoDelay=true;peers.Add(peer);
        var ready=await Text(ws);
        Check(ready["type"]!.ToString()=="ready"&&ready["token"]!.ToString().Length==43,"connection gets its own one-time ready bearer token");
        return(ws,peer,ready["token"]!.ToString());
    }
    async Task<JsonNode> Text(ClientWebSocket ws)
    {
        while(true)
        {
            var m=await Message(ws);
            if(m.type==WebSocketMessageType.Close)throw new Exception("Unexpected WebSocket close before control response");
            if(m.type==WebSocketMessageType.Text)return JsonNode.Parse(m.bytes)!;
        }
    }
    async Task<(WebSocketMessageType type,byte[] bytes)> Message(ClientWebSocket ws)
    {
        var b=new byte[8192];using var memory=new MemoryStream();WebSocketReceiveResult r;
        do{r=await ws.ReceiveAsync(b,ct);memory.Write(b,0,r.Count);}while(!r.EndOfMessage);
        return(r.MessageType,memory.ToArray());
    }
    async Task<HttpResponseMessage> Request(string path,string token,HttpMethod? method=null,HttpClient? via=null)
    {
        using var request=new HttpRequestMessage(method??HttpMethod.Get,path);request.Headers.Authorization=new AuthenticationHeaderValue("Bearer",token);
        return await (via??http).SendAsync(request,ct);
    }
    async Task<JsonNode> Status(string token,HttpClient? via=null)
    {
        using var response=await Request("/session/status",token,null,via);Check(response.IsSuccessStatusCode,"own token authorizes only own status");
        return JsonNode.Parse(await response.Content.ReadAsStringAsync(ct))!;
    }
    async Task<HttpStatusCode> RawTunnel(HttpClient via)
    {
        using var capped=new HttpRequestMessage(HttpMethod.Get,"/tunnel");
        capped.Headers.TryAddWithoutValidation("Connection","Upgrade");capped.Headers.TryAddWithoutValidation("Upgrade","websocket");
        capped.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");capped.Headers.TryAddWithoutValidation("Sec-WebSocket-Key",Convert.ToBase64String(new byte[16]));
        using var response=await via.SendAsync(capped,ct);return response.StatusCode;
    }
    async Task SendControl(ClientWebSocket ws)=>await ws.SendAsync(Encoding.UTF8.GetBytes("{\"type\":\"detach\"}"),WebSocketMessageType.Text,true,ct);
    async Task Eof(TcpClient peer,string description)
    {
        var b=new byte[1];int n=await peer.GetStream().ReadAsync(b,ct);Check(n==0,description);
    }
    async Task NoBytes(TcpClient peer,string description)
    {
        using var timeout=new CancellationTokenSource(180);bool none=false;
        try
        {
            var b=new byte[1];int n=await peer.GetStream().ReadAsync(b,timeout.Token);
            if(n==0)throw new EndOfStreamException("Expected retained upstream is closed.");
            throw new InvalidDataException("Unexpected client bytes reached retained upstream.");
        }
        catch(OperationCanceledException){none=true;}
        Check(none,description);
    }
    async Task Until(Func<bool> ready)
    {for(int n=0;n<100&&!ready();n++)await Task.Delay(10,ct);Check(ready(),"session accounting reaches expected state");}
    async Task Arm((ClientWebSocket ws,TcpClient peer,string token) s)
    {
        var frame=Frame(0x2a7e);await s.peer.GetStream().WriteAsync(frame,ct);
        var received=new List<byte>();while(received.Count<frame.Length){var m=await Message(s.ws);Check(m.type==WebSocketMessageType.Binary,"native frames remain raw binary tunnel data");received.AddRange(m.bytes);}
        Check(received.SequenceEqual(frame),"server native bytes forwarded without rewriting");
        Check((await Status(s.token))["shopActive"]!.GetValue<bool>(),"native success ACK arms only its own session");
    }

    var a=await Connect();var b=await Connect();
    Check(hub.Count==2,"session cap counts active tunnels");
    using(var capped=new HttpRequestMessage(HttpMethod.Get,"/tunnel"))
    {
        capped.Headers.TryAddWithoutValidation("Connection","Upgrade");capped.Headers.TryAddWithoutValidation("Upgrade","websocket");
        capped.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");capped.Headers.TryAddWithoutValidation("Sec-WebSocket-Key",Convert.ToBase64String(new byte[16]));
        using var response=await http.SendAsync(capped,ct);Check(response.StatusCode==HttpStatusCode.TooManyRequests,"session cap rejects before another upstream connection");
        Check(!listener.Pending(),"cap refusal opens no extra native socket");
    }
    using(var wrong=await Request("/session/status",new string('A',43)))Check(wrong.StatusCode==HttpStatusCode.Unauthorized,"wrong bearer cannot inspect another session");
    await SendControl(a.ws);Check((await Text(a.ws))["type"]!.ToString()=="detach-rejected","detach rejected before native shop success");
    byte[] clientBytes=[0x91,0x55,0xff,0,0x33,0x22];await a.ws.SendAsync(clientBytes,WebSocketMessageType.Binary,true,ct);
    var raw=new byte[clientBytes.Length];await a.peer.GetStream().ReadExactlyAsync(raw,ct);Check(raw.SequenceEqual(clientBytes),"client encrypted bytes forwarded exactly without injection/decryption");
    await a.peer.GetStream().WriteAsync(Frame(0x2a7f,4),ct);await Message(a.ws);Check(!(await Status(a.token))["shopActive"]!.GetValue<bool>(),"failed create leaves live session unarmed");
    await a.peer.GetStream().WriteAsync(success.AsMemory(0,1),ct);Check(!(await Status(a.token))["shopActive"]!.GetValue<bool>(),"partial prefix does not arm actual tunnel");
    await a.peer.GetStream().WriteAsync(success.AsMemory(1,2),ct);Check(!(await Status(a.token))["shopActive"]!.GetValue<bool>(),"partial payload does not arm actual tunnel");
    await a.peer.GetStream().WriteAsync(success.AsMemory(3),ct);
    int collected=0;while(collected<success.Length)collected+=(await Message(a.ws)).bytes.Length;
    Check((await Status(a.token))["shopActive"]!.GetValue<bool>(),"actual fragmented success ACK arms session after completion");
    Check(!(await Status(b.token))["shopActive"]!.GetValue<bool>(),"another connected session is not armed");
    await SendControl(a.ws);
    try{await a.ws.SendAsync(new byte[]{0xde,0xad,0xbe,0xef},WebSocketMessageType.Binary,true,ct);}catch(WebSocketException){}
    Check((await Text(a.ws))["type"]!.ToString()=="detached","explicit detach receives acceptance before WebSocket closes");
    await NoBytes(a.peer,"all client bytes after detach intent are dropped");
    var offline=await Status(a.token);Check(offline["state"]!.ToString()=="detached"&&offline["shopActive"]!.GetValue<bool>(),"upstream survives downstream detachment");
    await a.peer.GetStream().WriteAsync(Frame(0x2a8d,15),ct);
    Check((await Status(a.token))["state"]!.ToString()=="detached","mock native trade traffic is read/drained while offline");
    using(var wrong=await Request("/session/close",new string('B',43),HttpMethod.Post))Check(wrong.StatusCode==HttpStatusCode.Unauthorized,"wrong bearer cannot close another shop");
    Check((await Status(a.token))["state"]!.ToString()=="detached","wrong close token leaves owner session retained");
    using(var closed=await Request("/session/close",a.token,HttpMethod.Post))Check(closed.IsSuccessStatusCode,"own bearer closes exactly its retained upstream");
    await Eof(a.peer,"owner close reaches native socket EOF");
    var ownerClosed=await Status(a.token);
    Check(ownerClosed["state"]!.ToString()=="closed"&&ownerClosed["closeReason"]!.ToString()=="explicit-owner-close"&&ownerClosed["closedUtc"]!=null,"owner can inspect its closed session and explicit reason after socket teardown");
    Check(!ownerClosed.ToJsonString().Contains(a.token,StringComparison.Ordinal)&&ownerClosed["token"]==null&&ownerClosed["tokenHash"]==null,"closed status does not expose bearer tokens or token hashes");
    Check(ownerClosed["bytesClientToServer"]!.GetValue<long>()==clientBytes.Length&&ownerClosed["bytesServerToClient"]!.GetValue<long>()==27&&ownerClosed["serverFrames"]!.GetValue<long>()==3&&ownerClosed["lastServerOpcode"]!.ToString()=="2A8D","closed status preserves only byte/frame counters and safe last opcode");
    using(var closedAgain=await Request("/session/close",a.token,HttpMethod.Post))Check(closedAgain.IsSuccessStatusCode,"owner close remains idempotent for retained closed diagnostics");
    using(var wrongClosed=await Request("/session/status",new string('C',43)))Check(wrongClosed.StatusCode==HttpStatusCode.Unauthorized,"different bearer cannot inspect closed diagnostics");
    using(var wrongClose=await Request("/session/close",new string('C',43),HttpMethod.Post))Check(wrongClose.StatusCode==HttpStatusCode.Unauthorized,"different bearer cannot close or enumerate closed diagnostics");
    Check((await Status(b.token))["state"]!.ToString()=="attached","owner close does not affect another tunnel");
    b.ws.Abort();await Eof(b.peer,"unexpected disconnect closes upstream without offline intent");await Until(()=>hub.Count==0);
    Check((await Status(b.token))["closeReason"]!.ToString()=="unexpected-client-disconnect","unexpected client loss retains its explicit diagnostic reason");
    var c=await Connect();await Arm(c);c.ws.Abort();await Eof(c.peer,"shop ACK alone never retains an unexpectedly lost client");await Until(()=>hub.Count==0);
    var d=await Connect();await Arm(d);await SendControl(d.ws);await Text(d.ws);await d.peer.GetStream().WriteAsync(Frame(0x2a82),ct);
    await Eof(d.peer,"native own shop-close ACK tears down retained session");await Until(()=>hub.Count==0);
    var shopClosed=await Status(d.token);
    Check(shopClosed["state"]!.ToString()=="closed"&&shopClosed["closeReason"]!.ToString()=="shop-close-ack"&&shopClosed["lastServerOpcode"]!.ToString()=="2A82"&&shopClosed["serverFrames"]!.GetValue<long>()==2,"retained shop-close ACK is distinguishable from transport failure");
    var compatible=await Connect();byte[] shortNative=[0,0,1,0,0xab];await compatible.peer.GetStream().WriteAsync(shortNative,ct);
    var forwarded=new List<byte>();while(forwarded.Count<shortNative.Length)forwarded.AddRange((await Message(compatible.ws)).bytes);
    Check(forwarded.SequenceEqual(shortNative),"zero/one-byte native frames pass through a real tunnel byte-for-byte");
    Check((await Status(compatible.token))["state"]!.ToString()=="attached"&&!(await Status(compatible.token))["shopActive"]!.GetValue<bool>(),"short native frames leave tunnel open without arming shop");
    await Arm(compatible);await SendControl(compatible.ws);await Text(compatible.ws);await NoBytes(compatible.peer,"short native frames do not prevent subsequent shop retention");
    await compatible.peer.GetStream().WriteAsync(shortNative,ct);await NoBytes(compatible.peer,"zero/one-byte native frames remain valid after downstream detach");
    var shortRetained=await Status(compatible.token);
    Check(shortRetained["state"]!.ToString()=="detached"&&shortRetained["shopActive"]!.GetValue<bool>()&&shortRetained["serverFrames"]!.GetValue<long>()==5&&shortRetained["lastServerOpcode"]!.ToString()=="2A7E","detached short frames are drained without losing shop state or last real opcode");
    compatible.peer.Client.Shutdown(SocketShutdown.Send);await Until(()=>hub.Count==0);
    var eofClosed=await Status(compatible.token);
    Check(eofClosed["state"]!.ToString()=="closed"&&eofClosed["closeReason"]!.ToString()=="upstream-eof"&&eofClosed["serverFrames"]!.GetValue<long>()==5,"retained upstream EOF preserves its reason and short-frame counters");
    var malformed=await Connect();await malformed.peer.GetStream().WriteAsync(new byte[]{65,0},ct);await Eof(malformed.peer,"oversized native frame closes its tunnel within bounds");await Until(()=>hub.Count==0);
    Check((await Status(malformed.token))["closeReason"]!.ToString()=="native-frame-invalid","invalid native frame diagnostics remain available after close");
    var textBound=await Connect();await textBound.ws.SendAsync(Encoding.UTF8.GetBytes(new string('x',1025)),WebSocketMessageType.Text,true,ct);await Eof(textBound.peer,"oversized control message closes only its own upstream");await Until(()=>hub.Count==0);
    Check((await Status(textBound.token))["closeReason"]!.ToString()=="client-protocol-error","client protocol violations record a distinct close reason");
    var badJson=await Connect();await badJson.ws.SendAsync(Encoding.UTF8.GetBytes("{not json"),WebSocketMessageType.Text,true,ct);await Eof(badJson.peer,"malformed control JSON closes its tunnel");await Until(()=>hub.Count==0);
    Check((await Status(badJson.token))["closeReason"]!.ToString()=="client-protocol-error","malformed control JSON is reported as a client protocol error");
    var spin=await Connect();
    for(int n=0;n<=GatewaySession.MaxEmptyFragments+1&&spin.ws.State==WebSocketState.Open;n++){try{await spin.ws.SendAsync(Array.Empty<byte>(),WebSocketMessageType.Binary,false,ct);}catch(WebSocketException){break;}}
    await Eof(spin.peer,"endless empty non-final fragments are bounded");await Until(()=>hub.Count==0);
    Check((await Status(spin.token))["closeReason"]!.ToString()=="client-protocol-error","empty fragment spin is reported as a client protocol error");
    var oversized=await Connect();await oversized.ws.SendAsync(new byte[768],WebSocketMessageType.Binary,false,ct);
    var acceptedPart=new byte[768];await oversized.peer.GetStream().ReadExactlyAsync(acceptedPart,ct);
    await oversized.ws.SendAsync(new byte[768],WebSocketMessageType.Binary,true,ct);await Eof(oversized.peer,"oversized fragmented client message closes rather than buffering without bound");await Until(()=>hub.Count==0);
    var online=await Connect();var retained=await Connect();await Arm(retained);await SendControl(retained.ws);await Text(retained.ws);
    await app.StopAsync(ct);await Eof(online.peer,"service stop closes attached native sockets");await Eof(retained.peer,"service stop closes retained native sockets");Check(hub.Count==0,"service stop removes every bearer/session reservation");
    Check(hub.Status("Bearer "+online.token)?.CloseReason=="gateway-stopping"&&hub.Status("Bearer "+retained.token)?.CloseReason=="gateway-stopping","service stop records its reason for attached and retained owners");

    // Per-address attached-tunnel budget and first-message idle timeout.
    var limited=new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,MaxSessions=10,MaxSessionsPerAddress=2,FirstMessageTimeoutSeconds=1,MaxClientMessageBytes=1024,MaxServerPayloadBytes=64};
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxSessionsPerAddress=0}.Validate(),"per-address tunnel limit must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",FirstMessageTimeoutSeconds=0}.Validate(),"first-message timeout must be positive");
    Check(new GatewaySettings().MaxSessionsPerAddress==8&&new GatewaySettings().FirstMessageTimeoutSeconds==30,"production defaults bound per-address tunnels and idle first messages");
    await using(var app2=GatewayApplication.Build(limited))
    {
        await app2.StartAsync(ct);
        string url2=app2.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
        using var http2=new HttpClient{BaseAddress=new Uri(url2)};var hub2=app2.Services.GetRequiredService<SessionHub>();
        Check(SessionHub.AddressKey(IPAddress.Parse("::ffff:127.0.0.1"))=="127.0.0.1"&&SessionHub.AddressKey(IPAddress.Parse("2001:db8:1:2:aaaa::1"))==SessionHub.AddressKey(IPAddress.Parse("2001:db8:1:2:bbbb::9")),"address budget normalizes mapped IPv4 and groups IPv6 /64");
        var idleTunnel=await Connect(url2);
        await Eof(idleTunnel.peer,"tunnel without any client message is closed by the first-message timeout");await Until(()=>hub2.Count==0);
        Check((await Status(idleTunnel.token,http2))["closeReason"]!.ToString()=="client-idle-timeout","idle tunnel records its timeout reason");
        Check(hub2.AddressCount("127.0.0.1")==0,"idle timeout releases the per-address reservation");
        async Task<(ClientWebSocket ws,TcpClient peer,string token)> Active()
        {
            var s=await Connect(url2);await s.ws.SendAsync(new byte[]{0x5a},WebSocketMessageType.Binary,true,ct);
            var one=new byte[1];await s.peer.GetStream().ReadExactlyAsync(one,ct);Check(one[0]==0x5a,"first client message reaches upstream and disarms idle timeout");return s;
        }
        var first=await Active();var second=await Active();
        Check(hub2.AddressCount("127.0.0.1")==2,"per-address budget counts attached tunnels");
        Check(await RawTunnel(http2)==HttpStatusCode.TooManyRequests,"per-address limit rejects another tunnel from the same client");
        Check(!listener.Pending(),"per-address refusal opens no extra native socket");
        await Task.Delay(1300,ct);
        Check((await Status(second.token,http2))["state"]!.ToString()=="attached","tunnel that sent its first message survives the idle timeout");
        await first.peer.GetStream().WriteAsync(Frame(0x2a7e),ct);await Message(first.ws);
        await Until(()=>hub2.Find("Bearer "+first.token)?.Status().ShopActive==true);
        await SendControl(first.ws);Check((await Text(first.ws))["type"]!.ToString()=="detached","limited gateway still retains a detached shop");
        await Until(()=>hub2.AddressCount("127.0.0.1")==1);
        var third=await Active();
        Check(hub2.Count==3&&hub2.AddressCount("127.0.0.1")==2,"retained shops do not consume the per-address attached budget");
        third.ws.Abort();await Eof(third.peer,"aborted limited tunnel closes upstream");await Until(()=>hub2.AddressCount("127.0.0.1")==1);
        Check(hub2.Count==2,"closing a tunnel releases its global and per-address reservations");
        await app2.StopAsync(ct);
        Check(hub2.Count==0&&hub2.AddressCount("127.0.0.1")==0&&hub2.RetainedAddressCount("127.0.0.1")==0,"service stop releases every per-address attached and retained reservation");
    }

    // Security regression checks: idle-timeout bypass prevention, empty final binary frames,
    // rejected detach cap, per-address retained cap, max retained duration timer, and rate limiting.
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxRetainedSessionsPerAddress=0}.Validate(),"per-address retained limit must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxRetainedDurationHours=0}.Validate(),"max retained duration must be positive");
    Check(new GatewaySettings().MaxRetainedSessionsPerAddress==4&&new GatewaySettings().MaxRetainedDurationHours==48,"production defaults bound per-address retained sessions and retained duration");
    var hardened=new GatewaySettings
    {
        Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,MaxSessions=10,
        MaxSessionsPerAddress=4,MaxRetainedSessionsPerAddress=1,FirstMessageTimeoutSeconds=1,
        RetainedDurationOverride=TimeSpan.FromMilliseconds(450),
        CloseRateLimitPerMinute=3,MaxClientMessageBytes=1024,MaxServerPayloadBytes=64
    };
    await using(var app3=GatewayApplication.Build(hardened))
    {
        await app3.StartAsync(ct);
        string url3=app3.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
        using var http3=new HttpClient{BaseAddress=new Uri(url3)};var hub3=app3.Services.GetRequiredService<SessionHub>();

        // 1. 0-byte Binary frames with EndOfMessage=true do NOT disarm firstMessage timeout.
        var zeroBypass=await Connect(url3);
        await zeroBypass.ws.SendAsync(Array.Empty<byte>(),WebSocketMessageType.Binary,true,ct);
        await Eof(zeroBypass.peer,"0-byte final binary frame does not disarm first-message idle timeout");
        await Until(()=>hub3.Count==0);
        Check((await Status(zeroBypass.token,http3))["closeReason"]!.ToString()=="client-idle-timeout","0-byte binary frame still times out as idle");

        // 2. Rejected detach frame does NOT disarm firstMessage timeout.
        var detachBypass=await Connect(url3);
        await SendControl(detachBypass.ws);
        Check((await Text(detachBypass.ws))["type"]!.ToString()=="detach-rejected","unarmed detach is rejected");
        await Eof(detachBypass.peer,"rejected detach frame does not disarm first-message idle timeout");
        await Until(()=>hub3.Count==0);
        Check((await Status(detachBypass.token,http3))["closeReason"]!.ToString()=="client-idle-timeout","rejected detach still times out as idle");

        // 3. Repeated 0-byte final Binary frames hit MaxEmptyFragments -> client-protocol-error.
        var emptyFinalSpin=await Connect(url3);
        for(int n=0;n<=GatewaySession.MaxEmptyFragments+1&&emptyFinalSpin.ws.State==WebSocketState.Open;n++)
        {
            try{await emptyFinalSpin.ws.SendAsync(Array.Empty<byte>(),WebSocketMessageType.Binary,true,ct);}
            catch(WebSocketException){break;}
        }
        await Eof(emptyFinalSpin.peer,"repeated 0-byte final binary frames are bounded");
        await Until(()=>hub3.Count==0);
        Check((await Status(emptyFinalSpin.token,http3))["closeReason"]!.ToString()=="client-protocol-error","0-byte final binary spam closes with client-protocol-error");

        // 4. Repeated rejected detach attempts hit MaxRejectedDetaches -> client-protocol-error.
        var detachSpam=await Connect(url3);
        await detachSpam.ws.SendAsync(new byte[]{0x11},WebSocketMessageType.Binary,true,ct);
        await detachSpam.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        for(int n=0;n<GatewaySession.MaxRejectedDetaches;n++)
        {
            await SendControl(detachSpam.ws);
            Check((await Text(detachSpam.ws))["type"]!.ToString()=="detach-rejected","rejected detach allowed up to cap #"+n);
        }
        await SendControl(detachSpam.ws);
        await Eof(detachSpam.peer,"exceeding MaxRejectedDetaches closes session");
        await Until(()=>hub3.Count==0);
        Check((await Status(detachSpam.token,http3))["closeReason"]!.ToString()=="client-protocol-error","detach spam closes with client-protocol-error");

        // 5. MaxRetainedSessionsPerAddress enforces per-IP retained limit, and MaxRetainedDuration timer expires cleanly.
        var ret1=await Connect(url3);
        await ret1.ws.SendAsync(new byte[]{0x22},WebSocketMessageType.Binary,true,ct);
        await ret1.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        await ret1.peer.GetStream().WriteAsync(Frame(0x2a7e),ct);await Message(ret1.ws);
        await Until(()=>hub3.Find("Bearer "+ret1.token)?.Status().ShopActive==true);
        await SendControl(ret1.ws);Check((await Text(ret1.ws))["type"]!.ToString()=="detached","first retained session within per-IP retained cap succeeds");
        Check(hub3.RetainedAddressCount("127.0.0.1")==1,"per-IP retained counter tracks detached session");

        var ret2=await Connect(url3);
        await ret2.ws.SendAsync(new byte[]{0x33},WebSocketMessageType.Binary,true,ct);
        await ret2.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        await ret2.peer.GetStream().WriteAsync(Frame(0x2a7e),ct);await Message(ret2.ws);
        await Until(()=>hub3.Find("Bearer "+ret2.token)?.Status().ShopActive==true);
        await SendControl(ret2.ws);
        var rejNode=await Text(ret2.ws);
        Check(rejNode["type"]!.ToString()=="detach-rejected"&&rejNode["reason"]!.ToString()=="retained-limit-reached","second detach from same IP is rejected when MaxRetainedSessionsPerAddress is reached");

        // Wait for ret1 max retained duration timer to expire cleanly.
        await Eof(ret1.peer,"detached session is closed automatically when max retained duration expires");
        await Until(()=>hub3.RetainedAddressCount("127.0.0.1")==0);
        Check((await Status(ret1.token,http3))["closeReason"]!.ToString()=="retained-duration-expired","expired retained session records retained-duration-expired");
        ret2.ws.Abort();await Eof(ret2.peer,"attached session cleans up after abort");await Until(()=>hub3.Count==0);

        // 6. Per-IP rate limiter rejects bursts on /session/close with HTTP 429.
        bool saw429=false;
        for(int n=0;n<6;n++)
        {
            using var resp=await Request("/session/close",new string('Z',43),HttpMethod.Post,http3);
            if(resp.StatusCode==HttpStatusCode.TooManyRequests){saw429=true;break;}
        }
        Check(saw429,"per-IP rate limiter enforces HTTP 429 on /session/close bursts");
        await app3.StopAsync(ct);
    }

    // v2.5.0 Gateway hardening checks: defaults, validation, /health Connection: close,
    // Origin rejection, X-Gateway-Token fixed-time auth, handshake ordering before hub.Open,
    // per-IP raw TCP connection cap, combined attached+retained cap, attached idle timeout,
    // max attached duration, client->upstream rate limiter, and per-write timeout.
    var defaults=new GatewaySettings();
    Check(defaults.MaxConnectionsPerIp==16&&defaults.MaxTotalSessionsPerAddress==6&&defaults.WriteTimeoutSeconds==10&&defaults.AttachedIdleTimeoutSeconds==300&&defaults.MaxAttachedHours==24&&defaults.MaxClientBytesPerSecond==65536&&defaults.MaxClientFramesPerSecond==80,"v2.5.0 production defaults match hardened bounds");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxConnectionsPerIp=0}.Validate(),"MaxConnectionsPerIp must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxTotalSessionsPerAddress=0}.Validate(),"MaxTotalSessionsPerAddress must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",WriteTimeoutSeconds=0}.Validate(),"WriteTimeoutSeconds must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",AttachedIdleTimeoutSeconds=0}.Validate(),"AttachedIdleTimeoutSeconds must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxAttachedHours=0}.Validate(),"MaxAttachedHours must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxClientBytesPerSecond=16}.Validate(),"MaxClientBytesPerSecond enforces lower bound");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",MaxClientFramesPerSecond=0}.Validate(),"MaxClientFramesPerSecond must be positive");
    Reject(()=>new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",TunnelAuthToken="bad token\r\n"}.Validate(),"TunnelAuthToken rejects whitespace and control chars");

    const string sharedTunnelToken="v250-secret-tunnel-token-9f8e7d6c5b4a3210";
    var v250Settings=new GatewaySettings
    {
        Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,
        TunnelAuthToken=sharedTunnelToken,
        MaxSessions=10,MaxConnectionsPerIp=16,
        MaxSessionsPerAddress=4,MaxRetainedSessionsPerAddress=4,MaxTotalSessionsPerAddress=2,
        FirstMessageTimeoutSeconds=5,MaxClientMessageBytes=4096,MaxServerPayloadBytes=64
    };
    await using(var app4=GatewayApplication.Build(v250Settings))
    {
        await app4.StartAsync(ct);
        string url4=app4.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
        using var http4=new HttpClient{BaseAddress=new Uri(url4)};
        var hub4=app4.Services.GetRequiredService<SessionHub>();

        // /health returns Connection: close.
        using(var healthResp=await http4.GetAsync("/health",ct))
        {
            Check(healthResp.IsSuccessStatusCode&&healthResp.Headers.ConnectionClose==true,"/health returns Connection: close header");
        }

        // Non-empty Origin header on /tunnel is rejected with 403 before WS/upstream.
        using(var originReq=new HttpRequestMessage(HttpMethod.Get,"/tunnel"))
        {
            originReq.Headers.TryAddWithoutValidation("Origin","https://evil.example");
            originReq.Headers.TryAddWithoutValidation("X-Gateway-Token",sharedTunnelToken);
            originReq.Headers.TryAddWithoutValidation("Connection","Upgrade");
            originReq.Headers.TryAddWithoutValidation("Upgrade","websocket");
            originReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");
            originReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Key",Convert.ToBase64String(new byte[16]));
            using var resp=await http4.SendAsync(originReq,ct);
            Check(resp.StatusCode==HttpStatusCode.Forbidden&&!listener.Pending(),"non-empty Origin header is rejected with 403 and opens no upstream socket");
        }

        // Missing or mismatched X-Gateway-Token is rejected with 401 before WS/upstream.
        foreach(string? badTok in new string?[]{null,"","wrong-token",sharedTunnelToken+"x"})
        {
            using var authReq=new HttpRequestMessage(HttpMethod.Get,"/tunnel");
            if(badTok!=null)authReq.Headers.TryAddWithoutValidation("X-Gateway-Token",badTok);
            authReq.Headers.TryAddWithoutValidation("Connection","Upgrade");
            authReq.Headers.TryAddWithoutValidation("Upgrade","websocket");
            authReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");
            authReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Key",Convert.ToBase64String(new byte[16]));
            using var resp=await http4.SendAsync(authReq,ct);
            Check(resp.StatusCode==HttpStatusCode.Unauthorized&&!listener.Pending(),"invalid/missing X-Gateway-Token rejected with 401 and opens no upstream socket");
        }

        // Malformed WS upgrade (invalid Sec-WebSocket-Key) fails inside AcceptWebSocketAsync BEFORE hub.Open -> no upstream socket!
        using(var badWs=new HttpRequestMessage(HttpMethod.Get,"/tunnel"))
        {
            badWs.Headers.TryAddWithoutValidation("X-Gateway-Token",sharedTunnelToken);
            badWs.Headers.TryAddWithoutValidation("Connection","Upgrade");
            badWs.Headers.TryAddWithoutValidation("Upgrade","websocket");
            badWs.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");
            badWs.Headers.TryAddWithoutValidation("Sec-WebSocket-Key","not-16-bytes");
            using var resp=await http4.SendAsync(badWs,ct);
            Check(!resp.IsSuccessStatusCode&&!listener.Pending(),"malformed WebSocket upgrade opens zero upstream TCP sockets");
        }

        // Authenticated WS connect with matching X-Gateway-Token succeeds, and combined attached+retained cap (2) is enforced.
        async Task<(ClientWebSocket ws,TcpClient peer,string token)> ConnectAuth()
        {
            var accept=listener.AcceptTcpClientAsync(ct).AsTask();
            var ws=new ClientWebSocket();sockets.Add(ws);
            ws.Options.SetRequestHeader("X-Gateway-Token",sharedTunnelToken);
            await ws.ConnectAsync(new Uri(url4.Replace("http:","ws:",StringComparison.Ordinal)+"/tunnel"),ct);
            var peer=await accept;peer.NoDelay=true;peers.Add(peer);
            var ready=await Text(ws);
            return(ws,peer,ready["token"]!.ToString());
        }
        var t1=await ConnectAuth();
        await t1.ws.SendAsync(new byte[]{0x01},WebSocketMessageType.Binary,true,ct);
        await t1.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        await t1.peer.GetStream().WriteAsync(Frame(0x2a7e),ct);await Message(t1.ws);
        await Until(()=>hub4.Find("Bearer "+t1.token)?.Status().ShopActive==true);
        await SendControl(t1.ws);Check((await Text(t1.ws))["type"]!.ToString()=="detached","authenticated tunnel detaches cleanly");
        await Until(()=>hub4.AddressCount("127.0.0.1")==0&&hub4.RetainedAddressCount("127.0.0.1")==1&&hub4.TotalAddressCount("127.0.0.1")==1);

        var t2=await ConnectAuth();
        await t2.ws.SendAsync(new byte[]{0x02},WebSocketMessageType.Binary,true,ct);
        await t2.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        Check(hub4.AddressCount("127.0.0.1")==1&&hub4.RetainedAddressCount("127.0.0.1")==1&&hub4.TotalAddressCount("127.0.0.1")==2,"combined attached+retained count is 2");

        // 3rd tunnel from same IP rejected because attached(1)+retained(1) == MaxTotalSessionsPerAddress(2), even though attached(1)<4 and retained(1)<4.
        using(var capReq=new HttpRequestMessage(HttpMethod.Get,"/tunnel"))
        {
            capReq.Headers.TryAddWithoutValidation("X-Gateway-Token",sharedTunnelToken);
            capReq.Headers.TryAddWithoutValidation("Connection","Upgrade");
            capReq.Headers.TryAddWithoutValidation("Upgrade","websocket");
            capReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Version","13");
            capReq.Headers.TryAddWithoutValidation("Sec-WebSocket-Key",Convert.ToBase64String(new byte[16]));
            using var resp=await http4.SendAsync(capReq,ct);
            Check(resp.StatusCode==HttpStatusCode.TooManyRequests&&!listener.Pending(),"MaxTotalSessionsPerAddress caps combined attached+retained sessions");
        }
        await app4.StopAsync(ct);
    }

    // Per-IP raw TCP connection cap at Kestrel connection middleware layer (MaxConnectionsPerIp = 2).
    var connCapSettings=new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,MaxConnectionsPerIp=2};
    await using(var appConn=GatewayApplication.Build(connCapSettings))
    {
        await appConn.StartAsync(ct);
        var connUri=new Uri(appConn.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single());
        var connLimiter=appConn.Services.GetRequiredService<PerIpConnectionLimiter>();
        using var raw1=new TcpClient();await raw1.ConnectAsync(IPAddress.Loopback,connUri.Port,ct);
        using var raw2=new TcpClient();await raw2.ConnectAsync(IPAddress.Loopback,connUri.Port,ct);
        await Until(()=>connLimiter.Count("127.0.0.1")==2);
        using var raw3=new TcpClient();await raw3.ConnectAsync(IPAddress.Loopback,connUri.Port,ct);
        bool thirdClosed=false;
        try
        {
            await raw3.GetStream().WriteAsync(Encoding.ASCII.GetBytes("GET /health HTTP/1.1\r\nHost: localhost\r\n\r\n"),ct);
            using var readCts=new CancellationTokenSource(2000);
            int n=await raw3.GetStream().ReadAsync(new byte[16],readCts.Token);
            thirdClosed=(n==0);
        }
        catch(Exception e)when(e is IOException or SocketException){thirdClosed=true;}
        Check(thirdClosed,"Kestrel per-IP connection middleware aborts raw TCP connections beyond MaxConnectionsPerIp");
        await appConn.StopAsync(ct);
    }

    // Ongoing attached idle timeout, max attached duration, and client->upstream byte/frame flood rate limits.
    var sessionLimits=new GatewaySettings
    {
        Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,
        FirstMessageTimeoutSeconds=5,
        AttachedIdleTimeoutOverride=TimeSpan.FromMilliseconds(350),
        MaxAttachedDurationOverride=TimeSpan.FromMilliseconds(1500),
        MaxClientBytesPerSecond=256,MaxClientFramesPerSecond=4,
        MaxClientMessageBytes=4096,MaxServerPayloadBytes=64
    };
    await using(var appLim=GatewayApplication.Build(sessionLimits))
    {
        await appLim.StartAsync(ct);
        string urlLim=appLim.Services.GetRequiredService<IServer>().Features.Get<IServerAddressesFeature>()!.Addresses.Single();
        using var httpLim=new HttpClient{BaseAddress=new Uri(urlLim)};
        var hubLim=appLim.Services.GetRequiredService<SessionHub>();

        // 1. Ongoing attached read-inactivity timeout after first message.
        var idleAfterFirst=await Connect(urlLim);
        await idleAfterFirst.ws.SendAsync(new byte[]{0x77},WebSocketMessageType.Binary,true,ct);
        await idleAfterFirst.peer.GetStream().ReadExactlyAsync(new byte[1],ct);
        await Eof(idleAfterFirst.peer,"attached session closes after ongoing read inactivity");
        await Until(()=>hubLim.Count==0);
        Check((await Status(idleAfterFirst.token,httpLim))["closeReason"]!.ToString()=="attached-idle-timeout","ongoing attached inactivity records attached-idle-timeout");

        // 2. Max attached duration closes even while actively sending keepalive bytes.
        var longAttached=await Connect(urlLim);
        var keepalive=Task.Run(async()=>
        {
            for(int i=0;i<15&&longAttached.ws.State==WebSocketState.Open;i++)
            {
                try{await longAttached.ws.SendAsync(new byte[]{0x01},WebSocketMessageType.Binary,true,ct);await Task.Delay(260,ct);}
                catch{break;}
            }
        },ct);
        var drain=Task.Run(async()=>{var buf=new byte[64];while(await longAttached.peer.GetStream().ReadAsync(buf,ct)>0){}},ct);
        await drain;
        await keepalive;
        await Until(()=>hubLim.Count==0);
        Check((await Status(longAttached.token,httpLim))["closeReason"]!.ToString()=="attached-duration-expired","active attached session closes at max attached duration");

        // 3. Per-session client->upstream byte rate limit (256 B/s).
        var byteFlood=await Connect(urlLim);
        await byteFlood.ws.SendAsync(new byte[200],WebSocketMessageType.Binary,true,ct);
        await byteFlood.peer.GetStream().ReadExactlyAsync(new byte[200],ct);
        await byteFlood.ws.SendAsync(new byte[200],WebSocketMessageType.Binary,true,ct);
        await Eof(byteFlood.peer,"byte flood closes session before forwarding excess burst to upstream");
        await Until(()=>hubLim.Count==0);
        Check((await Status(byteFlood.token,httpLim))["closeReason"]!.ToString()=="client-rate-limit","byte flood records client-rate-limit");

        // 4. Per-session client->upstream frame rate limit (4 frames/s).
        var frameFlood=await Connect(urlLim);
        for(int i=0;i<6&&frameFlood.ws.State==WebSocketState.Open;i++)
        {
            try{await frameFlood.ws.SendAsync(new byte[]{0xaa},WebSocketMessageType.Binary,true,ct);}
            catch(WebSocketException){break;}
        }
        var frameBuf=new byte[32];int totalRead=0;
        while(true){int r=await frameFlood.peer.GetStream().ReadAsync(frameBuf,ct);if(r==0)break;totalRead+=r;}
        Check(totalRead<=4,"frame flood stops forwarding once per-second frame cap is exceeded");
        await Until(()=>hubLim.Count==0);
        Check((await Status(frameFlood.token,httpLim))["closeReason"]!.ToString()=="client-rate-limit","frame flood records client-rate-limit");
        await appLim.StopAsync(ct);
    }

    // Per-write timeout closes stalled slow-reader WebSocket immediately with write-timeout.
    {
        var acceptStall=listener.AcceptTcpClientAsync(ct).AsTask();
        using var upstreamClient=new TcpClient();
        await upstreamClient.ConnectAsync(IPAddress.Loopback,port,ct);
        using var upstreamPeer=await acceptStall;
        GatewaySessionStatus? closedDiag=null;
        var wtSettings=new GatewaySettings{Testing=true,ListenUrl="http://127.0.0.1:0",UpstreamPort=port,WriteTimeoutOverride=TimeSpan.FromMilliseconds(200)};
        var stallSession=new GatewaySession(wtSettings,upstreamClient,s=>closedDiag=s);
        using var stalledWs=new StalledSendWebSocket();
        await stallSession.Attach(stalledWs,new string('T',43),ct);
        await Eof(upstreamPeer,"stalled WebSocket write closes upstream immediately on write timeout");
        Check(closedDiag?.CloseReason=="write-timeout","stalled WebSocket send records write-timeout");
    }

    var report=new{status="PASS",checks=checks.Count,passed=checks,scope="real loopback HTTP/WebSocket and synthetic TCP backend only",nativeGameExecuted=false,sqlReadOrWritten=false,productionTlsPlaytested=false,actualEnginePlaytested=false};
    string output=args.Length>0?Path.GetFullPath(args[0]):Path.Combine(Environment.CurrentDirectory,".staging/offline-shop-gateway-qa.json");
    Directory.CreateDirectory(Path.GetDirectoryName(output)!);await File.WriteAllTextAsync(output,JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true}));
    Console.WriteLine($"PASS {checks.Count} checks. No native game or SQL execution.");
}
finally
{
    await app.StopAsync(CancellationToken.None);foreach(var ws in sockets)ws.Dispose();foreach(var peer in peers)peer.Dispose();listener.Stop();
    Environment.SetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE",previous);
}
sealed class TestClock:TimeProvider
{
    DateTimeOffset now=new(2026,11,16,0,0,0,TimeSpan.Zero);
    public override DateTimeOffset GetUtcNow()=>now;
    public void Advance(TimeSpan elapsed)=>now+=elapsed;
}
sealed class StalledSendWebSocket:WebSocket
{
    WebSocketState state=WebSocketState.Open;
    public override WebSocketCloseStatus? CloseStatus=>null;
    public override string? CloseStatusDescription=>null;
    public override WebSocketState State=>state;
    public override string? SubProtocol=>null;
    public override void Abort(){state=WebSocketState.Aborted;}
    public override Task CloseAsync(WebSocketCloseStatus closeStatus,string? statusDescription,CancellationToken cancellationToken){state=WebSocketState.Closed;return Task.CompletedTask;}
    public override Task CloseOutputAsync(WebSocketCloseStatus closeStatus,string? statusDescription,CancellationToken cancellationToken){state=WebSocketState.CloseSent;return Task.CompletedTask;}
    public override void Dispose(){state=WebSocketState.Closed;}
    public override Task<WebSocketReceiveResult> ReceiveAsync(ArraySegment<byte> buffer,CancellationToken cancellationToken)=>Task.Delay(Timeout.Infinite,cancellationToken).ContinueWith<WebSocketReceiveResult>(_=>throw new OperationCanceledException(cancellationToken),TaskScheduler.Default);
    public override async Task SendAsync(ArraySegment<byte> buffer,WebSocketMessageType messageType,bool endOfMessage,CancellationToken cancellationToken)=>await Task.Delay(Timeout.Infinite,cancellationToken);
}
