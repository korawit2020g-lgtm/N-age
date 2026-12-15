namespace NageWeb;

public static class ContentWebApi
{
    public static void Map(WebApplication app,Db db)
    {
        app.MapGet("/api/admin/content/items",async(string? q)=>Results.Ok(await db.ContentCatalog("items",q??""))).RequireAuthorization();
        app.MapGet("/api/admin/content/npcs",async(string? q)=>Results.Ok(await db.ContentCatalog("npcs",q??""))).RequireAuthorization();
        app.MapGet("/api/admin/content/spawns",async(string? q)=>Results.Ok(await db.ContentCatalog("spawns",q??""))).RequireAuthorization();
        app.MapGet("/api/admin/content/shops",async(string? q)=>Results.Ok(await db.ContentCatalog("shops",q??""))).RequireAuthorization();
        app.MapGet("/api/admin/content/backups",async(string resource,int id,HttpContext c)=>Results.Ok(await db.ContentBackups(resource,id,WebApi.Current(c))))
            .RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapGet("/api/admin/content/backups/{backupId}",async(string backupId,HttpContext c)=>Results.Ok(await db.ContentBackup(backupId,WebApi.Current(c))))
            .RequireAuthorization(p=>p.RequireRole("owner"));
        app.MapGet("/api/admin/content/{resource}/{id:int}",async(string resource,int id)=>Results.Ok(await db.ContentDefinition(resource,id))).RequireAuthorization();
        app.MapPatch("/api/admin/content/{resource}/{id:int}",async(string resource,int id,ContentChange r,HttpContext c)=>
            Results.Ok(new{message="บันทึกต้นแบบและสำรองแล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดค่า",backupId=await db.ChangeContent(resource,id,r,WebApi.Current(c))}))
            .RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");
        app.MapPost("/api/admin/content/restore",async(ContentRestore r,HttpContext c)=>
            Results.Ok(new{message="คืนค่าต้นแบบและสำรองก่อนคืนแล้ว",backupId=await db.RestoreContent(r,WebApi.Current(c))}))
            .RequireAuthorization(p=>p.RequireRole("owner")).AddEndpointFilter(WebApi.Csrf).RequireRateLimiting("write");
    }
}
