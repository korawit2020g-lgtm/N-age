using System.Net;
using System.Net.WebSockets;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Text;
using System.Threading.RateLimiting;
using Microsoft.AspNetCore.Connections;
using Microsoft.AspNetCore.RateLimiting;
using Microsoft.AspNetCore.Server.Kestrel.Https;

namespace NageOfflineShop.Gateway;

internal sealed class PerIpConnectionLimiter(int maxPerIp)
{
    readonly object gate=new();
    readonly Dictionary<string,int> counts=new(StringComparer.Ordinal);
    public bool TryAcquire(string key)
    {
        lock(gate)
        {
            int current=counts.GetValueOrDefault(key);
            if(current>=maxPerIp)return false;
            counts[key]=current+1;
            return true;
        }
    }
    public void Release(string key)
    {
        lock(gate)
        {
            if(!counts.TryGetValue(key,out int current))return;
            if(current<=1)counts.Remove(key);
            else counts[key]=current-1;
        }
    }
    public int Count(string key){lock(gate)return counts.GetValueOrDefault(key);}
}

public static class GatewayApplication
{
    internal static bool IsValidTunnelToken(HttpRequest request,string expectedToken)
    {
        if(string.IsNullOrEmpty(expectedToken))return true;
        if(!request.Headers.TryGetValue("X-Gateway-Token",out var values)||values.Count!=1)return false;
        string? provided=values[0];
        if(string.IsNullOrEmpty(provided))return false;
        byte[] expectedBytes=Encoding.UTF8.GetBytes(expectedToken);
        byte[] providedBytes=Encoding.UTF8.GetBytes(provided);
        return CryptographicOperations.FixedTimeEquals(providedBytes,expectedBytes);
    }

