using System.Security.Authentication;
using System.Threading.RateLimiting;
using Microsoft.AspNetCore.RateLimiting;
using Microsoft.AspNetCore.Server.Kestrel.Https;

namespace NageOfflineShop.Gateway;

public static class GatewayApplication
{
    public static WebApplication Build(GatewaySettings settings)
    {
        settings.Validate();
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
        builder.Services.AddSingleton(settings);builder.Services.AddSingleton<SessionHub>();
        var app=builder.Build();var hub=app.Services.GetRequiredService<SessionHub>();
        app.Lifetime.ApplicationStopping.Register(hub.CloseAll);
        app.Use(async(c,next)=>{c.Response.Headers.CacheControl="no-store";try{await next();}catch(OperationCanceledException){if(!c.Response.HasStarted)c.Response.StatusCode=503;}catch(Exception){if(!c.Response.HasStarted)c.Response.StatusCode=503;}});
        app.UseRateLimiter();
        app.UseWebSockets(new WebSocketOptions{KeepAliveInterval=TimeSpan.FromSeconds(20),KeepAliveTimeout=TimeSpan.FromSeconds(60)});
        // Companion ProbeAsync and TransportTests validate these exact /health fields.
        app.MapGet("/health",()=>Results.Ok(new{status="prototype",enginePlaytested=false})).RequireRateLimiting("status");
        app.MapGet("/session/status",(HttpContext c)=>hub.Status(c.Request.Headers.Authorization.ToString()) is{} own?Results.Ok(own):Results.Unauthorized()).RequireRateLimiting("status");
        app.MapPost("/session/close",(HttpContext c)=>
        {
            if(!hub.CloseOwned(c.Request.Headers.Authorization.ToString()))return Results.Unauthorized();return Results.Ok(new{closed=true});
        }).RequireRateLimiting("close");
        app.MapGet("/tunnel",async(HttpContext c)=>
        {
            if(!c.WebSockets.IsWebSocketRequest){c.Response.StatusCode=400;return;}
            var opened=await hub.Open(c.Connection.RemoteIpAddress,c.RequestAborted);if(opened==null){c.Response.StatusCode=429;return;}
            var session=opened.Value.session;string token=opened.Value.token;opened=null;
            try
            {
                using var ws=await c.WebSockets.AcceptWebSocketAsync();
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
