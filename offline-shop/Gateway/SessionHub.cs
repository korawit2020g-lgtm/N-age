using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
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
    readonly Dictionary<string,int> perAddress=new(StringComparer.Ordinal);
    readonly Dictionary<string,int> retainedPerAddress=new(StringComparer.Ordinal);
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
    // One budget per IPv4 address or IPv6 /64, so a single client cannot take
    // every upstream slot by rotating addresses inside its own prefix.
    public static string AddressKey(IPAddress? address)
    {
        if(address==null)return "unknown";
        if(address.IsIPv4MappedToIPv6)address=address.MapToIPv4();
        if(address.AddressFamily!=AddressFamily.InterNetworkV6)return address.ToString();
        var bytes=address.GetAddressBytes();Array.Clear(bytes,8,8);
        return new IPAddress(bytes)+"/64";
    }
    public int AddressCount(string addressKey){lock(perAddress)return perAddress.GetValueOrDefault(addressKey);}
    public int RetainedAddressCount(string addressKey){lock(perAddress)return retainedPerAddress.GetValueOrDefault(addressKey);}
    public int TotalAddressCount(string addressKey){lock(perAddress)return perAddress.GetValueOrDefault(addressKey)+retainedPerAddress.GetValueOrDefault(addressKey);}
    public bool HasCapacity(IPAddress? remote)
    {
        if(Volatile.Read(ref stopping)!=0)return false;
        if(slots.CurrentCount<=0)return false;
        string key=AddressKey(remote);
        lock(perAddress)
        {
            int attached=perAddress.GetValueOrDefault(key);
            int retained=retainedPerAddress.GetValueOrDefault(key);
            if(attached>=settings.MaxSessionsPerAddress)return false;
            if(attached+retained>=settings.MaxTotalSessionsPerAddress)return false;
            return true;
        }
    }
    bool ReserveAddress(string key)
    {
        lock(perAddress)
        {
            int attached=perAddress.GetValueOrDefault(key);
            int retained=retainedPerAddress.GetValueOrDefault(key);
            if(attached>=settings.MaxSessionsPerAddress)return false;
            if(attached+retained>=settings.MaxTotalSessionsPerAddress)return false;
            perAddress[key]=attached+1;return true;
        }
    }
    void ReleaseAddress(string key)
    {
        lock(perAddress)
        {
            if(!perAddress.TryGetValue(key,out int current))return;
            if(current<=1)perAddress.Remove(key);else perAddress[key]=current-1;
        }
    }
    bool TryTransitionToRetainedAddress(string key)
    {
        lock(perAddress)
        {
            int retained=retainedPerAddress.GetValueOrDefault(key);
            if(retained>=settings.MaxRetainedSessionsPerAddress)return false;
            retainedPerAddress[key]=retained+1;
            if(perAddress.TryGetValue(key,out int attached))
            {
                if(attached<=1)perAddress.Remove(key);else perAddress[key]=attached-1;
            }
            return true;
        }
    }
    void ReleaseRetainedAddress(string key)
    {
        lock(perAddress)
        {
            if(!retainedPerAddress.TryGetValue(key,out int current))return;
            if(current<=1)retainedPerAddress.Remove(key);else retainedPerAddress[key]=current-1;
        }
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
    public Task<(GatewaySession session,string token)?> Open(CancellationToken cancellation)=>Open(IPAddress.Loopback,cancellation);
    public async Task<(GatewaySession session,string token)?> Open(IPAddress? remote,CancellationToken cancellation)
    {
        if(Volatile.Read(ref stopping)!=0)return null;
        string address=AddressKey(remote);
        if(!ReserveAddress(address))return null;
        if(!slots.Wait(0)){ReleaseAddress(address);return null;}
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
                history.Remember(hash,status,address);
                if(sessions.TryRemove(hash,out _))slots.Release();
            },()=>ReleaseAddress(address),()=>TryTransitionToRetainedAddress(address),()=>ReleaseRetainedAddress(address),transitionReleasesAttached:true);
            if(!sessions.TryAdd(hash,session))throw new InvalidOperationException("Session allocation failed.");
            published=true;
            if(Volatile.Read(ref stopping)!=0){session.Close("gateway-stopping");throw new OperationCanceledException("Gateway is stopping.");}
            return(session,token);
        }
        catch{tcp.Dispose();if(!published){slots.Release();ReleaseAddress(address);}throw;}
    }
    public void CloseAll(){Interlocked.Exchange(ref stopping,1);foreach(var session in sessions.Values)session.Close("gateway-stopping");}
}

