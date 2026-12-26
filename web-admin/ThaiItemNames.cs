using System.Text.Json;

namespace NageWeb;

public static class ThaiItemNames
{
    static readonly IReadOnlyDictionary<int, string> Items;
    static readonly IReadOnlyDictionary<string, string> Names;

    static ThaiItemNames()
    {
        using var stream = typeof(ThaiItemNames).Assembly.GetManifestResourceStream("NageWeb.ThaiItems.json")
            ?? throw new InvalidOperationException("Embedded resource NageWeb.ThaiItems.json not found.");
        using var doc = JsonDocument.Parse(stream);
        var root = doc.RootElement;

        var itemsMap = new Dictionary<int, string>();
        if (root.TryGetProperty("items", out var itemsEl) && itemsEl.ValueKind == JsonValueKind.Object)
        {
            foreach (var p in itemsEl.EnumerateObject())
            {
                if (int.TryParse(p.Name, out int id) && p.Value.ValueKind == JsonValueKind.String)
                {
                    var v = p.Value.GetString();
                    if (!string.IsNullOrWhiteSpace(v)) itemsMap[id] = v.Trim();
                }
            }
        }

        var namesMap = new Dictionary<string, string>(StringComparer.Ordinal);
        if (root.TryGetProperty("names", out var namesEl) && namesEl.ValueKind == JsonValueKind.Object)
        {
            foreach (var p in namesEl.EnumerateObject())
            {
                if (p.Value.ValueKind == JsonValueKind.String)
                {
                    var v = p.Value.GetString();
                    if (!string.IsNullOrWhiteSpace(v)) namesMap[p.Name] = v.Trim();
                }
            }
        }

        Items = itemsMap;
        Names = namesMap;
    }

    public static int Count => Items.Count;

    public static string Resolve(int itemId, string? fallback = null)
    {
        if (Items.TryGetValue(itemId, out var th) && !string.IsNullOrWhiteSpace(th))
            return th;
        if (!string.IsNullOrWhiteSpace(fallback))
        {
            var trimmed = fallback.Trim();
            if (Names.TryGetValue(trimmed, out var byName) && !string.IsNullOrWhiteSpace(byName))
                return byName;
            if (!trimmed.Contains("??", StringComparison.Ordinal))
                return trimmed;
        }
        return $"ไอเทม #{itemId}";
    }

    public static int[] SearchIds(string query, int limit = 200)
    {
        var q = (query ?? "").Trim();
        if (q.Length == 0) return [];
        return Items
            .Where(kv => kv.Value.Contains(q, StringComparison.OrdinalIgnoreCase))
            .Select(kv => kv.Key)
            .OrderBy(id => id)
            .Take(Math.Clamp(limit, 1, 500))
            .ToArray();
    }
}
