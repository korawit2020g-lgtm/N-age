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
    // Concurrent attached (not yet detached) tunnels from one client address
    // (IPv4 /32, IPv6 /64). Retained offline shops use MaxRetainedSessionsPerAddress.
    public int MaxSessionsPerAddress {get;set;}=8;
    // Concurrent detached (retained offline shop) sessions from one client
    // address (IPv4 /32, IPv6 /64). Released only when the retained session closes.
    public int MaxRetainedSessionsPerAddress {get;set;}=4;
    // Maximum duration (hours) a detached offline shop session may remain open
    // before the gateway closes it cleanly.
    public int MaxRetainedDurationHours {get;set;}=48;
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
    public static GatewaySettings Load(string path)=>JsonSerializer.Deserialize<GatewaySettings>(File.ReadAllText(Path.GetFullPath(path)),new JsonSerializerOptions{PropertyNameCaseInsensitive=true})??throw new InvalidOperationException("Invalid gateway settings.");
    public void Validate()
    {
        if(!Uri.TryCreate(ListenUrl,UriKind.Absolute,out var uri)||uri.AbsolutePath!="/"||uri.Query!=""||uri.Fragment!=""||uri.UserInfo!="")throw new InvalidOperationException("ListenUrl must be one absolute origin.");
        if(!IPAddress.TryParse(UpstreamHost,out var address)||(!IPAddress.IsLoopback(address)&&!NetworkInterface.GetAllNetworkInterfaces().SelectMany(n=>n.GetIPProperties().UnicastAddresses).Any(n=>n.Address.Equals(address)))||UpstreamPort<1||UpstreamPort>65535)
            throw new InvalidOperationException("Upstream must be a literal loopback/local NIC address and the configured player port.");
        if(MaxSessions<1||MaxSessions>1000||MaxServerPayloadBytes<2||MaxServerPayloadBytes>65535||MaxClientMessageBytes<512||MaxClientMessageBytes>1048576||ConnectTimeoutSeconds<1||ConnectTimeoutSeconds>30||MaxSessionsPerAddress<1||MaxSessionsPerAddress>1000||MaxRetainedSessionsPerAddress<1||MaxRetainedSessionsPerAddress>1000||MaxRetainedDurationHours<1||MaxRetainedDurationHours>720||TunnelRateLimitPerMinute<1||TunnelRateLimitPerMinute>1000||StatusRateLimitPerMinute<1||StatusRateLimitPerMinute>10000||CloseRateLimitPerMinute<1||CloseRateLimitPerMinute>1000||FirstMessageTimeoutSeconds<1||FirstMessageTimeoutSeconds>300)throw new InvalidOperationException("Gateway bounds are invalid.");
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