sealed class SessionRateLimiter
{
    readonly double maxBytesPerSec;
    readonly double maxFramesPerSec;
    double byteTokens;
    double frameTokens;
    long lastTicks=Stopwatch.GetTimestamp();

    public SessionRateLimiter(double maxBytesPerSec,double maxFramesPerSec)
    {
        this.maxBytesPerSec=maxBytesPerSec;
        this.maxFramesPerSec=maxFramesPerSec;
        byteTokens=maxBytesPerSec;
        frameTokens=maxFramesPerSec;
    }

    public bool TryConsume(int bytes)
    {
        long now=Stopwatch.GetTimestamp();
        double elapsedSec=(double)(now-lastTicks)/Stopwatch.Frequency;
        if(elapsedSec>0)
        {
            byteTokens=Math.Min(maxBytesPerSec,byteTokens+elapsedSec*maxBytesPerSec);
            frameTokens=Math.Min(maxFramesPerSec,frameTokens+elapsedSec*maxFramesPerSec);
            lastTicks=now;
        }
        if(frameTokens<1.0||byteTokens<bytes)return false;
        frameTokens-=1.0;
        byteTokens-=bytes;
        return true;
    }
}

public sealed class GatewaySession
{
    readonly GatewaySettings settings;
    readonly TcpClient upstream;
    readonly Action<GatewaySessionStatus> removed;
    readonly Action releaseAddress;
    readonly Func<bool> tryReserveRetained;
    readonly Action releaseRetainedAddress;
    readonly bool transitionReleasesAttached;
    readonly object gate=new();
    readonly SemaphoreSlim sends=new(1,1);
    readonly CancellationTokenSource lifetime=new();
    // Cached so loops can still observe cancellation after Close disposes the
    // source (Close always cancels before disposing).
    readonly CancellationToken stop;
    readonly NativeFrames frames;
    volatile WebSocket? socket;
    Timer? retentionTimer;
    string state="attached";
    bool shopActive,retainedReserved;
    int closed,addressReleased;
    readonly DateTimeOffset createdUtc=DateTimeOffset.UtcNow;
    DateTimeOffset? detachedUtc,closedUtc;
    string? closeReason,lastServerOpcode;
    long bytesClientToServer,bytesServerToClient,serverFrames;
    internal const int MaxEmptyFragments=16;
    internal const int MaxRejectedDetaches=5;
    public GatewaySession(GatewaySettings settings,TcpClient upstream,Action<GatewaySessionStatus> removed,Action? releaseAddress=null,Func<bool>? tryReserveRetained=null,Action? releaseRetainedAddress=null,bool transitionReleasesAttached=false)
    {
        this.settings=settings;this.upstream=upstream;this.removed=removed;
        this.releaseAddress=releaseAddress??(()=>{});
        this.tryReserveRetained=tryReserveRetained??(()=>true);
        this.releaseRetainedAddress=releaseRetainedAddress??(()=>{});
        this.transitionReleasesAttached=transitionReleasesAttached;
        stop=lifetime.Token;frames=new NativeFrames(settings.MaxServerPayloadBytes);
    }
    public string Id {get;}=Guid.NewGuid().ToString("N");
    public GatewaySessionStatus Status()
    {
        lock(gate)return new(Id,state,shopActive,true,false,createdUtc,detachedUtc,closedUtc,closeReason,
            Interlocked.Read(ref bytesClientToServer),Interlocked.Read(ref bytesServerToClient),serverFrames,lastServerOpcode);
    }
    bool Detached {get{lock(gate)return state=="detached";}}
    public bool Retained=>Detached;
    void ReleaseAddressOnce(){if(Interlocked.Exchange(ref addressReleased,1)==0)releaseAddress();}
    public void Close(string reason="unexpected-client-disconnect")=>CloseCore(reason,attachedOnly:false);
    void CloseCore(string reason,bool attachedOnly)
    {
        GatewaySessionStatus final;
        bool hadRetained;
        Timer? timer;
        lock(gate)
        {
            if(attachedOnly&&state!="attached")return;
            if(Interlocked.Exchange(ref closed,1)!=0)return;
            hadRetained=retainedReserved;
            timer=retentionTimer;retentionTimer=null;
            state="closed";shopActive=false;closedUtc=DateTimeOffset.UtcNow;closeReason=reason;final=Status();
        }
        timer?.Dispose();
        lifetime.Cancel();upstream.Dispose();
        var current=socket;socket=null;
        try{current?.Abort();}catch(ObjectDisposedException){}
        ReleaseAddressOnce();
        if(hadRetained)releaseRetainedAddress();
        // The active entry already returns the final state. Publish its immutable
        // history before removal, without a temporary missing-token gap.
        removed(final);
        lifetime.Dispose();
        // sends is intentionally not disposed synchronously: concurrent Send/Attach
        // tasks may still exit its WaitAsync/Release, and SemaphoreSlim without
        // AvailableWaitHandle owns no unmanaged resources.
    }
    async Task Send(ReadOnlyMemory<byte> data,WebSocketMessageType type,bool attachedOnly=false)
    {
        using var writeCts=CancellationTokenSource.CreateLinkedTokenSource(stop);
        writeCts.CancelAfter(settings.EffectiveWriteTimeout);
        try{await sends.WaitAsync(writeCts.Token);}
        catch(OperationCanceledException)when(!stop.IsCancellationRequested&&writeCts.IsCancellationRequested)
        {
            Close("write-timeout");
            throw;
        }
        try
        {
            if(!attachedOnly||!Detached)
            {
                var current=socket??throw new ObjectDisposedException(nameof(WebSocket));
                await current.SendAsync(data,type,true,writeCts.Token);
            }
        }
        catch(OperationCanceledException)when(!stop.IsCancellationRequested&&writeCts.IsCancellationRequested)
        {
            Close("write-timeout");
            throw;
        }
        finally{sends.Release();}
    }
    Task Text(object value)=>Send(JsonSerializer.SerializeToUtf8Bytes(value),WebSocketMessageType.Text);
    public async Task Attach(WebSocket webSocket,string token,CancellationToken requestAborted)
    {
        socket=webSocket;
        string reason="unexpected-client-disconnect";
        int idleExpired=0;
        // Closes tunnels that never forward non-empty binary client data
        // (unauthenticated or idle sockets) so they cannot pin upstream slots.
        var firstMessage=new CancellationTokenSource();
        bool firstMessageDisarmed=false;
        var rateLimiter=new SessionRateLimiter(settings.MaxClientBytesPerSecond,settings.MaxClientFramesPerSecond);
        using var maxAttachedTimer=new Timer(_=>CloseCore("attached-duration-expired",attachedOnly:true),null,settings.EffectiveMaxAttachedDuration,Timeout.InfiniteTimeSpan);
        try
        {
            if(Volatile.Read(ref closed)!=0)return;
            firstMessage.CancelAfter(TimeSpan.FromSeconds(settings.FirstMessageTimeoutSeconds));
            using var idle=firstMessage.Token.Register(()=>{Interlocked.Exchange(ref idleExpired,1);CloseCore("client-idle-timeout",attachedOnly:true);});
            await Text(new{type="ready",token,sessionId=Id,prototype=true});
            token="";
            _=ReadUpstream();
            using var attached=CancellationTokenSource.CreateLinkedTokenSource(requestAborted,stop);
            var buffer=new byte[8192];using var control=new MemoryStream();long messageBytes=0;int emptyFragments=0;int rejectedDetaches=0;
            while(!attached.IsCancellationRequested)
            {
                WebSocketReceiveResult r;
                if(firstMessageDisarmed)
                {
                    using var readIdle=CancellationTokenSource.CreateLinkedTokenSource(attached.Token);
                    readIdle.CancelAfter(settings.EffectiveAttachedIdleTimeout);
                    try{r=await webSocket.ReceiveAsync(buffer,readIdle.Token);}
                    catch(OperationCanceledException)when(!attached.IsCancellationRequested&&readIdle.IsCancellationRequested)
                    {
                        reason="attached-idle-timeout";
                        CloseCore(reason,attachedOnly:true);
                        return;
                    }
                }
                else
                {
                    r=await webSocket.ReceiveAsync(buffer,attached.Token);
                }
                if(r.MessageType==WebSocketMessageType.Close)break;
                messageBytes+=r.Count;
                if(messageBytes>settings.MaxClientMessageBytes)throw new InvalidDataException("Client message bound exceeded.");
                if(r.Count==0&&(r.MessageType==WebSocketMessageType.Binary||!r.EndOfMessage)&&++emptyFragments>MaxEmptyFragments)
                    throw new InvalidDataException("Too many empty client fragments.");
                if(r.MessageType==WebSocketMessageType.Binary)
                {
                    // A single receiver owns all client writes. Once detach is
                    // accepted, it returns without forwarding any later data.
                    if(!Detached&&r.Count>0)
                    {
                        if(!rateLimiter.TryConsume(r.Count))
                        {
                            reason="client-rate-limit";
                            Close(reason);
                            return;
                        }
                        using var writeCts=CancellationTokenSource.CreateLinkedTokenSource(attached.Token);
                        writeCts.CancelAfter(settings.EffectiveWriteTimeout);
                        try
                        {
                            await upstream.GetStream().WriteAsync(buffer.AsMemory(0,r.Count),writeCts.Token);
                        }
                        catch(OperationCanceledException)when(!attached.IsCancellationRequested&&writeCts.IsCancellationRequested)
                        {
                            reason="write-timeout";
                            Close(reason);
                            return;
                        }
                        Interlocked.Add(ref bytesClientToServer,r.Count);
                        // Disarm the first-message idle timer ONLY after real
                        // non-zero binary bytes have been written to upstream.
                        if(!firstMessageDisarmed){firstMessageDisarmed=true;idle.Dispose();firstMessage.Dispose();}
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
                        bool accepted=false;
                        string rejectReason="shop-not-active";
                        lock(gate)
                        {
                            if(state=="attached"&&shopActive)
                            {
                                if(tryReserveRetained())
                                {
                                    retainedReserved=true;
                                    if(transitionReleasesAttached)Interlocked.Exchange(ref addressReleased,1);
                                    state="detached";
                                    detachedUtc=DateTimeOffset.UtcNow;
                                    retentionTimer=new Timer(_=>Close("retained-duration-expired"),null,settings.EffectiveRetainedDuration,Timeout.InfiniteTimeSpan);
                                    accepted=true;
                                }
                                else rejectReason="retained-limit-reached";
                            }
                        }
                        if(!accepted)
                        {
                            if(++rejectedDetaches>MaxRejectedDetaches)throw new InvalidDataException("Too many rejected detach attempts.");
                            await Text(new{type="detach-rejected",reason=rejectReason});
                        }
                        else
                        {
                            if(!firstMessageDisarmed){firstMessageDisarmed=true;idle.Dispose();firstMessage.Dispose();}
                            // Retained shops switch from the attached-tunnel budget
                            // to the per-address retained-session budget.
                            ReleaseAddressOnce();
                            await Text(new{type="detached"});
                            using var closeCts=CancellationTokenSource.CreateLinkedTokenSource(stop);
                            closeCts.CancelAfter(settings.EffectiveWriteTimeout);
                            bool acquired=false;
                            try
                            {
                                await sends.WaitAsync(closeCts.Token);
                                acquired=true;
                                await webSocket.CloseOutputAsync(WebSocketCloseStatus.NormalClosure,"detached",closeCts.Token);
                            }
                            catch(OperationCanceledException)when(!stop.IsCancellationRequested){}
                            finally
                            {
                                socket=null;
                                if(acquired)sends.Release();
                            }
                            return;
                        }
                    }
                }
                if(r.EndOfMessage){messageBytes=0;control.SetLength(0);}
            }
        }
        catch(Exception e)when(e is InvalidDataException or JsonException){reason="client-protocol-error";}
        catch(Exception e)when(e is IOException or SocketException){reason="socket-exception";}
        catch(Exception e)when(e is WebSocketException or OperationCanceledException or ObjectDisposedException){ }
        finally
        {
            firstMessage.Dispose();
            if(Volatile.Read(ref idleExpired)!=0)reason="client-idle-timeout";
            if(!Detached)Close(reason);
        }
    }
    async Task ReadUpstream()
    {
        string reason="upstream-eof";
        try
        {
            var buffer=new byte[8192];var stream=upstream.GetStream();
            while(!stop.IsCancellationRequested)
            {
                int n=await stream.ReadAsync(buffer,stop);if(n==0)break;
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
