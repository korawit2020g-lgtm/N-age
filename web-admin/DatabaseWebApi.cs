namespace NageWeb;

public static class DatabaseWebApi
{
    public static void Map(WebApplication app, Db db)
    {
        var pagesRoot = Path.Combine(AppContext.BaseDirectory, "pages");
        var patches = app.Services.GetRequiredService<PatchStorage>();

        static IResult SendWikiPage(HttpContext c, string pagesRoot)
        {
            c.Response.ContentType = "text/html; charset=utf-8";
            return Results.File(Path.Combine(pagesRoot, "database.html"), "text/html; charset=utf-8");
        }

        // Public Wiki / Database SPA routes
        string[] spaRoutes =
        [
            "/database",
            "/database/info",
            "/database/map",
            "/database/map/info/{mid:int}",
            "/database/monster",
            "/database/monster/info/{propId:int}",
            "/database/items",
            "/database/items/{cat}",
            "/database/item/info/{itemId:int}",
            "/database/ranking",
            "/ranking",
            "/database/boss",
            "/boss-log"
        ];
        foreach (var route in spaRoutes)
        {
            app.MapGet(route, (HttpContext c) => SendWikiPage(c, pagesRoot));
        }

        // Read-only JSON APIs (strictly rate-limited with "read")
        app.MapGet("/api/database/summary", async () => Results.Ok(await db.GetDatabaseSummary()))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/info", async () => Results.Ok(await db.GetDatabaseInfo(patches)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/maps", async (string? q) => Results.Ok(await db.GetDatabaseMaps(q)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/maps/{mid:int}", async (int mid) => Results.Ok(await db.GetDatabaseMapInfo(mid)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/monsters", async (string? q, int? page, int? pageSize, bool? boss) =>
            Results.Ok(await db.GetDatabaseMonsters(q, page ?? 1, pageSize ?? 25, boss ?? false)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/monsters/{propId:int}", async (int propId) =>
            Results.Ok(await db.GetDatabaseMonsterInfo(propId)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/items", async (string? q, string? category, string? cls, int? page, int? pageSize) =>
            Results.Ok(await db.GetDatabaseItems(q, category, cls, page ?? 1, pageSize ?? 25)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/items/{itemId:int}", async (int itemId) =>
            Results.Ok(await db.GetDatabaseItemInfo(itemId)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/ranking", async (string? cls) =>
            Results.Ok(await db.GetDatabaseRanking(cls)))
           .RequireRateLimiting("read");

        app.MapGet("/api/database/boss", async () =>
            Results.Ok(await db.GetDatabaseBossLog()))
           .RequireRateLimiting("read");
    }
}
