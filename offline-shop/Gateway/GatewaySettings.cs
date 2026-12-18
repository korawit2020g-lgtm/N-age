using System.Security.Cryptography.X509Certificates;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Net;
using System.Net.NetworkInformation;

namespace NageOfflineShop.Gateway;

public sealed class GatewaySettings
{
    public string ListenUrl {get;set;}="https://0.0.0.0:7443";
    public string LocalMachineThumbprint {get;set;}="";
    public string UpstreamHost {get;set;}="127.0.0.1";
    public int UpstreamPort {get;set;}=100;
    public int MaxSessions {get;set;}=200;
    public int MaxServerPayloadBytes {get;set;}=65535;
    public int MaxClientMessageBytes {get;set;}=65536;
    public int ConnectTimeoutSeconds {get;set;}=5;
    // Optional shared secret sent by Companion via X-Gateway-Token header on /tunnel.
    public string TunnelAuthToken {get;set;}="";
    // Maximum concurrent raw TCP connections per remote IP (IPv4 /32, IPv6 /64) at Kestrel layer.
    public int MaxConnectionsPerIp {get;set;}=16;
    // Concurrent attached (not yet detached) tunnels from one client address
    // (IPv4 /32, IPv6 /64). Retained offline shops use MaxRetainedSessionsPerAddress.
    public int MaxSessionsPerAddress {get;set;}=8;
    // Concurrent detached (retained offline shop) sessions from one client
    // address (IPv4 /32, IPv6 /64). Released only when the retained session closes.
    public int MaxRetainedSessionsPerAddress {get;set;}=4;
    // Combined cap across attached + retained sessions per client address so one IP
    // cannot hold MaxSessionsPerAddress + MaxRetainedSessionsPerAddress simultaneously.
    public int MaxTotalSessionsPerAddress {get;set;}=6;
    // Maximum duration (hours) a detached offline shop session may remain open
    // before the gateway closes it cleanly.
    public int MaxRetainedDurationHours {get;set;}=48;
    // Per-write timeout (seconds) for WebSocket sends and upstream TCP writes.
    public int WriteTimeoutSeconds {get;set;}=10;
    // Ongoing read-inactivity timeout (seconds) on attached sessions after first message.
    public int AttachedIdleTimeoutSeconds {get;set;}=300;
    // Maximum duration (hours) an attached session may remain open without detaching.
    public int MaxAttachedHours {get;set;}=24;
    // Per-session client->upstream flood caps.
    public int MaxClientBytesPerSecond {get;set;}=65536;
    public int MaxClientFramesPerSecond {get;set;}=80;
    // Per-IP per-minute HTTP rate limits for tunnel and control endpoints.
    public int TunnelRateLimitPerMinute {get;set;}=30;
    public int StatusRateLimitPerMinute {get;set;}=300;
    public int CloseRateLimitPerMinute {get;set;}=30;
    // A tunnel must forward its first non-empty binary client message within
    // this time or it is closed, so idle/unauthenticated sockets cannot hold upstream slots.
    public int FirstMessageTimeoutSeconds {get;set;}=30;
    public bool Testing {get;set;}
    [JsonIgnore] internal TimeSpan? RetainedDurationOverride {get;set;}
    [JsonIgnore] internal TimeSpan EffectiveRetainedDuration => RetainedDurationOverride ?? TimeSpan.FromHours(MaxRetainedDurationHours);
    [JsonIgnore] internal TimeSpan? WriteTimeoutOverride {get;set;}
    [JsonIgnore] internal TimeSpan EffectiveWriteTimeout => WriteTimeoutOverride ?? TimeSpan.FromSeconds(WriteTimeoutSeconds);
    [JsonIgnore] internal TimeSpan? AttachedIdleTimeoutOverride {get;set;}
    [JsonIgnore] internal TimeSpan EffectiveAttachedIdleTimeout => AttachedIdleTimeoutOverride ?? TimeSpan.FromSeconds(AttachedIdleTimeoutSeconds);
    [JsonIgnore] internal TimeSpan? MaxAttachedDurationOverride {get;set;}
    [JsonIgnore] internal TimeSpan EffectiveMaxAttachedDuration => MaxAttachedDurationOverride ?? TimeSpan.FromHours(MaxAttachedHours);
    public static GatewaySettings Load(string path)=>JsonSerializer.Deserialize<GatewaySettings>(File.ReadAllText(Path.GetFullPath(path)),new JsonSerializerOptions{PropertyNameCaseInsensitive=true})??throw new InvalidOperationException("Invalid gateway settings.");
    public void Validate()
    {
        if(!Uri.TryCreate(ListenUrl,UriKind.Absolute,out var uri)||uri.AbsolutePath!="/"||uri.Query!=""||uri.Fragment!=""||uri.UserInfo!="")throw new InvalidOperationException("ListenUrl must be one absolute origin.");
        if(!IPAddress.TryParse(UpstreamHost,out var address)||(!IPAddress.IsLoopback(address)&&!NetworkInterface.GetAllNetworkInterfaces().SelectMany(n=>n.GetIPProperties().UnicastAddresses).Any(n=>n.Address.Equals(address)))||UpstreamPort<1||UpstreamPort>65535)
            throw new InvalidOperationException("Upstream must be a literal loopback/local NIC address and the configured player port.");
        if(TunnelAuthToken is null||(!string.IsNullOrEmpty(TunnelAuthToken)&&(TunnelAuthToken.Length>256||TunnelAuthToken.Any(c=>c<0x21||c>0x7E))))
            throw new InvalidOperationException("TunnelAuthToken must contain printable non-whitespace ASCII characters only (max 256).");
        if(MaxSessions<1||MaxSessions>1000||MaxServerPayloadBytes<2||MaxServerPayloadBytes>65535||MaxClientMessageBytes<512||MaxClientMessageBytes>1048576||ConnectTimeoutSeconds<1||ConnectTimeoutSeconds>30||MaxConnectionsPerIp<1||MaxConnectionsPerIp>1000||MaxSessionsPerAddress<1||MaxSessionsPerAddress>1000||MaxRetainedSessionsPerAddress<1||MaxRetainedSessionsPerAddress>1000||MaxTotalSessionsPerAddress<1||MaxTotalSessionsPerAddress>1000||MaxRetainedDurationHours<1||MaxRetainedDurationHours>720||WriteTimeoutSeconds<1||WriteTimeoutSeconds>120||AttachedIdleTimeoutSeconds<1||AttachedIdleTimeoutSeconds>86400||MaxAttachedHours<1||MaxAttachedHours>720||MaxClientBytesPerSecond<64||MaxClientBytesPerSecond>10*1024*1024||MaxClientFramesPerSecond<1||MaxClientFramesPerSecond>10000||TunnelRateLimitPerMinute<1||TunnelRateLimitPerMinute>1000||StatusRateLimitPerMinute<1||StatusRateLimitPerMinute>10000||CloseRateLimitPerMinute<1||CloseRateLimitPerMinute>1000||FirstMessageTimeoutSeconds<1||FirstMessageTimeoutSeconds>300)throw new InvalidOperationException("Gateway bounds are invalid.");
        if(Testing)
        {
            if(Environment.GetEnvironmentVariable("NAGE_OFFLINE_SHOP_TEST_MODE")!="1"||uri.Scheme!="http"||!uri.IsLoopback)throw new InvalidOperationException("HTTP fixtures require Testing=true, loopback and NAGE_OFFLINE_SHOP_TEST_MODE=1.");
        }
        else if(uri.Scheme!="https"||string.IsNullOrWhiteSpace(LocalMachineThumbprint))throw new InvalidOperationException("Production requires HTTPS and LocalMachineThumbprint.");
    }
    public X509Certificate2 Certificate()
    {
        using var store=new X509Store(StoreName.My,StoreLocation.LocalMachine);store.Open(OpenFlags.ReadOnly);
        var found=store.Certificates.Find(X509FindType.FindByThumbprint,LocalMachineThumbprint.Replace(" ","",StringComparison.Ordinal),false);
        if(found.Count!=1||!found[0].HasPrivateKey||found[0].NotAfter<=DateTime.Now||found[0].NotBefore>DateTime.Now)throw new InvalidOperationException("A valid unique LocalMachine\\My TLS certificate with private key is required.");
        return found[0];
    }
}
