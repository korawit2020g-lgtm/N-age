using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace NageWeb;
public static class PackedCodec
{
    public const int ItemBytes = 60;
    public static readonly Dictionary<string, (string column, int slots)> Areas = new()
    { ["inventory"] = ("iitem_",18), ["warehouse"] = ("titem_",12), ["equipment"] = ("eitem_",9), ["hand"] = ("hitem_",1) };
    public static readonly string[] BasicNames = ["Martial", "Dodge", "Brandish", "Tactics", "Trade", "Fortune", "Chakra", "Prana"];
    public static readonly string[] BasicTables = ["MartialInfo","DodgeInfo","BrandishInfo","TacticInfo","TradeInfo","FortuneInfo","ChakraInfo","PranaInfo"];
    public static ushort Word(byte[] data,int offset)=>BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(offset,2));
    public static uint Dword(byte[] data,int offset)=>BinaryPrimitives.ReadUInt32LittleEndian(data.AsSpan(offset,4));
    public static void Word(byte[] data,int offset,int value)=>BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(offset,2),checked((ushort)value));
    public static void Dword(byte[] data,int offset,uint value)=>BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset,4),value);
    public static byte[] Item(int id,int serial,int count,int max,int durability)
    {
        var b=new byte[ItemBytes];Word(b,0,id);Dword(b,2,checked((uint)serial));Word(b,8,durability);Word(b,56,count);Word(b,58,max);return b;
    }
    public static void Validate(Dictionary<string,byte[]> fields)
    {
        foreach(var (_,area) in Areas)if(!fields.TryGetValue(area.column,out var b)||b.Length!=area.slots*ItemBytes)throw new ApiError(409,"รูปแบบ binary ของไอเทมไม่ตรงกับเซิร์ฟเวอร์ชุดนี้");
        if(fields["cskill"].Length!=52||fields["pskill"].Length!=32)throw new ApiError(409,"ขนาดข้อมูลสกิลไม่ตรงกับชุดนี้");
    }
    public static string Hash(Dictionary<string,byte[]> fields)
    {
        using var stream=new MemoryStream();using(var w=new BinaryWriter(stream,Encoding.UTF8,true))foreach(var kv in fields.OrderBy(x=>x.Key,StringComparer.Ordinal)){w.Write(kv.Key);w.Write(kv.Value.Length);w.Write(kv.Value);}
        return Convert.ToHexString(SHA256.HashData(stream.ToArray()));
    }
    public static string Snapshot(Dictionary<string,byte[]> fields)=>JsonSerializer.Serialize(fields.ToDictionary(x=>x.Key,x=>Convert.ToBase64String(x.Value)));
    public static HashSet<uint> Serials(IEnumerable<byte[]> bins)
    {var ids=new HashSet<uint>();foreach(var b in bins)for(int i=0;i+60<=b.Length;i+=60)if(Word(b,i)!=0&&Dword(b,i+2)!=0)ids.Add(Dword(b,i+2));return ids;}
    public static Dictionary<string,byte[]> ReadSnapshot(string? json)
    {
        try
        {
            var map=json==null?null:JsonSerializer.Deserialize<Dictionary<string,string?>>(json);
            if(map==null||map.Any(x=>x.Value==null))throw new FormatException();
            return map.ToDictionary(x=>x.Key,x=>Convert.FromBase64String(x.Value!));
        }
        catch(Exception e) when(e is JsonException or FormatException or NotSupportedException or ArgumentException)
        { throw new ApiError(409,"ข้อมูลสำรองเสียหายหรือรูปแบบไม่ถูกต้อง จึงไม่คืนค่า"); }
    }
}
public sealed record InventoryChange(string Operation,string Area,int Slot,int ItemId,int Count,int? Durability,string? DestinationArea,int DestinationSlot,string EditToken,string Reason);
public sealed record InventoryDeleteItem(string Area,int Slot,int ExpectedItemId);
public sealed record InventoryDeleteRequest(List<InventoryDeleteItem> Items,string EditToken,string Reason);
public sealed record SkillChange(Dictionary<string,string> BasicExp,Dictionary<string,int> Points,int? AvailablePoints,string EditToken,string Reason);
public sealed record PackedRestore(string BackupId,string EditToken,string Reason);
