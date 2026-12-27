using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace NageWeb;

public sealed class SHeroPromotionSyncService(Db db, ILogger<SHeroPromotionSyncService> log) : BackgroundService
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

        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(3));
        while (await timer.WaitForNextTickAsync(stoppingToken))
        {
            try
            {
                var res = await db.ProcessPendingSHeroPromotionsAsync(stoppingToken);
                if (res.Completed > 0 || res.Failed > 0 || res.Expired > 0)
                {
                    log.LogInformation(
                        "SHeroPromotionSync: completed={Completed}, failed={Failed}, expired={Expired}",
                        res.Completed, res.Failed, res.Expired);
                }
            }
            catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
            {
                break;
            }
            catch (Exception ex)
            {
                log.LogWarning("SHeroPromotionSync failed: {Type}: {Message}", ex.GetType().Name, ex.Message);
            }
        }
    }
}
