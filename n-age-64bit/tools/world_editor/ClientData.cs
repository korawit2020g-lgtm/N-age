using System.Buffers.Binary;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;

namespace NageWorldEditor;

internal sealed record Model(int Id, string Name)
{
    public override string ToString() => $"{Id} · {Name}";
}

/// <summary>Reads map and model tables from a client folder. Never writes there.</summary>
internal static class ClientData
{
    static readonly Dictionary<int, string> ThaiNames = new()
    {
        [5] = "มอนสเตอร์ n001", [6] = "บัคเลอร์", [7] = "โปรเฟสเซอร์", [10] = "ฮันนีมูน", [11] = "แคลลี่", [12] = "สไลเซอร์",
        [13] = "พนักงานร้านสะดวกซื้อ", [14] = "เจ้าของร้านอาวุธ", [15] = "พยาบาล", [22] = "ข้อมูลที่พัก", [30] = "ป้าร้านขายยา",
        [32] = "แองเจลิกา", [40] = "พนักงานธนาคาร", [41] = "ตำรวจ", [43] = "เจ้าของร้านเสื้อผ้า", [44] = "ร้านมอเตอร์ไซค์",
        [45] = "พ่อบ้าน", [48] = "เคน", [177] = "ผีฮาโลวีน", [211] = "หม้อบริจาค"
    };

    public static bool IsClient(string dir) =>
        File.Exists(Path.Combine(dir, "CharacterInfobyMap.tbl")) && File.Exists(Path.Combine(dir, "map", "borbon.MAP"));

    /// <summary>Models the client preloads in Borbon. Any other model crashes it.</summary>
    public static List<Model> LoadModels(string client)
    {
        byte[] d = File.ReadAllBytes(Path.Combine(client, "CharacterInfobyMap.tbl"));
        int columns = BinaryPrimitives.ReadInt32LittleEndian(d);
        var cells = new List<string>();
        for (int at = 8; at < d.Length; at += 1 + d[at])
            cells.Add(Encoding.Latin1.GetString(d.AsSpan(at + 1, d[at]).ToArray().Select(b => unchecked((byte)(b - 0x64))).ToArray()));
        // row 0 = header, row 1 = shared player models, row 2 = Borbon; the first two columns are name and count
        return cells.Skip(columns * 2 + 2).Take(columns - 2).Select(int.Parse).Where(v => v >= 0).Distinct().Order()
            .Select(v => new Model(v, ThaiNames.GetValueOrDefault(v, "โมเดล"))).ToList();
    }

    /// <summary>Top view of the terrain, 1 pixel per world unit. x goes right, z goes down.</summary>
    public static Bitmap RenderMap(string client)
    {
        byte[] t = File.ReadAllBytes(Path.Combine(client, "map", "borbon.MAP"));
        int w = BitConverter.ToUInt16(t, 0x80), h = BitConverter.ToUInt16(t, 0x82), size = (int)BitConverter.ToSingle(t, 0x84);
        if (t.Length != 0x134 + w * h * 192 || size is < 1 or > 64) throw new InvalidDataException("ไฟล์แผนที่ borbon.MAP ผิดรูปแบบ");
        byte[] b = File.ReadAllBytes(Path.Combine(client, "map", "borbon.bmp"));
        int pixels = BitConverter.ToInt32(b, 10), tw = BitConverter.ToInt32(b, 18), th = BitConverter.ToInt32(b, 22);
        if (BitConverter.ToUInt16(b, 28) != 24 || tw <= 0 || th <= 0) throw new InvalidDataException("ไฟล์ borbon.bmp ผิดรูปแบบ");
        int source = (tw * 3 + 3) & ~3;
        int width = w * size, height = h * size, stride = width * 4;
        byte[] o = new byte[stride * height];
        Parallel.For(0, h, gz =>
        {
            for (int gx = 0; gx < w; gx++)
            {
                int at = 0x134 + (gz * w + gx) * 144;
                float U(int k) => BitConverter.ToSingle(t, at + 24 * k + 16);
                float V(int k) => BitConverter.ToSingle(t, at + 24 * k + 20);
                for (int pz = 0; pz < size; pz++)
                    for (int px = 0; px < size; px++)
                    {
                        float fx = (px + .5f) / size, fz = (pz + .5f) / size;
                        // two triangles: (0,0)(0,1)(1,1) and (1,1)(1,0)(0,0)
                        var (i, j, k, p, q) = fz >= fx ? (0, 1, 2, fz, fx) : (5, 4, 3, fx, fz);
                        float u = U(i) + (U(j) - U(i)) * p + (U(k) - U(j)) * q, v = V(i) + (V(j) - V(i)) * p + (V(k) - V(j)) * q;
                        int tx = (((int)(u * tw) % tw) + tw) % tw, ty = th - 1 - (((int)(v * th) % th) + th) % th;
                        int s = pixels + ty * source + tx * 3, n = (gz * size + pz) * stride + (gx * size + px) * 4;
                        o[n] = b[s]; o[n + 1] = b[s + 1]; o[n + 2] = b[s + 2]; o[n + 3] = 255;
                    }
            }
        });
        var image = new Bitmap(width, height, PixelFormat.Format32bppPArgb);
        BitmapData data = image.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.WriteOnly, image.PixelFormat);
        for (int y = 0; y < height; y++) Marshal.Copy(o, y * stride, data.Scan0 + y * data.Stride, stride);
        image.UnlockBits(data);
        return image;
    }
}
