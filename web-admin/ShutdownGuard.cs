using System.Collections.Concurrent;

namespace NageWeb;

// A slow patch download used to hold the web server open for the full 30 second host shutdown limit.
// WindowsServiceLifetime.StopAsync then threw OperationCanceledException and the process crashed.
// End the slow requests early enough for the host to stop normally.
public static class ShutdownGuard
{
    public static readonly TimeSpan ReadGrace = TimeSpan.FromSeconds(4);
    public static readonly TimeSpan WriteGrace = TimeSpan.FromSeconds(15);

    public static void Use(WebApplication app, TimeSpan readGrace, TimeSpan writeGrace)
    {
        var active = new ConcurrentDictionary<HttpContext, bool>();
        app.Use(async (c, next) =>
        {
            active[c] = HttpMethods.IsGet(c.Request.Method) || HttpMethods.IsHead(c.Request.Method);
            try { await next(); }
            finally { active.TryRemove(c, out _); }
        });
        app.Lifetime.ApplicationStopping.Register(() =>
        {
            _ = AbortAfter(readGrace, readsOnly: true);
            // Requests that change data (top-up, shop, admin edits) get longer to finish.
            _ = AbortAfter(writeGrace, readsOnly: false);
        });

        async Task AbortAfter(TimeSpan delay, bool readsOnly)
        {
            await Task.Delay(delay);
            foreach (var (c, isRead) in active)
            {
                if (readsOnly && !isRead) continue;
                try { c.Abort(); } catch { }
            }
        }
    }

    public static async Task RunAsync(WebApplication app)
    {
        // Read before running: the services are already disposed when RunAsync throws.
        var stopping = app.Lifetime.ApplicationStopping;
        try { await app.RunAsync(); }
        catch (OperationCanceledException) when (stopping.IsCancellationRequested)
        {
            // Shutdown limit reached: exit normally instead of crashing and leaving a process that locks the exe.
        }
    }
}
