using System.Runtime.CompilerServices;

[assembly:InternalsVisibleTo("Gateway.Tests")]

namespace NageOfflineShop.Gateway;

public sealed record GatewaySessionStatus(
    string SessionId,string State,bool ShopActive,bool Prototype,bool EnginePlaytested,
    DateTimeOffset CreatedUtc,DateTimeOffset? DetachedUtc,DateTimeOffset? ClosedUtc,string? CloseReason,
    long BytesClientToServer,long BytesServerToClient,long ServerFrames,string? LastServerOpcode);

// Only hashes and bounded, immutable diagnostics survive a session. No socket,
// bearer token, native packet, account name or exception text is retained.
internal sealed class ClosedSessionHistory(TimeProvider clock)
{
    internal const int Capacity=1000;
    internal static readonly TimeSpan Retention=TimeSpan.FromMinutes(15);
    readonly object gate=new();
    readonly Dictionary<string,(GatewaySessionStatus status,DateTimeOffset expires)> entries=new(StringComparer.Ordinal);
    readonly Queue<string> oldest=new();
    internal int Count {get{lock(gate){Trim();return entries.Count;}}}
    internal void Remember(string tokenHash,GatewaySessionStatus status)
    {
        lock(gate)
        {
            entries.Add(tokenHash,(status,clock.GetUtcNow()+Retention));oldest.Enqueue(tokenHash);Trim();
        }
    }
    internal GatewaySessionStatus? Find(string tokenHash)
    {
        lock(gate){Trim();return entries.TryGetValue(tokenHash,out var entry)?entry.status:null;}
    }
    void Trim()
    {
        var now=clock.GetUtcNow();
        while(oldest.TryPeek(out string? hash)&&
            (entries.Count>Capacity||entries[hash].expires<=now))
        {oldest.Dequeue();entries.Remove(hash);}
    }
}
