using System.Runtime.CompilerServices;

[assembly:InternalsVisibleTo("Gateway.Tests")]

namespace NageOfflineShop.Gateway;

public sealed record GatewaySessionStatus(
    string SessionId,string State,bool ShopActive,bool Prototype,bool EnginePlaytested,
    DateTimeOffset CreatedUtc,DateTimeOffset? DetachedUtc,DateTimeOffset? ClosedUtc,string? CloseReason,
    long BytesClientToServer,long BytesServerToClient,long ServerFrames,string? LastServerOpcode);

// Only hashes and bounded, immutable diagnostics survive a session. No socket,
// bearer token, native packet, account name or exception text is retained.
//
// Eviction is not trivially flushable from outside: ordinary (never detached)
// tombstones are capped per client address, and the global cap evicts
// ordinary tombstones before those of sessions that reached the retained
// (detached) state, which requires an actual native shop success ACK.
internal sealed class ClosedSessionHistory(TimeProvider clock)
{
    internal const int Capacity=1000;
    internal const int PerOwnerCapacity=32;
    internal const int PerOwnerRetainedCapacity=16;
    internal static readonly TimeSpan Retention=TimeSpan.FromMinutes(15);
    sealed class Entry(GatewaySessionStatus status,DateTimeOffset expires,string owner,bool retained)
    {
        public GatewaySessionStatus Status=status;
        public DateTimeOffset Expires=expires;
        public string Owner=owner;
        public bool Retained=retained;
        public LinkedListNode<string>? Global,ByOwner;
    }
    readonly object gate=new();
    readonly Dictionary<string,Entry> entries=new(StringComparer.Ordinal);
    readonly LinkedList<string> ordinary=new(),retained=new();
    readonly Dictionary<string,LinkedList<string>> owners=new(StringComparer.Ordinal);
    readonly Dictionary<string,LinkedList<string>> retainedOwners=new(StringComparer.Ordinal);
    internal int Count {get{lock(gate){Trim();return entries.Count;}}}
    internal void Remember(string tokenHash,GatewaySessionStatus status,string owner="")
    {
        lock(gate)
        {
            if(entries.ContainsKey(tokenHash))Remove(tokenHash);
            bool important=status.DetachedUtc!=null;
            var entry=new Entry(status,clock.GetUtcNow()+Retention,owner,important);
            entry.Global=(important?retained:ordinary).AddLast(tokenHash);
            var ownerMap=important?retainedOwners:owners;
            int ownerCap=important?PerOwnerRetainedCapacity:PerOwnerCapacity;
            if(!ownerMap.TryGetValue(owner,out var own))ownerMap[owner]=own=new LinkedList<string>();
            while(own.Count>=ownerCap)Remove(own.First!.Value);
            // Remove may drop an empty owner list; re-resolve before adding.
            if(!ownerMap.TryGetValue(owner,out own))ownerMap[owner]=own=new LinkedList<string>();
            entry.ByOwner=own.AddLast(tokenHash);
            entries.Add(tokenHash,entry);
            Trim();
        }
    }
    internal GatewaySessionStatus? Find(string tokenHash)
    {
        lock(gate)
        {
            if(!entries.TryGetValue(tokenHash,out var entry))return null;
            if(entry.Expires<=clock.GetUtcNow()){Remove(tokenHash);return null;}
            return entry.Status;
        }
    }
    void Remove(string hash)
    {
        if(!entries.Remove(hash,out var entry))return;
        if(entry.Global!=null)(entry.Retained?retained:ordinary).Remove(entry.Global);
        var ownerMap=entry.Retained?retainedOwners:owners;
        if(entry.ByOwner!=null&&ownerMap.TryGetValue(entry.Owner,out var own))
        {
            own.Remove(entry.ByOwner);
            if(own.Count==0)ownerMap.Remove(entry.Owner);
        }
    }
    void Trim()
    {
        var now=clock.GetUtcNow();
        while(ordinary.First is{} first&&entries[first.Value].Expires<=now)Remove(first.Value);
        while(retained.First is{} first&&entries[first.Value].Expires<=now)Remove(first.Value);
        while(entries.Count>Capacity)Remove((ordinary.First??retained.First)!.Value);
    }
}
