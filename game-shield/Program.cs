using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace NageGameShield;

public sealed record ProxyRoute(string Name, string ListenIp, int ListenPort, string UpstreamHost, int UpstreamPort, int MaxBytesPerSec, int MaxPacketsPerSec);

public sealed class ShieldConfig
{
    public int MaxConnectionsPerIp { get; set; } = 8;
    public int MaxTotalConnections { get; set; } = 600;
    public int MaxNewConnectionsPerMinutePerIp { get; set; } = 30;
    public int IdleTimeoutSeconds { get; set; } = 180;
    public int WriteTimeoutSeconds { get; set; } = 10;
    public int AutoBanDurationSeconds { get; set; } = 300;
    public int ViolationThresholdBeforeBan { get; set; } = 5;
    public List<string> AllowlistIps { get; set; } = new() { "127.0.0.1", "::1" };
    public List<string> PermanentBanIps { get; set; } = new();
    public List<ProxyRoute> Routes { get; set; } = new()
    {
        new ProxyRoute("login", "0.0.0.0", 300, "127.0.0.1", 10300, 16384, 30),
        new ProxyRoute("agent", "0.0.0.0", 100, "127.0.0.1", 10100, 65536, 90)
    };
}

public sealed class IpGuard
{
    private sealed class IpState
    {
        public int ActiveConnections;
        public readonly Queue<long> ConnectTicks = new();
        public int Violations;
        public long BannedUntilTick;
    }

    private readonly ShieldConfig _cfg;
    private readonly HashSet<string> _allowlist;
    private readonly HashSet<string> _permBan;
    private readonly ConcurrentDictionary<string, IpState> _states = new();
    private int _totalActive;

    public IpGuard(ShieldConfig cfg)
    {
        _cfg = cfg;
        _allowlist = new HashSet<string>(cfg.AllowlistIps.Select(NormalizeIp), StringComparer.OrdinalIgnoreCase);
        _permBan = new HashSet<string>(cfg.PermanentBanIps.Select(NormalizeIp), StringComparer.OrdinalIgnoreCase);
    }

    public static string NormalizeIp(string raw)
    {
        if (IPAddress.TryParse(raw.Trim(), out var ip))
        {
            if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
            return ip.ToString();
        }
        return raw.Trim();
    }

    public static string NormalizeIp(IPAddress? ip)
    {
        if (ip == null) return "unknown";
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        return ip.ToString();
    }

    public bool TryAccept(string ip, out string reason)
    {
        reason = "";
        if (_permBan.Contains(ip)) { reason = "permanent-ban"; return false; }

        bool isAllowlisted = _allowlist.Contains(ip);
        var st = _states.GetOrAdd(ip, _ => new IpState());
        long now = Environment.TickCount64;

        lock (st)
        {
            if (!isAllowlisted && st.BannedUntilTick > now)
            {
                reason = "temp-banned";
                return false;
            }
            if (!isAllowlisted)
            {
                long cutoff = now - 60_000;
                while (st.ConnectTicks.Count > 0 && st.ConnectTicks.Peek() < cutoff) st.ConnectTicks.Dequeue();
                if (st.ConnectTicks.Count >= _cfg.MaxNewConnectionsPerMinutePerIp)
                {
                    RecordViolationLocked(st, now);
                    reason = "connect-rate-exceeded";
                    return false;
                }
                if (st.ActiveConnections >= _cfg.MaxConnectionsPerIp)
                {
                    RecordViolationLocked(st, now);
                    reason = "per-ip-conn-cap";
                    return false;
                }
            }
            int tot = Interlocked.Increment(ref _totalActive);
            if (tot > _cfg.MaxTotalConnections)
            {
                Interlocked.Decrement(ref _totalActive);
                reason = "global-conn-cap";
                return false;
            }
            st.ActiveConnections++;
            st.ConnectTicks.Enqueue(now);
            return true;
        }
    }

    public void Release(string ip)
    {
        Interlocked.Decrement(ref _totalActive);
        if (_states.TryGetValue(ip, out var st))
        {
            lock (st)
            {
                if (st.ActiveConnections > 0) st.ActiveConnections--;
            }
        }
    }

    public void RecordViolation(string ip)
    {
        if (_allowlist.Contains(ip)) return;
        var st = _states.GetOrAdd(ip, _ => new IpState());
        lock (st) { RecordViolationLocked(st, Environment.TickCount64); }
    }

    private void RecordViolationLocked(IpState st, long now)
    {
        st.Violations++;
        if (st.Violations >= _cfg.ViolationThresholdBeforeBan)
        {
            st.BannedUntilTick = now + (_cfg.AutoBanDurationSeconds * 1000L);
            st.Violations = 0;
        }
    }
}

public sealed class TcpShieldWorker : BackgroundService
{
    private readonly ShieldConfig _cfg;
    private readonly IpGuard _guard;
    private readonly ILogger<TcpShieldWorker> _log;

