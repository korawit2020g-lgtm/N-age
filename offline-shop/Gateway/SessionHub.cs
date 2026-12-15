using System.Collections.Concurrent;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace NageOfflineShop.Gateway;

public sealed class SessionHub(GatewaySettings settings)
{
    readonly ConcurrentDictionary<string,GatewaySession> sessions=new(StringComparer.Ordinal);
    readonly SemaphoreSlim slots=new(settings.MaxSessions,settings.MaxSessions);
    readonly ClosedSessionHistory history=new(TimeProvider.System);
    int stopping;
    public int Count=>sessions.Count;
    static string Hash(string token)=>Convert.ToHexString(SHA256.HashData(Encoding.ASCII.GetBytes(token)));
    static string? AuthorizedHash(string? authorization)
    {
        if(authorization==null||!authorization.StartsWith("Bearer ",StringComparison.Ordinal))return null;
        string token=authorization[7..];
        if(token.Length!=43||token.Any(c=>!(char.IsAsciiLetterOrDigit(c)||c is '-' or '_')))return null;
        return Hash(token);
    }
    public GatewaySession? Find(string? authorization)=>AuthorizedHash(authorization) is{} hash?sessions.GetValueOrDefault(hash):null;
    public GatewaySessionStatus? Status(string? authorization)
    {
        if(AuthorizedHash(authorization) is not{} hash)return null;
        return sessions.TryGetValue(hash,out var active)?active.Status():history.Find(hash);
    }
    public bool CloseOwned(string? authorization)
    {
        if(AuthorizedHash(authorization) is not{} hash)return false;
        if(sessions.TryGetValue(hash,out var active)){active.Close("explicit-owner-close");return true;}
        return history.Find(hash)!=null;
    }
    public async Task<(GatewaySession session,string token)?> Open(CancellationToken cancellation)
    {
        if(Volatile.Read(ref stopping)!=0||!slots.Wait(0))return null;
        var tcp=new TcpClient();
        bool published=false;
        try
        {
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(cancellation);timeout.CancelAfter(TimeSpan.FromSeconds(settings.ConnectTimeoutSeconds));
            await tcp.ConnectAsync(settings.UpstreamHost,settings.UpstreamPort,timeout.Token);
            if(Volatile.Read(ref stopping)!=0)throw new OperationCanceledException("Gateway is stopping.");
            tcp.NoDelay=true;tcp.Client.SetSocketOption(SocketOptionLevel.Socket,SocketOptionName.KeepAlive,true);
            string token=Convert.ToBase64String(RandomNumberGenerator.GetBytes(32)).TrimEnd('=').Replace('+','-').Replace('/','_');
            string hash=Hash(token);
            var session=new GatewaySession(settings,tcp,status=>
            {
                history.Remember(hash,status);
                if(sessions.TryRemove(hash,out _))slots.Release();
            });
            if(!sessions.TryAdd(hash,session))throw new InvalidOperationException("Session allocation failed.");
            published=true;
            if(Volatile.Read(ref stopping)!=0){session.Close("gateway-stopping");throw new OperationCanceledException("Gateway is stopping.");}
            return(session,token);
        }
        catch{tcp.Dispose();if(!published)slots.Release();throw;}
    }
    public void CloseAll(){Interlocked.Exchange(ref stopping,1);foreach(var session in sessions.Values)session.Close("gateway-stopping");}
}

