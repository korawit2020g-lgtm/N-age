using System.Collections.Concurrent;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace NageGmTool;

static class ItemTranslations
{
    static readonly Dictionary<string,string> Names;
    static readonly Dictionary<int,string> Items;
    static ItemTranslations()
    {
        using var stream=typeof(ItemTranslations).Assembly.GetManifestResourceStream("NageGmTool.ThaiItems.json")??throw new InvalidOperationException("ไม่พบชุดชื่อไอเทมภาษาไทย");
        using var data=JsonDocument.Parse(stream);
        Names=data.RootElement.GetProperty("names").EnumerateObject().ToDictionary(x=>x.Name,x=>x.Value.GetString()!,StringComparer.Ordinal);
        Items=data.RootElement.GetProperty("items").EnumerateObject().ToDictionary(x=>int.Parse(x.Name),x=>x.Value.GetString()!);
    }
    public static int Count=>Items.Count;
    public static string Translate(string original)=>Names.GetValueOrDefault(original,original.Contains("??",StringComparison.Ordinal)?"ชื่อไอเทมเดิมอ่านไม่ได้":original);
    public static int[] SearchIds(string query)=>Items.Where(x=>x.Value.Contains(query.Trim(),StringComparison.OrdinalIgnoreCase)).Select(x=>x.Key).Order().Take(100).ToArray();
    public static async Task<JsonArray> Search(ApiClient api,string query)
    {
        if(!Regex.IsMatch(query,@"[\u0E00-\u0E7F]"))return (await api.Send("/api/admin/items?q="+Uri.EscapeDataString(query))).AsArray();
        var ids=SearchIds(query);var found=new ConcurrentDictionary<int,JsonNode>();
        if(ids.Length==0)return [];
        try
        {
            // One parameterized query (both SQL Direct and HTTPS 2.2.1+); falls back on 404 for older servers.
            var rows=(await api.Send("/api/admin/items/batch?ids="+string.Join(',',ids))).AsArray();
            var wanted=ids.ToHashSet();
            foreach(var row in rows)if(row?["ItemID"]?.GetValue<int>() is int rid&&wanted.Contains(rid))found.TryAdd(rid,row.DeepClone());
            return new JsonArray(found.OrderBy(x=>x.Key).Select(x=>x.Value).ToArray());
        }
        catch(ApiException e) when(!api.IsDirectSql&&e.Status==404)
        {
            await Parallel.ForEachAsync(ids,new ParallelOptions{MaxDegreeOfParallelism=3},async(id,_)=>
            {
                var result=(await api.Send("/api/admin/items?q="+id)).AsArray();
                foreach(var row in result)if(row?["ItemID"]?.GetValue<int>()==id)found.TryAdd(id,row.DeepClone());
            });
            return new JsonArray(found.OrderBy(x=>x.Key).Select(x=>x.Value).ToArray());
        }
    }
}
