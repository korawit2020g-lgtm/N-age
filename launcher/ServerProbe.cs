using System.Diagnostics;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

namespace Nage9Launcher;

internal sealed record ServerStatusSnapshot(
    bool GameLoginOnline,
    bool GameAgentOnline,
    bool WebOnline,
    bool GatewayOnline,
    int LatencyMs,
    DateTime CheckedAtLocal)
{
    public bool GameOnline => GameLoginOnline && GameAgentOnline;
}

internal static class ServerProbe
{
    public static HttpClient CreatePinnedHttpClient(string certificateSha256, TimeSpan timeout)
    {
        var normalizedPin = LauncherConfig.NormalizeHex(certificateSha256);
        var handler = new HttpClientHandler
        {
            ServerCertificateCustomValidationCallback = (_, cert, _, sslErrors) =>
                ValidateServerCertificate(cert, sslErrors, normalizedPin)
        };
        return new HttpClient(handler, disposeHandler: true)
        {
            Timeout = timeout
        };
    }

    internal static bool ValidateServerCertificate(X509Certificate2? cert, SslPolicyErrors sslErrors, string normalizedPin)
    {
        if (cert is null) return false;
        if (!string.IsNullOrEmpty(normalizedPin))
        {
            var actual = Convert.ToHexString(cert.GetCertHash(HashAlgorithmName.SHA256)).ToLowerInvariant();
            return CryptographicOperations.FixedTimeEquals(
                System.Text.Encoding.ASCII.GetBytes(actual),
                System.Text.Encoding.ASCII.GetBytes(normalizedPin));
        }
        return sslErrors == SslPolicyErrors.None;
    }

    public static async Task<ServerStatusSnapshot> CheckAsync(LauncherConfig config, CancellationToken ct = default)
    {
        var sw = Stopwatch.StartNew();
        using var http = CreatePinnedHttpClient(config.CertificateSha256, TimeSpan.FromSeconds(3));

        var loginTask = ProbeTcpAsync(config.ServerHost, config.GameLoginPort, TimeSpan.FromMilliseconds(2500), ct);
        var agentTask = ProbeTcpAsync(config.ServerHost, config.GameAgentPort, TimeSpan.FromMilliseconds(2500), ct);
        var webTask = ProbeHttpsHealthAsync(http, config.WebUrl, ct);
        var gwTask = ProbeHttpsHealthAsync(http, config.GatewayUrl, ct);

        await Task.WhenAll(loginTask, agentTask, webTask, gwTask).ConfigureAwait(false);
        sw.Stop();

        return new ServerStatusSnapshot(
            GameLoginOnline: loginTask.Result,
            GameAgentOnline: agentTask.Result,
            WebOnline: webTask.Result,
            GatewayOnline: gwTask.Result,
            LatencyMs: (int)sw.ElapsedMilliseconds,
            CheckedAtLocal: DateTime.Now);
    }

    private static async Task<bool> ProbeTcpAsync(string host, int port, TimeSpan timeout, CancellationToken ct)
    {
        try
        {
            using var client = new TcpClient();
            using var cts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            cts.CancelAfter(timeout);
            await client.ConnectAsync(host, port, cts.Token).ConfigureAwait(false);
            return client.Connected;
        }
        catch
        {
            return false;
        }
    }

    private static async Task<bool> ProbeHttpsHealthAsync(HttpClient http, string baseUrl, CancellationToken ct)
    {
        if (string.IsNullOrWhiteSpace(baseUrl)) return false;
        try
        {
            var url = baseUrl.TrimEnd('/') + "/health";
            using var resp = await http.GetAsync(url, ct).ConfigureAwait(false);
            return resp.IsSuccessStatusCode;
        }
        catch
        {
            return false;
        }
    }
}
