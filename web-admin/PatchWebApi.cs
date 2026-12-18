using System.Text.RegularExpressions;

namespace NageWeb;

public sealed record PatchStorage(string PatchesDirectory)
{
    public string ManifestPath => Path.Combine(PatchesDirectory, "manifest.json");
    public string ManifestSigPath => Path.Combine(PatchesDirectory, "manifest.sig");
    public string FilesDirectory => Path.Combine(PatchesDirectory, "files");
}

public static class PatchWebApi
{
    private static readonly Regex SafeSegment = new(@"\A[A-Za-z0-9ก-๛ _.\-\(\)\[\]]{1,120}\z", RegexOptions.Compiled);

    public static void Map(WebApplication app)
    {
        var storage = app.Services.GetRequiredService<PatchStorage>();

        app.MapGet("/patch/manifest.json", async (HttpContext c) =>
        {
            c.Response.Headers.CacheControl = "no-store, no-cache";
            if (IsReparsePoint(storage.PatchesDirectory) || IsReparsePoint(storage.ManifestPath))
                return Results.BadRequest(new { error = "เส้นทางไฟล์แพตช์ไม่ถูกต้อง" });
            if (!File.Exists(storage.ManifestPath))
            {
                return Results.Ok(new { version = "0", files = Array.Empty<object>() });
            }
            c.Response.ContentType = "application/json; charset=utf-8";
            await c.Response.SendFileAsync(storage.ManifestPath);
            return Results.Empty;
        }).RequireRateLimiting("patch");

        app.MapGet("/patch/manifest.sig", async (HttpContext c) =>
        {
            c.Response.Headers.CacheControl = "no-store, no-cache";
            if (IsReparsePoint(storage.PatchesDirectory) || IsReparsePoint(storage.ManifestSigPath))
                return Results.BadRequest(new { error = "เส้นทางไฟล์ลายเซ็นแพตช์ไม่ถูกต้อง" });
            if (!File.Exists(storage.ManifestSigPath))
                return Results.NotFound(new { error = "ไม่พบไฟล์ลายเซ็นแพตช์" });
            c.Response.ContentType = "text/plain; charset=utf-8";
            await c.Response.SendFileAsync(storage.ManifestSigPath);
            return Results.Empty;
        }).RequireRateLimiting("patch");

        app.MapGet("/patch/files/{**relPath}", (string relPath, HttpContext c) =>
        {
            var fullPath = TryResolveSafeFile(storage.FilesDirectory, relPath);
            if (fullPath is null) return Results.BadRequest(new { error = "เส้นทางไฟล์แพตช์ไม่ถูกต้อง" });
            if (!File.Exists(fullPath)) return Results.NotFound(new { error = "ไม่พบไฟล์แพตช์" });
            c.Response.Headers.CacheControl = "no-cache";
            return Results.File(fullPath, "application/octet-stream", enableRangeProcessing: true);
        }).RequireRateLimiting("patch_dl");
    }

    static bool IsReparsePoint(string path)
    {
        try
        {
            if (!File.Exists(path) && !Directory.Exists(path)) return false;
            return (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0;
        }
        catch
        {
            return true;
        }
    }

    public static string? TryResolveSafeFile(string filesRoot, string? relPath)
    {
        if (string.IsNullOrWhiteSpace(relPath)) return null;
        var norm = relPath.Replace('\\', '/').Trim();
        if (norm.StartsWith('/') || norm.Contains(':') || norm.Contains("..")) return null;

        var parts = norm.Split('/', StringSplitOptions.RemoveEmptyEntries);
        if (parts.Length == 0 || parts.Length > 10) return null;

        foreach (var seg in parts)
        {
            if (seg is "." or ".." || seg.StartsWith('.') || !SafeSegment.IsMatch(seg))
                return null;
        }

        var rootDir = Path.GetFullPath(filesRoot).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        if (IsReparsePoint(rootDir)) return null;

        var rootFull = rootDir + Path.DirectorySeparatorChar;
        var combined = Path.GetFullPath(Path.Combine(rootDir, Path.Combine(parts)));
        if (!combined.StartsWith(rootFull, StringComparison.OrdinalIgnoreCase)) return null;

        var cur = rootDir;
        foreach (var seg in parts)
        {
            cur = Path.Combine(cur, seg);
            if (IsReparsePoint(cur)) return null;
        }
        return combined;
    }
}
