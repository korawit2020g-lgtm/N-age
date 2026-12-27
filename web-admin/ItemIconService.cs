using System.Collections.Concurrent;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using Microsoft.Extensions.Caching.Memory;

namespace NageWeb;

public sealed class ItemIconService : IDisposable
{
    const int MaxSheetEntries = 64;
    private readonly string _sheetsDir;
    private readonly MemoryCache _hitCache = new(new MemoryCacheOptions { SizeLimit = 512 });
    private readonly MemoryCache _missCache = new(new MemoryCacheOptions { SizeLimit = 256 });
    private readonly ConcurrentDictionary<string, byte[]> _sheetBytes = new(StringComparer.OrdinalIgnoreCase);
    private readonly ConcurrentDictionary<int, Lazy<Task<byte[]?>>> _inFlight = new();
    private readonly SemaphoreSlim _workGate = new(4, 4);

    // Verified real icons for <extra> gift/lucky bag items from item01/item04
    // NOTE: 41001..41018 are 3D bike mesh items (NOT sellable keys); sell/grant keys 41501..41518 instead!
    private static readonly Dictionary<int, (string Sheet, int Row, int Col)> ExtraOverrides = new()
    {
        [43501] = ("item04", 8, 8), // Lucky Bag
        [43502] = ("item01", 8, 1), // RedSocks / Gift Box
    };

    public ItemIconService(string sheetsDir)
    {
        _sheetsDir = sheetsDir;
    }

    public Task<byte[]?> GetIconPngAsync(int itemId, Db db)
    {
        if (itemId is < 1 or > 65535) return Task.FromResult<byte[]?>(null);
        if (_hitCache.TryGetValue(itemId, out byte[]? hit)) return Task.FromResult<byte[]?>(hit);
        if (_missCache.TryGetValue(itemId, out bool _)) return Task.FromResult<byte[]?>(null);

        var lazy = _inFlight.GetOrAdd(itemId, id => new Lazy<Task<byte[]?>>(() => LoadIconPngInternalAsync(id, db), LazyThreadSafetyMode.ExecutionAndPublication));
        return AwaitAndCleanupAsync(itemId, lazy);
    }

    private async Task<byte[]?> AwaitAndCleanupAsync(int itemId, Lazy<Task<byte[]?>> lazy)
    {
        try
        {
            return await lazy.Value;
        }
        finally
        {
            _inFlight.TryRemove(new KeyValuePair<int, Lazy<Task<byte[]?>>>(itemId, lazy));
        }
    }

    private async Task<byte[]?> LoadIconPngInternalAsync(int itemId, Db db)
    {
        if (_hitCache.TryGetValue(itemId, out byte[]? hit)) return hit;
        if (_missCache.TryGetValue(itemId, out bool _)) return null;

        await _workGate.WaitAsync();
        try
        {
            if (_hitCache.TryGetValue(itemId, out hit)) return hit;
            if (_missCache.TryGetValue(itemId, out bool _)) return null;

            string? sheet = null;
            int row = 0, col = 0;

            if (ExtraOverrides.TryGetValue(itemId, out var ov))
            {
                sheet = ov.Sheet;
                row = ov.Row;
                col = ov.Col;
            }
            else
            {
                var info = await db.GetItemIconCoords(itemId);
                if (info != null)
                {
                    sheet = info.Value.Sheet;
                    row = info.Value.Row;
                    col = info.Value.Col;
                }
            }

            byte[]? png = null;
            if (!string.IsNullOrWhiteSpace(sheet) && row is >= 1 and <= 8 && col is >= 1 and <= 8)
            {
                png = CropTileToPng(sheet.Trim().ToLowerInvariant(), row, col);
            }

            if (png != null)
            {
                _hitCache.Set(itemId, png, new MemoryCacheEntryOptions
                {
                    Size = 1,
                    SlidingExpiration = TimeSpan.FromMinutes(30)
                });
            }
            else
            {
                _missCache.Set(itemId, true, new MemoryCacheEntryOptions
                {
                    Size = 1,
                    AbsoluteExpirationRelativeToNow = TimeSpan.FromMinutes(2)
                });
            }
            return png;
        }
        finally
        {
            _workGate.Release();
        }
    }

    private byte[]? CropTileToPng(string sheetName, int row1Based, int col1Based)
    {
        if (!sheetName.StartsWith("item", StringComparison.OrdinalIgnoreCase) || sheetName.Length > 12) return null;
        foreach (char ch in sheetName)
            if (!char.IsLetterOrDigit(ch)) return null;

        if (!_sheetBytes.TryGetValue(sheetName, out var sheetRaw))
        {
            var path = Path.Combine(_sheetsDir, sheetName + ".png");
            if (!File.Exists(path)) return null;
            sheetRaw = File.ReadAllBytes(path);
            if (_sheetBytes.Count < MaxSheetEntries) _sheetBytes.TryAdd(sheetName, sheetRaw);
        }

        using var srcStream = new MemoryStream(sheetRaw, writable: false);
        using var srcBmp = new Bitmap(srcStream);
        int tileW = srcBmp.Width / 8;
        int tileH = srcBmp.Height / 8;
        int srcX = (col1Based - 1) * tileW;
        int srcY = (row1Based - 1) * tileH;
        if (srcX < 0 || srcY < 0 || srcX + tileW > srcBmp.Width || srcY + tileH > srcBmp.Height) return null;

        // Crisp 2x pixel-art upscale (64x64) so icons stay sharp on HiDPI displays
        using var dstBmp = new Bitmap(64, 64, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(dstBmp))
        {
            g.Clear(Color.Transparent);
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.DrawImage(srcBmp, new Rectangle(0, 0, 64, 64), new Rectangle(srcX, srcY, tileW, tileH), GraphicsUnit.Pixel);
        }

        using var outMs = new MemoryStream();
        dstBmp.Save(outMs, ImageFormat.Png);
        return outMs.ToArray();
    }

    public void Dispose()
    {
        _hitCache.Dispose();
        _missCache.Dispose();
        _workGate.Dispose();
    }
}