public sealed class GatewaySession(GatewaySettings settings,TcpClient upstream,Action<GatewaySessionStatus> removed)
{
    readonly object gate=new();
    readonly SemaphoreSlim sends=new(1,1);
    readonly CancellationTokenSource lifetime=new();
    readonly NativeFrames frames=new(settings.MaxServerPayloadBytes);
    WebSocket? socket;
    string state="attached";
    bool shopActive;
    int closed;
    readonly DateTimeOffset createdUtc=DateTimeOffset.UtcNow;
    DateTimeOffset? detachedUtc,closedUtc;
    string? closeReason,lastServerOpcode;
    long bytesClientToServer,bytesServerToClient,serverFrames;
    public string Id {get;}=Guid.NewGuid().ToString("N");
    public GatewaySessionStatus Status()
    {
        lock(gate)return new(Id,state,shopActive,true,false,createdUtc,detachedUtc,closedUtc,closeReason,
            Interlocked.Read(ref bytesClientToServer),Interlocked.Read(ref bytesServerToClient),serverFrames,lastServerOpcode);
    }
    bool Detached {get{lock(gate)return state=="detached";}}
    public bool Retained=>Detached;
    public void Close(string reason="unexpected-client-disconnect")
    {
        if(Interlocked.Exchange(ref closed,1)!=0)return;
        GatewaySessionStatus final;
        lock(gate){state="closed";shopActive=false;closedUtc=DateTimeOffset.UtcNow;closeReason=reason;final=Status();}
        lifetime.Cancel();upstream.Dispose();try{socket?.Abort();}catch(ObjectDisposedException){}
        // The active entry already returns the final state. Publish its immutable
        // history before removal, without a temporary missing-token gap.
        removed(final);
    }
    async Task Send(ReadOnlyMemory<byte> data,WebSocketMessageType type,bool attachedOnly=false)
    {
        await sends.WaitAsync(lifetime.Token);
        try{if(!attachedOnly||!Detached)await socket!.SendAsync(data,type,true,lifetime.Token);}
        finally{sends.Release();}
    }
    Task Text(object value)=>Send(JsonSerializer.SerializeToUtf8Bytes(value),WebSocketMessageType.Text);
    public async Task Attach(WebSocket webSocket,string token,CancellationToken requestAborted)
    {
        socket=webSocket;
        string reason="unexpected-client-disconnect";
        try
        {
            await Text(new{type="ready",token,sessionId=Id,prototype=true});
            token="";
            _=ReadUpstream();
            using var attached=CancellationTokenSource.CreateLinkedTokenSource(requestAborted,lifetime.Token);
            var buffer=new byte[8192];using var control=new MemoryStream();long messageBytes=0;
            while(!attached.IsCancellationRequested)
            {
                var r=await webSocket.ReceiveAsync(buffer,attached.Token);
                if(r.MessageType==WebSocketMessageType.Close)break;
                messageBytes+=r.Count;
                if(messageBytes>settings.MaxClientMessageBytes)throw new InvalidDataException("Client message bound exceeded.");
                if(r.MessageType==WebSocketMessageType.Binary)
                {
                    // A single receiver owns all client writes. Once detach is
                    // accepted, it returns without forwarding any later data.
                    if(!Detached)
                    {
                        await upstream.GetStream().WriteAsync(buffer.AsMemory(0,r.Count),attached.Token);
                        Interlocked.Add(ref bytesClientToServer,r.Count);
                    }
                }
                else if(r.MessageType==WebSocketMessageType.Text)
                {
                    if(control.Length+r.Count>1024)throw new InvalidDataException("Control message bound exceeded.");
                    control.Write(buffer,0,r.Count);
                    if(r.EndOfMessage)
                    {
                        using var doc=JsonDocument.Parse(control.ToArray());
                        if(doc.RootElement.ValueKind!=JsonValueKind.Object||!doc.RootElement.TryGetProperty("type",out var type)||type.ValueKind!=JsonValueKind.String||type.GetString()!="detach")
                            throw new InvalidDataException("Unsupported control message.");
                        bool accepted;
                        lock(gate){accepted=state=="attached"&&shopActive;if(accepted){state="detached";detachedUtc=DateTimeOffset.UtcNow;}}
                        if(!accepted)await Text(new{type="detach-rejected",reason="shop-not-active"});
                        else
                        {
                            await Text(new{type="detached"});
                            await sends.WaitAsync(lifetime.Token);
                            try{await webSocket.CloseOutputAsync(WebSocketCloseStatus.NormalClosure,"detached",lifetime.Token);}
                            finally{sends.Release();}
                            return;
                        }
                    }
                }
                if(r.EndOfMessage){messageBytes=0;control.SetLength(0);}
            }
        }
        catch(Exception e)when(e is IOException or SocketException){reason="socket-exception";}
        catch(Exception e)when(e is WebSocketException or OperationCanceledException or ObjectDisposedException or JsonException){ }
        finally{if(!Detached)Close(reason);}
    }
    async Task ReadUpstream()
    {
        string reason="upstream-eof";
        try
        {
            var buffer=new byte[8192];var stream=upstream.GetStream();
            while(!lifetime.IsCancellationRequested)
            {
                int n=await stream.ReadAsync(buffer,lifetime.Token);if(n==0)break;
                Interlocked.Add(ref bytesServerToClient,n);
                var changes=frames.Feed(buffer.AsSpan(0,n));
                lock(gate){serverFrames=frames.Count;lastServerOpcode=frames.LastOpcode?.ToString("X4");}
                foreach(bool active in changes)
                {
                    bool end;
                    lock(gate){shopActive=active;end=state=="detached"&&!active;}
                    if(end){reason="shop-close-ack";return;}
                }
                if(!Detached)await Send(buffer.AsMemory(0,n),WebSocketMessageType.Binary,attachedOnly:true);
            }
        }
        catch(InvalidDataException){reason="native-frame-invalid";}
        catch(Exception e)when(e is IOException or SocketException){reason="socket-exception";}
        catch(WebSocketException){reason="unexpected-client-disconnect";}
        catch(Exception e)when(e is OperationCanceledException or ObjectDisposedException){ }
        finally{Close(reason);}
    }
}