    public static WebApplication Build(GatewaySettings settings)
    {
        settings.Validate();
        var connectionLimiter=new PerIpConnectionLimiter(settings.MaxConnectionsPerIp);
        var builder=WebApplication.CreateBuilder(new WebApplicationOptions{Args=[],ContentRootPath=AppContext.BaseDirectory});
        builder.Host.UseWindowsService(o=>o.ServiceName="Nage9OfflineShop");
        builder.Logging.SetMinimumLevel(LogLevel.Warning);
        builder.Logging.AddFilter("Microsoft.AspNetCore",LogLevel.Warning);
        builder.WebHost.UseUrls(settings.ListenUrl);
        builder.WebHost.ConfigureKestrel(k=>
        {
            k.Limits.MaxRequestBodySize=1024;
            k.Limits.MaxConcurrentUpgradedConnections=settings.MaxSessions+32;
            k.Limits.MaxConcurrentConnections=Math.Max(settings.MaxSessions*2+64,128);
            k.Limits.KeepAliveTimeout=TimeSpan.FromSeconds(15);
            k.Limits.RequestHeadersTimeout=TimeSpan.FromSeconds(10);
            k.ConfigureEndpointDefaults(listenOptions=>
            {
                listenOptions.Use(next=>async connection=>
                {
                    var remoteIp=(connection.RemoteEndPoint as IPEndPoint)?.Address;
                    string key=SessionHub.AddressKey(remoteIp);
                    if(!connectionLimiter.TryAcquire(key))
                    {
                        connection.Abort();
                        return;
                    }
                    try{await next(connection);}
                    finally{connectionLimiter.Release(key);}
                });
            });
            if(!settings.Testing)
            {
                k.ConfigureHttpsDefaults(h=>
                {
                    h.ServerCertificate=settings.Certificate();
                    h.SslProtocols=SslProtocols.Tls12|SslProtocols.Tls13;
                });
            }
        });
        builder.Services.AddRateLimiter(options=>
        {
            options.RejectionStatusCode=StatusCodes.Status429TooManyRequests;
            options.AddPolicy("tunnel",context=>RateLimitPartition.GetFixedWindowLimiter(
                SessionHub.AddressKey(context.Connection.RemoteIpAddress),
                _=>new FixedWindowRateLimiterOptions
                {
                    PermitLimit=settings.TunnelRateLimitPerMinute,
                    Window=TimeSpan.FromMinutes(1),
                    QueueLimit=0,
                    AutoReplenishment=true
                }));
            options.AddPolicy("status",context=>RateLimitPartition.GetFixedWindowLimiter(
                SessionHub.AddressKey(context.Connection.RemoteIpAddress),
                _=>new FixedWindowRateLimiterOptions
                {
                    PermitLimit=settings.StatusRateLimitPerMinute,
                    Window=TimeSpan.FromMinutes(1),
                    QueueLimit=0,
                    AutoReplenishment=true
                }));
            options.AddPolicy("close",context=>RateLimitPartition.GetFixedWindowLimiter(
                SessionHub.AddressKey(context.Connection.RemoteIpAddress),
                _=>new FixedWindowRateLimiterOptions
                {
                    PermitLimit=settings.CloseRateLimitPerMinute,
                    Window=TimeSpan.FromMinutes(1),
                    QueueLimit=0,
                    AutoReplenishment=true
                }));
        });
        builder.Services.AddSingleton(settings);
        builder.Services.AddSingleton(connectionLimiter);
        builder.Services.AddSingleton<SessionHub>();
        var app=builder.Build();var hub=app.Services.GetRequiredService<SessionHub>();
        if(!settings.Testing&&string.IsNullOrEmpty(settings.TunnelAuthToken))
        {
            app.Logger.LogWarning("SECURITY WARNING: TunnelAuthToken is empty in production! Configure a 32-byte random TunnelAuthToken in settings.json and Companion Nage9-Offline-Shop.json to authenticate /tunnel connections.");
        }
        app.Lifetime.ApplicationStopping.Register(hub.CloseAll);
        app.Use(async(c,next)=>{c.Response.Headers.CacheControl="no-store";try{await next();}catch(OperationCanceledException){if(!c.Response.HasStarted)c.Response.StatusCode=503;}catch(Exception){if(!c.Response.HasStarted)c.Response.StatusCode=503;}});
        app.UseRateLimiter();
        app.UseWebSockets(new WebSocketOptions{KeepAliveInterval=TimeSpan.FromSeconds(20),KeepAliveTimeout=TimeSpan.FromSeconds(60)});
        // Companion ProbeAsync and TransportTests validate these exact /health fields.
        app.MapGet("/health",(HttpContext c)=>
        {
            c.Response.Headers.Connection="close";
            return Results.Ok(new{status="prototype",enginePlaytested=false});
        }).RequireRateLimiting("status");
        app.MapGet("/session/status",(HttpContext c)=>hub.Status(c.Request.Headers.Authorization.ToString()) is{} own?Results.Ok(own):Results.Unauthorized()).RequireRateLimiting("status");
        app.MapPost("/session/close",(HttpContext c)=>
        {
            if(!hub.CloseOwned(c.Request.Headers.Authorization.ToString()))return Results.Unauthorized();return Results.Ok(new{closed=true});
        }).RequireRateLimiting("close");
        app.MapGet("/tunnel",async(HttpContext c)=>
        {
            // Reject browser-initiated Cross-Site WebSocket Hijacking attempts; native Companion sends no Origin header.
            if(c.Request.Headers.TryGetValue("Origin",out var originValues)&&originValues.Any(v=>!string.IsNullOrWhiteSpace(v)))
            {
                c.Response.StatusCode=StatusCodes.Status403Forbidden;
                return;
            }
            // Enforce shared tunnel auth token (fixed-time) BEFORE WebSocket upgrade or upstream connect.
            if(!string.IsNullOrEmpty(settings.TunnelAuthToken)&&!IsValidTunnelToken(c.Request,settings.TunnelAuthToken))
            {
                c.Response.StatusCode=StatusCodes.Status401Unauthorized;
                return;
            }
            if(!c.WebSockets.IsWebSocketRequest){c.Response.StatusCode=StatusCodes.Status400BadRequest;return;}
            // Fast pre-check rejects already-capped callers with HTTP 429 without upgrading or opening upstream.
            if(!hub.HasCapacity(c.Connection.RemoteIpAddress)){c.Response.StatusCode=StatusCodes.Status429TooManyRequests;return;}
            // Complete WebSocket handshake BEFORE opening upstream TCP socket to 127.0.0.1:100
            // so failed or malformed WS handshakes never allocate upstream game sockets.
            using var ws=await c.WebSockets.AcceptWebSocketAsync();
            (GatewaySession session,string token)? opened;
            try
            {
                opened=await hub.Open(c.Connection.RemoteIpAddress,c.RequestAborted);
            }
            catch
            {
                try
                {
                    using var closeCts=new CancellationTokenSource(TimeSpan.FromSeconds(2));
                    await ws.CloseOutputAsync(WebSocketCloseStatus.InternalServerError,"upstream-unavailable",closeCts.Token);
                }
                catch{}
                return;
            }
            if(opened==null)
            {
                try
                {
                    using var closeCts=new CancellationTokenSource(TimeSpan.FromSeconds(2));
                    await ws.CloseOutputAsync(WebSocketCloseStatus.PolicyViolation,"session-limit-reached",closeCts.Token);
                }
                catch{}
                return;
            }
            var session=opened.Value.session;string token=opened.Value.token;opened=null;
            try
            {
                var attached=session.Attach(ws,token,c.RequestAborted);token="";
                await attached;
            }
            finally
            {
                // Retained sessions outlive this HTTP/WebSocket request. Their
                // lifetime is closed only by upstream EOF, owner token, max duration or stop.
                if(!session.Retained)session.Close();
            }
        }).RequireRateLimiting("tunnel");
        return app;
    }
}
