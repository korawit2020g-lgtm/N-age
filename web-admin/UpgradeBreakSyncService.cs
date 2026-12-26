using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace NageWeb;

public sealed class UpgradeBreakSyncService(Db db, ILogger<UpgradeBreakSyncService> log) : BackgroundService
{
    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        try
        {
            await Task.Delay(TimeSpan.FromSeconds(3), stoppingToken);
        }
        catch (OperationCanceledException)
        {
            return;
        }

        await RunSyncOnceAsync(force: true, stoppingToken);

        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(30));
        while (await timer.WaitForNextTickAsync(stoppingToken))
        {
            await RunSyncOnceAsync(force: false, stoppingToken);
        }
    }

    async Task RunSyncOnceAsync(bool force, CancellationToken ct)
    {
        try
        {
            var res = await db.SyncUpgradeBreaksAsync(force, ct);
            if (res.InsertedCount > 0 || res.ExpiredCount > 0)
            {
                log.LogInformation(
                    "UpgradeBreakSync: tables={Tables}, inserted={Inserted}, expired={Expired}",
                    res.SyncedTables, res.InsertedCount, res.ExpiredCount);
            }
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
        }
        catch (Exception ex)
        {
            log.LogWarning("UpgradeBreakSync failed: {Type}: {Message}", ex.GetType().Name, ex.Message);
        }
    }
}