    public TcpShieldWorker(ShieldConfig cfg, IpGuard guard, ILogger<TcpShieldWorker> log)
    {
        _cfg = cfg;
        _guard = guard;
        _log = log;
    }

    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        var tasks = _cfg.Routes.Select(r => RunListenerAsync(r, stoppingToken)).ToList();
        await Task.WhenAll(tasks);
    }

    private async Task RunListenerAsync(ProxyRoute route, CancellationToken ct)
    {
        var ip = IPAddress.Parse(route.ListenIp);
        var listener = new TcpListener(ip, route.ListenPort);
        listener.Server.NoDelay = true;
        listener.Start(backlog: 128);
        _log.LogInformation("[{Route}] Listening on {ListenIp}:{ListenPort} -> {UpHost}:{UpPort} (max {Bps} B/s, {Pps} pkt/s)",
            route.Name, route.ListenIp, route.ListenPort, route.UpstreamHost, route.UpstreamPort, route.MaxBytesPerSec, route.MaxPacketsPerSec);

        try
        {
            while (!ct.IsCancellationRequested)
            {
                TcpClient client;
                try { client = await listener.AcceptTcpClientAsync(ct); }
                catch (OperationCanceledException) { break; }

                string remoteIp = IpGuard.NormalizeIp((client.Client.RemoteEndPoint as IPEndPoint)?.Address);
                if (!_guard.TryAccept(remoteIp, out string reason))
                {
                    _log.LogWarning("[{Route}] Blocked {Ip}: {Reason}", route.Name, remoteIp, reason);
                    try { client.Close(); } catch { }
                    continue;
                }

                _ = HandleConnectionAsync(route, client, remoteIp, ct);
            }
        }
        finally
        {
            try { listener.Stop(); } catch { }
        }
    }

    private async Task HandleConnectionAsync(ProxyRoute route, TcpClient client, string remoteIp, CancellationToken hostCt)
    {
        using var c = client;
        c.NoDelay = true;
        using var upstream = new TcpClient { NoDelay = true };
        using var connCts = CancellationTokenSource.CreateLinkedTokenSource(hostCt);

        try
        {
            using (var connectCts = CancellationTokenSource.CreateLinkedTokenSource(connCts.Token))
            {
                connectCts.CancelAfter(TimeSpan.FromSeconds(5));
                await upstream.ConnectAsync(route.UpstreamHost, route.UpstreamPort, connectCts.Token);
            }

            using var clientStream = c.GetStream();
            using var upStream = upstream.GetStream();

            var c2u = PumpClientToUpstreamAsync(route, remoteIp, clientStream, upStream, connCts.Token);
            var u2c = PumpUpstreamToClientAsync(upStream, clientStream, connCts.Token);

            await Task.WhenAny(c2u, u2c);
            connCts.Cancel();
            try { await Task.WhenAll(c2u, u2c); } catch { }
        }
        catch (Exception ex) when (ex is OperationCanceledException or IOException or SocketException)
        {
            // Normal close or timeout
        }
        finally
        {
            _guard.Release(remoteIp);
        }
    }

    private async Task PumpClientToUpstreamAsync(ProxyRoute route, string remoteIp, NetworkStream src, NetworkStream dst, CancellationToken ct)
    {
        var buf = new byte[8192];
        long windowStart = Environment.TickCount64;
        long bytesInWindow = 0;
        int packetsInWindow = 0;

        while (!ct.IsCancellationRequested)
        {
            int n;
            using (var readCts = CancellationTokenSource.CreateLinkedTokenSource(ct))
            {
                readCts.CancelAfter(TimeSpan.FromSeconds(_cfg.IdleTimeoutSeconds));
                n = await src.ReadAsync(buf, readCts.Token);
            }
            if (n <= 0) break;

            long now = Environment.TickCount64;
            if (now - windowStart >= 1000)
            {
                windowStart = now;
                bytesInWindow = 0;
                packetsInWindow = 0;
            }
            bytesInWindow += n;
            packetsInWindow++;

            if (bytesInWindow > route.MaxBytesPerSec || packetsInWindow > route.MaxPacketsPerSec)
            {
                _guard.RecordViolation(remoteIp);
                _log.LogWarning("[{Route}] Flood drop {Ip}: {Bytes} B/s, {Pkts} pkt/s", route.Name, remoteIp, bytesInWindow, packetsInWindow);
                break;
            }

            using (var writeCts = CancellationTokenSource.CreateLinkedTokenSource(ct))
            {
                writeCts.CancelAfter(TimeSpan.FromSeconds(_cfg.WriteTimeoutSeconds));
                await dst.WriteAsync(buf.AsMemory(0, n), writeCts.Token);
            }
        }
    }

    private async Task PumpUpstreamToClientAsync(NetworkStream src, NetworkStream dst, CancellationToken ct)
    {
        var buf = new byte[16384];
        while (!ct.IsCancellationRequested)
        {
            int n = await src.ReadAsync(buf, ct);
            if (n <= 0) break;
            using var writeCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            writeCts.CancelAfter(TimeSpan.FromSeconds(_cfg.WriteTimeoutSeconds));
            await dst.WriteAsync(buf.AsMemory(0, n), writeCts.Token);
        }
    }
}

public static class Program
{
    public static async Task Main(string[] args)
    {
        string cfgPath = Path.Combine(AppContext.BaseDirectory, "shield.json");
        for (int i = 0; i < args.Length - 1; i++)
        {
            if (args[i] == "--config") cfgPath = args[i + 1];
        }

        ShieldConfig cfg;
        if (File.Exists(cfgPath))
        {
            cfg = JsonSerializer.Deserialize<ShieldConfig>(await File.ReadAllTextAsync(cfgPath)) ?? new ShieldConfig();
        }
        else
        {
            cfg = new ShieldConfig();
            await File.WriteAllTextAsync(cfgPath, JsonSerializer.Serialize(cfg, new JsonSerializerOptions { WriteIndented = true }));
        }

        var builder = Host.CreateApplicationBuilder(args);
        builder.Services.AddWindowsService(o => o.ServiceName = "Nage9GameShield");
        builder.Services.AddSingleton(cfg);
        builder.Services.AddSingleton<IpGuard>();
        builder.Services.AddHostedService<TcpShieldWorker>();

        var app = builder.Build();
        await app.RunAsync();
    }
}
