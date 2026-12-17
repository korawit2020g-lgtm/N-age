using System.Diagnostics;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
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
    public static HttpClient CreatePinnedHttpClient(
        string certificateSha256,
        TimeSpan timeout,
        bool checkRevocation = true)
    {
        var normalizedPin = LauncherConfig.NormalizeHex(certificateSha256);
        var handler = new HttpClientHandler
        {
            SslProtocols = SslProtocols.Tls12 | SslProtocols.Tls13,
            AllowAutoRedirect = false,
            CheckCertificateRevocationList = checkRevocation,
            ServerCertificateCustomValidationCallback = (_, cert, chain, sslErrors) =>
                ValidateServerCertificate(cert, chain, sslErrors, normalizedPin, DateTimeOffset.UtcNow)
        };
        return new HttpClient(handler, disposeHandler: true)
        {
            Timeout = timeout
        };
    }

    internal static bool ValidateServerCertificate(X509Certificate2? cert, SslPolicyErrors sslErrors, string normalizedPin) =>
        ValidateServerCertificate(cert, chain: null, sslErrors, normalizedPin, DateTimeOffset.UtcNow);

    internal static bool ValidateServerCertificate(
        X509Certificate2? cert,
        X509Chain? chain,
        SslPolicyErrors sslErrors,
        string normalizedPin,
        DateTimeOffset now)
    {
        if (cert is null) return false;
        if ((sslErrors & (SslPolicyErrors.RemoteCertificateNotAvailable | SslPolicyErrors.RemoteCertificateNameMismatch)) != 0)
        {
            return false;
        }
        if (now.UtcDateTime < cert.NotBefore.ToUniversalTime() ||
            now.UtcDateTime > cert.NotAfter.ToUniversalTime())
        {
            return false;
        }
        if (chain?.ChainStatus.Any(s => (s.Status & X509ChainStatusFlags.Revoked) != 0) == true)
        {
            return false;
        }

        if (!string.IsNullOrEmpty(normalizedPin))
        {
            if (normalizedPin.Length != 64) return false;
            byte[] expected;
            try
            {
                expected = Convert.FromHexString(normalizedPin);
            }
            catch (FormatException)
            {
                return false;
            }
            var actual = cert.GetCertHash(HashAlgorithmName.SHA256);
            if (!CryptographicOperations.FixedTimeEquals(actual, expected))
            {
                return false;
            }
            // Pin allows untrusted/self-signed chain errors, never name mismatch, expiration, or revocation.
            return sslErrors == SslPolicyErrors.None || sslErrors == SslPolicyErrors.RemoteCertificateChainErrors;
        }

        return sslErrors == SslPolicyErrors.None;
    }

    private static bool IsLoopbackUrl(string? raw) =>
        !string.IsNullOrWhiteSpace(raw) &&
        Uri.TryCreate(raw.Trim(), UriKind.Absolute, out var uri) &&
        uri.IsLoopback;

    public static async Task<ServerStatusSnapshot> CheckAsync(LauncherConfig config, CancellationToken ct = default)
    {
        var sw = Stopwatch.StartNew();
        bool anyRemote = (!string.IsNullOrWhiteSpace(config.WebUrl) && !IsLoopbackUrl(config.WebUrl)) ||
                         (!string.IsNullOrWhiteSpace(config.GatewayUrl) && !IsLoopbackUrl(config.GatewayUrl));
        using var http = CreatePinnedHttpClient(config.CertificateSha256, TimeSpan.FromSeconds(3), checkRevocation: anyRemote);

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
