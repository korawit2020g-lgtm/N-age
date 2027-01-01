using System.Globalization;
using System.Text;

namespace NageWorldEditor;

internal sealed class Spawn
{
    public bool Monster;
    public int Map = 1, Model, Hp = 57, Dir, Count = 1;
    public string Name = "";
    public double X, Z, Radius, Speed = 2;
    public Spawn Clone() => (Spawn)MemberwiseClone();
}

/// <summary>dist/data/world_spawns.tsv. Same rules as ParseSpawnTable in src/spawn_world.cpp.</summary>
internal static class SpawnTable
{
    const string Header = "kind\tmap\tmodel\tname\thp\tx\tz\tdir\tcount\tradius\tspeed";
    static readonly CultureInfo Inv = CultureInfo.InvariantCulture;
    static readonly Encoding Thai = Encoding.GetEncoding(874, EncoderFallback.ExceptionFallback, DecoderFallback.ExceptionFallback);

    public static List<Spawn> Parse(string text)
    {
        var rows = new List<Spawn>();
        bool header = false;
        int number = 0;
        foreach (string raw in text.TrimStart('\uFEFF').Split('\n'))
        {
            number++;
            string line = raw.TrimEnd('\r');
            if (line.Length == 0 || line[0] == '#') continue;
            if (!header)
            {
                if (line != Header) throw new InvalidDataException("ไฟล์นี้ไม่มีหัวตารางที่ถูกต้อง");
                header = true;
                continue;
            }
            string[] f = line.Split('\t');
            try
            {
                if (f.Length != 11 || f[0] is not ("npc" or "monster")) throw new FormatException();
                rows.Add(new Spawn
                {
                    Monster = f[0] == "monster", Map = int.Parse(f[1], Inv), Model = int.Parse(f[2], Inv), Name = f[3],
                    Hp = int.Parse(f[4], Inv), X = double.Parse(f[5], Inv), Z = double.Parse(f[6], Inv), Dir = int.Parse(f[7], Inv),
                    Count = int.Parse(f[8], Inv), Radius = double.Parse(f[9], Inv), Speed = double.Parse(f[10], Inv)
                });
            }
            catch (Exception e) when (e is FormatException or OverflowException)
            {
                throw new InvalidDataException($"อ่านบรรทัดที่ {number} ไม่ได้");
            }
        }
        if (!header) throw new InvalidDataException("ไฟล์ว่าง");
        return rows;
    }

    public static string? NameError(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Any(char.IsControl)) return "ต้องมีชื่อ";
        try { return Thai.GetByteCount(name) > 16 ? "ชื่อยาวเกิน 16 ตัว" : null; }
        catch (EncoderFallbackException) { return "ชื่อใช้ได้เฉพาะไทย อังกฤษ และตัวเลข"; }
    }

    /// <returns>Index of the first bad row and what is wrong with it, or null.</returns>
    public static (int Row, string Error)? Check(IReadOnlyList<Spawn> rows, IReadOnlySet<int> models)
    {
        for (int i = 0; i < rows.Count; i++)
        {
            Spawn s = rows[i];
            string? e = NameError(s.Name)
                ?? (s.Map != 1 || !models.Contains(s.Model) ? $"แมพนี้ไม่มีโมเดลหมายเลข {s.Model} (เกมจะเด้ง)" : null)
                ?? (s.Hp is < 1 or > 2_000_000_000 ? "HP ไม่ถูกต้อง" : null)
                ?? (s.X is >= 0 and <= 3276 && s.Z is >= 0 and <= 3276 ? null : "พิกัดอยู่นอกแมพ")
                ?? (s.Dir is < 0 or > 31 ? "ทิศต้องอยู่ระหว่าง 0-31" : null)
                ?? (s.Count is < 1 or > 50 ? "จำนวนต้องอยู่ระหว่าง 1-50" : null)
                ?? (s.Radius is >= 0 and <= 50 ? null : "รัศมีต้องอยู่ระหว่าง 0-50")
                ?? (s.Speed is >= 0.1 and <= 20 ? null : "ความเร็วต้องอยู่ระหว่าง 0.1-20");
            if (e != null) return (i, e);
        }
        return rows.Sum(s => s.Count) > 5000 ? (-1, "รวมทั้งแมพได้ไม่เกิน 5000 ตัว") : null;
    }

    public static string Format(IEnumerable<Spawn> rows)
    {
        var b = new StringBuilder(Header).Append('\n');
        foreach (Spawn s in rows)
            b.AppendJoin('\t', s.Monster ? "monster" : "npc", s.Map, s.Model, s.Name.Trim(), s.Hp, N(s.X), N(s.Z), s.Dir, s.Count,
                N(s.Radius), N(s.Speed)).Append('\n');
        return b.ToString();
        static string N(double v) => Math.Round(v, 2).ToString("0.##", Inv);
    }

    /// <summary>Backs up the old file, then swaps the new one in so the server never sees half a file.</summary>
    public static void Save(string path, string text)
    {
        string dir = Path.GetDirectoryName(path)!;
        Directory.CreateDirectory(dir);
        string temp = path + ".tmp";
        File.WriteAllText(temp, text, new UTF8Encoding(false));
        if (File.Exists(path))
        {
            string backups = Path.Combine(dir, "backups");
            Directory.CreateDirectory(backups);
            File.Copy(path, Path.Combine(backups, "world_spawns-" + DateTime.Now.ToString("yyyyMMdd-HHmmss-fff", Inv) + ".tsv"));
        }
        File.Move(temp, path, true);
    }
}
