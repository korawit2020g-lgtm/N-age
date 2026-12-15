using System.Data;
using System.Data.SqlClient;
using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using NageGmTool;
using NageWeb;

internal static partial class Program
{
    // This suite creates its own GUID-named databases. It never opens a game
    // database named NAGE/NageMember, restores real rows, or uses saved profiles.
    static async Task<object> RunContent(string root)
    {
        int firstCheck = Checks.Count;
        string tag = Guid.NewGuid().ToString("N");
        string game = "CodexWebTest_Game_Content_" + tag;
        string member = "CodexWebTest_Member_Content_" + tag;
        string admin = "CodexWebTest_Admin_Content_" + tag;
        string login = "CodexWebTest_App_Content_" + tag;
        var created = new List<string>();
        bool loginCreated = false;
        string? oldMode = Environment.GetEnvironmentVariable("NAGEWEB_TEST_MODE");
        string catalog = Path.Combine(root, "deliverables/Nage9-SQL-Admin-Catalog");
        var sourceFiles = new[] { Path.Combine(catalog,"NAGE/columns.json"), Path.Combine(catalog,"NageMember/columns.json") };
        var sourceHashes = sourceFiles.ToDictionary(p => p, p => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(p))));
        var settings = new WebSettings
        {
            SqlServer = @".\SQLEXPRESS", GameDatabase = game, MemberDatabase = member,
            AdminDatabase = admin, EncryptSql = false, Testing = true,
            TestGameState = "stopped", ListenUrl = "http://127.0.0.1:18091",
            PublicOrigin = "http://127.0.0.1:18091"
        };
        string ownerPassword = Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        string viewerPassword = Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        string editorPassword = Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        try
        {
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE", "1");
            settings.Validate();
            foreach (string name in new[] { game, member, admin })
            {
                ContentFixtureName(name, tag);
                using var c = await ContentOpen("master");
                using var absent = Db.Cmd(c,"SELECT DB_ID(@n)",null,Db.P("@n",name,SqlDbType.NVarChar,128));
                Check(await absent.ExecuteScalarAsync() is null or DBNull, "content fixture database name is new: " + name);
                using var create = Db.Cmd(c,"CREATE DATABASE " + ContentQuote(name));
                await create.ExecuteNonQueryAsync(); created.Add(name);
            }
            foreach (string table in new[] { "iteminfo", "npcinfo", "CharInfo", "manage" })
                await ContentCreateTable(game, table, ContentCatalogColumns(catalog,"NAGE",table));
            foreach (string table in new[] { "chr_log_info", "LoginTable" })
                await ContentCreateTable(member,table,ContentCatalogColumns(catalog,"NageMember",table));
            // InitializeForTest accepts an absent admin database or its own marker.
            // Preinstall the existing Admin schema in this fresh empty database.
            await ContentExec(admin,File.ReadAllText(Path.Combine(root,"web-admin/sql/AdminSchema.sql")));
            Check(await SqlConnectionService.InitializeForTest(settings,"qa_content_owner",ownerPassword),
                "content fixture migration creates first owner in its own admin database");
            await ContentSeed(game,"iteminfo",ContentCatalogColumns(catalog,"NAGE","iteminfo"),new()
            {
                ["itemindex"]=1,["ItemID"]=11001,["ItemName"]="QA_Pct_%",["New_File_Name"]="same_file",
                ["attack"]=17d,["defence"]=23d,["durability"]=100d,["maxcount"]=50d,["Buy_Price"]=1234d
            });
            await ContentSeed(game,"iteminfo",ContentCatalogColumns(catalog,"NAGE","iteminfo"),new()
            {
                ["itemindex"]=2,["ItemID"]=21001,["ItemName"]="QA_Plain",["New_File_Name"]="same_file",
                ["attack"]=29d,["defence"]=31d,["durability"]=777d,["maxcount"]=1d,["Buy_Price"]=4321d
            });
            await ContentSeed(game,"npcinfo",ContentCatalogColumns(catalog,"NAGE","npcinfo"),new()
            {
                ["nindex"]=1,["propid"]=10101,["k_name"]="QA_Npc_%",["e_name"]="QA_Normal",
                ["level"]=12,["hp"]=800,["ap"]=43,["dp"]=37,["exp"]=123456789L,
                ["model_index"]=3,["table_index"]=4,["norm_drop"]=1,["spec_drop"]=0
            });
            await ContentSeed(game,"npcinfo",ContentCatalogColumns(catalog,"NAGE","npcinfo"),new()
            {
                ["nindex"]=2,["propid"]=10102,["k_name"]="QA_Npc_Other",["e_name"]="QA_Other",
                ["level"]=13,["hp"]=900,["ap"]=53,["dp"]=47,["exp"]=234567890L,
                ["model_index"]=5,["table_index"]=6,["norm_drop"]=2,["spec_drop"]=0
            });
            await ContentAddAdmin(admin,"qa_content_viewer",viewerPassword,"viewer");
            await ContentAddAdmin(admin,"qa_content_editor",editorPassword,"editor");

            // A uniquely named login is impersonated by the same production Db
            // helper. It can update only the two synthetic content tables.
            string loginPassword = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
            await ContentExec("master","CREATE LOGIN " + ContentQuote(login) + " WITH PASSWORD=N'" + loginPassword + "',CHECK_POLICY=OFF,CHECK_EXPIRATION=OFF");
            loginCreated = true;
            foreach (string database in created)
                await ContentExec(database,"CREATE USER [ContentFixtureApp] FOR LOGIN " + ContentQuote(login));
            await ContentExec(game,"GRANT SELECT ON dbo.iteminfo TO ContentFixtureApp;GRANT UPDATE ON dbo.iteminfo TO ContentFixtureApp;GRANT SELECT ON dbo.npcinfo TO ContentFixtureApp;GRANT UPDATE ON dbo.npcinfo TO ContentFixtureApp;GRANT SELECT ON dbo.CharInfo TO ContentFixtureApp;GRANT SELECT ON dbo.manage TO ContentFixtureApp;");
            await ContentExec(member,"GRANT SELECT ON dbo.chr_log_info TO ContentFixtureApp;GRANT SELECT ON dbo.LoginTable TO ContentFixtureApp;");
            await ContentExec(admin,"GRANT SELECT,UPDATE ON dbo.AdminUsers TO ContentFixtureApp;GRANT SELECT,INSERT ON dbo.AdminAuditLog TO ContentFixtureApp;GRANT SELECT ON dbo.PackedBackups TO ContentFixtureApp;GRANT SELECT,INSERT ON dbo.ContentBackups TO ContentFixtureApp;");
            settings.TestSqlLogin = login; settings.Validate();
            Check(game.StartsWith("CodexWebTest_Game_Content_",StringComparison.Ordinal) &&
                  created.All(n=>n.EndsWith(tag,StringComparison.Ordinal)) && settings.SqlServer==@".\SQLEXPRESS",
                "content tests bind only newly created synthetic databases on local SQLEXPRESS");

            using var owner = new ApiClient(settings);
            await Denied(()=>owner.Send("/api/admin/content/items"),401,"content catalog rejects unauthenticated Direct SQL requests");
            await owner.Login("qa_content_owner",ownerPassword);
            Check(owner.IsDirectSql && owner.IsOwner && owner.Testing,"content editor uses actual Direct SQL owner session");
            await ContentLockoutTests(settings,admin);
            var batch=(await owner.Send("/api/admin/items/batch?ids=21001,11001,65000,11001")).AsArray();
            Check(batch.Count==2&&batch[0]!["ItemID"]!.GetValue<int>()==11001&&batch[1]!["ItemID"]!.GetValue<int>()==21001,"Thai item lookup resolves many ItemIDs in one Direct SQL query");
            await Denied(()=>owner.Send("/api/admin/items/batch?ids=1,abc"),400,"batch item lookup rejects non-numeric ids");
            await Denied(()=>owner.Send("/api/admin/items/batch?ids="+string.Join(',',Enumerable.Range(1,101))),400,"batch item lookup is bounded to 100 ids");
            {
                // "Update tool tables" must never create a missing admin database.
                var missing=JsonSerializer.Deserialize<WebSettings>(JsonSerializer.Serialize(settings))!;
                missing.AdminDatabase="CodexWebTest_Admin_Content_"+Guid.NewGuid().ToString("N");missing.TestSqlLogin="";
                bool refused=false;try{await SqlConnectionService.PrepareForTest(missing);}catch(ArgumentException){refused=true;}
                using var c=await ContentOpen("master");using var q=Db.Cmd(c,"SELECT DB_ID(@n)",null,Db.P("@n",missing.AdminDatabase,SqlDbType.NVarChar,128));
                bool absent=await q.ExecuteScalarAsync() is null or DBNull;
                if(!absent)await ContentExec("master","DROP DATABASE "+ContentQuote(missing.AdminDatabase));
                Check(refused&&absent,"schema update refuses to create a missing admin database");
            }
            await ContentReadTests(owner);
            await ContentSchemaTests(root,settings,owner,game,admin);
            string itemOther = await ContentSnapshot(game,"iteminfo","ItemID",21001);
            string npcOther = await ContentSnapshot(game,"npcinfo","propid",10102);
            await ContentPermissionTests(settings,owner,viewerPassword,editorPassword,game,admin);
            await ContentEditAndRestoreTests(settings,owner,game,admin);
            await ContentLegacyRestoreTests(owner,game);
            await ContentInvalidTests(owner,game,admin);
            await ContentAtomicTests(owner,game,admin);
            bool httpTested=await ContentHttpTests(root,settings,ownerPassword,viewerPassword,game,tag);
            Check(await ContentSnapshot(game,"iteminfo","ItemID",21001)==itemOther &&
                  await ContentSnapshot(game,"npcinfo","propid",10102)==npcOther,
                "all content operations leave both nonselected definitions byte-for-byte scalar equivalent");
            foreach (var p in sourceFiles)
                Check(Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(p)))==sourceHashes[p],"content schema catalog remains unchanged: " + Path.GetFileName(Path.GetDirectoryName(p)));
            using (var c = await new Db(settings).Open())
            {
                bool denied = false;
                try { using var q=Db.Cmd(c,"DELETE " + new Db(settings).G + "iteminfo WHERE ItemID=21001"); await q.ExecuteNonQueryAsync(); }
                catch (SqlException e) { denied=e.Number==229; }
                Check(denied,"restricted content SQL principal cannot delete game definitions");
            }
            var audits = await owner.Send("/api/admin/audit");
            string auditText=audits.ToJsonString();
            Check(auditText.Contains("content",StringComparison.OrdinalIgnoreCase) && !auditText.Contains(ownerPassword) && !auditText.Contains(viewerPassword) && !auditText.Contains(editorPassword),
                "content audit records edits/restores without administrator credentials");
            return new
            {
                status="PASS",total=Checks.Count-firstCheck,checks=Checks.Skip(firstCheck).ToArray(),
                transport="Actual ApiClient Direct SQL + restricted SQL principal",syntheticOnly=true,
                isolatedDatabaseNames=created.ToArray(),fixturesDeletedOnExit=true,
                catalogSchemas=new{itemColumns=146,npcColumns=50},
                existingGameDatabasesReadOrChanged=false,gameProcessesStartedOrStopped=false,
                liveSql2014Tested=false,httpContentRoutesTested=httpTested,httpsContentRoutesTested=false,
                certificateStoreChanged=false,serviceInstalled=false,uiContentFormsTested=false
            };
        }
        finally
        {
            SqlConnection.ClearAllPools();
            foreach (string name in created.AsEnumerable().Reverse())
            {
                ContentFixtureName(name,tag);
                await ContentExec("master","ALTER DATABASE " + ContentQuote(name) + " SET SINGLE_USER WITH ROLLBACK IMMEDIATE;DROP DATABASE " + ContentQuote(name));
            }
            if(loginCreated)
            {
                if(!Regex.IsMatch(login,@"^CodexWebTest_App_Content_[a-f0-9]{32}$") || !login.EndsWith(tag,StringComparison.Ordinal)) throw new Exception("Unsafe content fixture login cleanup rejected");
                await ContentExec("master","DROP LOGIN " + ContentQuote(login));
            }
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE",oldMode);
        }
    }

    static async Task ContentReadTests(ApiClient owner)
    {
        var items=(await owner.Send("/api/admin/content/items?q=11001")).AsArray();
        Check(items.Count==1 && items[0]!["id"]!.GetValue<int>()==11001,"content item search resolves exact synthetic ID");
        var percent=(await owner.Send("/api/admin/content/items?q=%25")).AsArray();
        Check(percent.Count==1 && percent[0]!["id"]!.GetValue<int>()==11001,"content search escapes SQL percent wildcard as a literal");
        Check((await owner.Send("/api/admin/content/items?q=%27%3BDROP%20TABLE%20iteminfo--")).AsArray().Count==0,"content search treats SQL text as data");
        var npcs=(await owner.Send("/api/admin/content/npcs?q=10101")).AsArray();
        Check(npcs.Count==1 && npcs[0]!["id"]!.GetValue<int>()==10101,"content NPC search resolves exact synthetic ID");
        var item=await owner.Send("/api/admin/content/items/11001");
        var npc=await owner.Send("/api/admin/content/npcs/10101");
        Check(item["row"]!.AsObject().Count==146 && npc["row"]!.AsObject().Count==50,"content detail preserves every real-format item/NPC column");
        Check(item["editableFields"]!.AsArray().Select(x=>x!["name"]!.ToString()).Order().SequenceEqual(new[]{"durability","maxcount"}.Order()),"item writable fields are explicitly limited to verified scalar policy");
        Check(npc["editableFields"]!.AsArray().Select(x=>x!["name"]!.ToString()).Order().SequenceEqual(new[]{"level","hp","ap","dp","exp"}.Order()),"NPC writable fields match verified native integer widths");
        Check(item["row"]!["New_File_Name"]!.ToString()=="same_file" && npc["row"]!["model_index"]!.GetValue<int>()==3 && item["editToken"]!.ToString().Length>0 && npc["backupAvailable"]!.GetValue<bool>(),
            "content detail includes protected asset references, edit token and backup readiness");
        await Denied(()=>owner.Send("/api/admin/content/items/65535"),404,"content detail rejects missing definition ID");
    }

    static async Task ContentPermissionTests(WebSettings settings,ApiClient owner,string viewerPw,string editorPw,string game,string admin)
    {
        var before=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        var item=await owner.Send("/api/admin/content/items/11001");
        foreach(var role in new[]{("qa_content_viewer",viewerPw),("qa_content_editor",editorPw)})
        {
            using var limited=new ApiClient(settings);await limited.Login(role.Item1,role.Item2);
            Check((await limited.Send("/api/admin/content/items?q=11001")).AsArray().Count==1,"authenticated " + limited.Role + " can inspect content definitions");
            await Denied(()=>ContentChange(limited,"items",11001,item,new(){["durability"]="101"}),403,"content write is owner-only for " + limited.Role);
            await Denied(()=>limited.Send("/api/admin/content/backups?resource=items&id=11001"),403,"content backup history is owner-only for " + limited.Role);
        }
        settings.TestGameState="running";
        try
        {
            Check((await owner.Send("/api/admin/content/items/11001"))["gameRunning"]!.GetValue<bool>(),"content detail exposes running-game state");
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]="101"}),409,"Direct SQL content write rejects running game before mutation");
        }
        finally{settings.TestGameState="stopped";}
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==before && await ContentCount(admin,"ContentBackups")==0,"denied owner/role requests create neither row mutations nor backups");
    }

    static async Task ContentSchemaTests(string root,WebSettings settings,ApiClient owner,string game,string admin)
    {
        string original=await ContentSnapshot(game,"npcinfo","propid",10101);
        await ContentExec(game,"ALTER TABLE dbo.npcinfo ALTER COLUMN ap bigint NOT NULL");
        try{await Denied(()=>owner.Send("/api/admin/content/npcs/10101"),409,"content editor fails closed when native-backed column SQL type drifts");}
        finally{await ContentExec(game,"ALTER TABLE dbo.npcinfo ALTER COLUMN ap int NOT NULL");}
        Check(await ContentSnapshot(game,"npcinfo","propid",10101)==original,"schema-drift probe restores only its own synthetic table definition");
        var current=await owner.Send("/api/admin/content/items/11001");
        string originalItem=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        await ContentExec(admin,"DROP TABLE dbo.ContentBackups");
        var noBackup=await owner.Send("/api/admin/content/items/11001");
        Check(!noBackup["backupAvailable"]!.GetValue<bool>(),"missing optional backup schema still permits read-only content detail");
        await Denied(()=>ContentChange(owner,"items",11001,current,new(){["durability"]="101"}),503,"missing backup schema blocks content writes without auto-migration");
        using(var c=await ContentOpen(admin))
        {
            using var q=Db.Cmd(c,"SELECT OBJECT_ID('dbo.ContentBackups','U')");
            Check(await q.ExecuteScalarAsync() is null or DBNull,"GET/PATCH never installs schema behind the user's back");
        }
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==originalItem,"missing-backup refusal leaves the entire definition unchanged");
        await ContentExec(admin,File.ReadAllText(Path.Combine(root,"web-admin/sql/ContentSchema.sql")));
        await ContentExec(admin,"GRANT SELECT,INSERT ON dbo.ContentBackups TO ContentFixtureApp");
        Check((await owner.Send("/api/admin/content/items/11001"))["backupAvailable"]!.GetValue<bool>(),"explicit content schema installation restores backup availability");
        settings.Validate();
    }

    static async Task ContentEditAndRestoreTests(WebSettings settings,ApiClient owner,string game,string admin)
    {
        var original=await owner.Send("/api/admin/content/items/11001");
        string originalRaw=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        var change=await ContentChange(owner,"items",11001,original,new(){["durability"]="321",["maxcount"]="40"});
        var changed=await owner.Send("/api/admin/content/items/11001");
        Check(ContentNumber(changed["row"]!["durability"]!)==321 && ContentNumber(changed["row"]!["maxcount"]!)==40,"content updates exact selected SQL float fields with integral values");
        ContentOnlyChanged(original["row"]!,changed["row"]!,["durability","maxcount"],"item edit preserves every unselected column and asset mapping");
        await Denied(()=>ContentChange(owner,"items",11001,original,new(){["durability"]="322"}),409,"stale content token cannot overwrite a newer edit");
        var backups=(await owner.Send("/api/admin/content/backups?resource=items&id=11001")).AsArray();
        string backup=change["backupId"]!.ToString();
        Check(backups.Count==1 && backups[0]!["BackupId"]!.ToString()==backup,"content history contains exactly one successful edit snapshot");
        var detail=await owner.Send("/api/admin/content/backups/"+backup);
        Check(ContentNumber(detail["rowBefore"]!["durability"]!)==100 && ContentNumber(detail["rowAfter"]!["durability"]!)==321,"content backup detail records exact before/after data");
        settings.TestGameState="running";
        try{await Denied(()=>ContentRestore(owner,changed,backup),409,"content restore is blocked while game is running");}
        finally{settings.TestGameState="stopped";}
        await ContentRestore(owner,changed,backup);
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==originalRaw,"restore recovers the exact original full item row");
        Check(await ContentCount(admin,"ContentBackups")==2,"restore creates its own backup instead of erasing edit history");
        await Denied(()=>ContentRestore(owner,changed,backup),409,"stale restore token cannot replay an old snapshot");

        var npc=await owner.Send("/api/admin/content/npcs/10101");
        string npcOriginal=await ContentSnapshot(game,"npcinfo","propid",10101);
        var npcEdit=await ContentChange(owner,"npcs",10101,npc,new(){["level"]="15",["ap"]="60000",["dp"]="50000",["hp"]="123456789",["exp"]="2147483647"});
        var npcAfter=await owner.Send("/api/admin/content/npcs/10101");
        Check(ContentNumber(npcAfter["row"]!["exp"]!)==2147483647L && ContentNumber(npcAfter["row"]!["hp"]!)==123456789L && ContentNumber(npcAfter["row"]!["ap"]!)==60000L,"NPC edit preserves exact bigint/int/uint16-bound values");
        ContentOnlyChanged(npc["row"]!,npcAfter["row"]!,["level","ap","dp","hp","exp"],"NPC edit preserves IDs, models, names, AI and drop group references");
        // An external edit to a protected column must make an earlier backup unsafe.
        await ContentExec(game,"UPDATE dbo.npcinfo SET model_index=99 WHERE propid=10101");
        var externallyChanged=await owner.Send("/api/admin/content/npcs/10101");
        long beforeBackups=await ContentCount(admin,"ContentBackups");
        await Denied(()=>ContentRestore(owner,externallyChanged,npcEdit["backupId"]!.ToString()),409,"restore rejects external protected-column changes even with a fresh edit token");
        Check(await ContentCount(admin,"ContentBackups")==beforeBackups,"conflicted restore leaves no partial backup record");
        await ContentExec(game,"UPDATE dbo.npcinfo SET model_index=3 WHERE propid=10101");
        await ContentRestore(owner,await owner.Send("/api/admin/content/npcs/10101"),npcEdit["backupId"]!.ToString());
        Check(await ContentSnapshot(game,"npcinfo","propid",10101)==npcOriginal,"NPC restore recovers full original row including unchanged protected references");
    }

    static async Task ContentInvalidTests(ApiClient owner,string game,string admin)
    {
        string beforeItem=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        string beforeNpc=await ContentSnapshot(game,"npcinfo","propid",10101);
        long backups=await ContentCount(admin,"ContentBackups");
        var item=await owner.Send("/api/admin/content/items/11001");
        var npc=await owner.Send("/api/admin/content/npcs/10101");
        foreach(var value in new[]{"-1","32768","1.5","1e2","NaN","Infinity","100;DROP TABLE iteminfo","9999999999999999999999999"})
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]=value}),400,"invalid item durability rejected without coercion: " + value);
        foreach(var value in new[]{"0","256","1.1"})
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){["maxcount"]=value}),400,"invalid native stack bound rejected: " + value);
        foreach(var field in new[]{"ItemID","ItemName","New_File_Name","Item_Sheet","char_obj","item_part","attack","attack]=999--"})
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){[field]="1"}),400,"protected/unknown item field rejected: " + field);
        foreach(var field in new[]{"propid","model_index","table_index","norm_drop","spec_drop","att_pattern","k_name"})
            await Denied(()=>ContentChange(owner,"npcs",10101,npc,new(){[field]="1"}),400,"protected NPC identity/asset/AI/drop field rejected: " + field);
        await Denied(()=>ContentChange(owner,"npcs",10101,npc,new(){["ap"]="65536"}),400,"NPC AP cannot overflow uint16 wire value");
        await Denied(()=>ContentChange(owner,"npcs",10101,npc,new(){["exp"]="2147483648"}),400,"NPC EXP cannot exceed actual native SQL C_LONG loader width");
        await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]="123",["maxcount"]="0"}),400,"invalid member of multifield edit rejects whole content request");
        await Denied(()=>ContentChange(owner,"items",11001,item,new()),400,"empty content edit rejected");
        await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]="123"},"x"),400,"content edit requires an audit reason");
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==beforeItem && await ContentSnapshot(game,"npcinfo","propid",10101)==beforeNpc && await ContentCount(admin,"ContentBackups")==backups,
            "all invalid fields/ranges/precision/injection cases leave content and backup tables unchanged");
    }

    static async Task ContentLegacyRestoreTests(ApiClient owner,string game)
    {
        // Restoring an old snapshot must not silently coerce historical values
        // through today's narrower PATCH policy. These are synthetic bad legacy
        // values, deliberately introduced only into this suite's own database.
        await ContentExec(game,"UPDATE dbo.iteminfo SET durability=13.125,maxcount=0 WHERE ItemID=11001");
        string legacyItem=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        var item=await owner.Send("/api/admin/content/items/11001");
        var fixedItem=await ContentChange(owner,"items",11001,item,new(){["durability"]="100",["maxcount"]="50"});
        await ContentRestore(owner,await owner.Send("/api/admin/content/items/11001"),fixedItem["backupId"]!.ToString());
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==legacyItem,"restore retains exact legacy fractional float and zero stack limit rather than applying PATCH bounds");
        await ContentExec(game,"UPDATE dbo.iteminfo SET durability=100,maxcount=50 WHERE ItemID=11001");

        await ContentExec(game,"UPDATE dbo.npcinfo SET exp=-123 WHERE propid=10101");
        string legacyNpc=await ContentSnapshot(game,"npcinfo","propid",10101);
        var npc=await owner.Send("/api/admin/content/npcs/10101");
        var fixedNpc=await ContentChange(owner,"npcs",10101,npc,new(){["exp"]="100"});
        await ContentRestore(owner,await owner.Send("/api/admin/content/npcs/10101"),fixedNpc["backupId"]!.ToString());
        Check(await ContentSnapshot(game,"npcinfo","propid",10101)==legacyNpc,"restore retains exact signed legacy bigint while new NPC PATCH stays nonnegative int32-bound");
        await ContentExec(game,"UPDATE dbo.npcinfo SET exp=123456789 WHERE propid=10101");
    }

    static async Task ContentAtomicTests(ApiClient owner,string game,string admin)
    {
        var item=await owner.Send("/api/admin/content/items/11001");
        string before=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        long backups=await ContentCount(admin,"ContentBackups"),audit=await ContentCount(admin,"AdminAuditLog");
        await ContentExec(admin,"CREATE TRIGGER dbo.ContentFixtureAuditFailure ON dbo.AdminAuditLog AFTER INSERT AS BEGIN RAISERROR('Synthetic content audit failure',16,1);ROLLBACK TRANSACTION;END");
        try
        {
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]="222"}),503,"SQL audit failure rolls back the content transaction");
        }
        finally{await ContentExec(admin,"DROP TRIGGER dbo.ContentFixtureAuditFailure");}
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==before && await ContentCount(admin,"ContentBackups")==backups && await ContentCount(admin,"AdminAuditLog")==audit,
            "failed audit atomically rolls back row, backup and audit insert");
        // Independent sessions are unnecessary here: ApiClient dispatches each
        // request on Task.Run and Db opens a separate SQL connection per write.
        var outcomes=await Task.WhenAll(Enumerable.Range(0,2).Select(async i=>
        {
            try{await ContentChange(owner,"items",11001,item,new(){["durability"]=(223+i).ToString(CultureInfo.InvariantCulture)});return 200;}
            catch(ApiException e){return e.Status;}
        }));
        Check(outcomes.Count(x=>x==200)==1 && outcomes.Count(x=>x==409)==1,"concurrent content edits from the same token commit once");
        Check(await ContentCount(admin,"ContentBackups")==backups+1 && await ContentCount(admin,"AdminAuditLog")==audit+1,"concurrent stale rejection leaves exactly one backup and audit");
        var current=await owner.Send("/api/admin/content/items/11001");
        var edit=await ContentChange(owner,"items",11001,current,new(){["durability"]="555"});
        var after=await owner.Send("/api/admin/content/items/11001");
        string restoreBefore=await ContentSnapshot(game,"iteminfo","ItemID",11001);
        backups=await ContentCount(admin,"ContentBackups");audit=await ContentCount(admin,"AdminAuditLog");
        await ContentExec(admin,"CREATE TRIGGER dbo.ContentFixtureAuditFailure ON dbo.AdminAuditLog AFTER INSERT AS BEGIN RAISERROR('Synthetic content restore audit failure',16,1);ROLLBACK TRANSACTION;END");
        try{await Denied(()=>ContentRestore(owner,after,edit["backupId"]!.ToString()),503,"SQL audit failure also aborts a content restore");}
        finally{await ContentExec(admin,"DROP TRIGGER dbo.ContentFixtureAuditFailure");}
        Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==restoreBefore && await ContentCount(admin,"ContentBackups")==backups && await ContentCount(admin,"AdminAuditLog")==audit,
            "failed restore atomically rolls back restored row, new backup and audit");
    }

    static async Task<bool> ContentHttpTests(string root,WebSettings settings,string ownerPassword,string viewerPassword,string game,string tag)
    {
        string exe=Path.Combine(root,".staging/gm-content-web/Nage9WebAdmin.exe");
        if(!File.Exists(exe))return false;
        string work=Path.Combine(root,".staging/gm-content-http-"+tag);Directory.CreateDirectory(work);
        var listener=new TcpListener(IPAddress.Loopback,0);listener.Start();int port=((IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();
        string address="http://127.0.0.1:"+port;
        var httpSettings=JsonSerializer.Deserialize<WebSettings>(JsonSerializer.Serialize(settings))!;
        httpSettings.ListenUrl=address;httpSettings.PublicOrigin=address;httpSettings.TestGameState="stopped";httpSettings.ServerRoot=Path.Combine(work,"NoGameServer");httpSettings.Validate();
        string config=Path.Combine(work,"settings.json");await File.WriteAllTextAsync(config,JsonSerializer.Serialize(httpSettings));
        var psi=new ProcessStartInfo(exe){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};
        psi.ArgumentList.Add("--config");psi.ArgumentList.Add(config);psi.Environment["NAGEWEB_TEST_MODE"]="1";
        using var process=Process.Start(psi)??throw new Exception("Could not start isolated content HTTP test process");
        Task<string> stdout=process.StandardOutput.ReadToEndAsync(),stderr=process.StandardError.ReadToEndAsync();
        try
        {
            using var owner=new ApiClient(address);bool ready=false;
            for(int i=0;i<40;i++)
            {
                if(process.HasExited)break;
                try{await owner.Send("/api/public/info");ready=true;break;}
                catch(HttpRequestException){await Task.Delay(250);}
            }
            if(!ready)
            {
                if(!process.HasExited){process.Kill();await process.WaitForExitAsync();}
                throw new Exception("Isolated content HTTP startup failed: "+await stderr+" "+await stdout);
            }
            Check(ready,"owned staged Web API starts on loopback with fresh isolated content databases");
            await Denied(()=>owner.Send("/api/admin/content/items"),401,"HTTP content endpoint requires authentication");
            await owner.Login("qa_content_owner",ownerPassword);
            Check((await owner.Send("/api/admin/content/items?q=11001")).AsArray().Count==1,"HTTP content catalog uses actual schema and authenticated API");
            var item=await owner.Send("/api/admin/content/items/11001");
            string before=await ContentSnapshot(game,"iteminfo","ItemID",11001);
            var edit=await ContentChange(owner,"items",11001,item,new(){["durability"]="333"});
            var after=await owner.Send("/api/admin/content/items/11001");
            Check(ContentNumber(after["row"]!["durability"]!)==333,"HTTP owner PATCH with anti-forgery token commits content update");
            await Denied(()=>ContentChange(owner,"items",11001,item,new(){["durability"]="334"}),409,"HTTP content edit enforces stale-token conflict");
            Check((await owner.Send("/api/admin/content/backups/"+edit["backupId"])).AsObject().ContainsKey("rowBefore"),"HTTP backup detail endpoint returns verified before/after snapshot");
            await ContentRestore(owner,after,edit["backupId"]!.ToString());
            Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==before,"HTTP restore round trip recovers exact original full row");
            using(var viewer=new ApiClient(address))
            {
                await viewer.Login("qa_content_viewer",viewerPassword);
                Check((await viewer.Send("/api/admin/content/npcs?q=10101")).AsArray().Count==1,"HTTP viewer retains read-only NPC search");
                await Denied(()=>ContentChange(viewer,"items",11001,after,new(){["durability"]="334"}),403,"HTTP viewer cannot bypass owner-only content mutation");
                await Denied(()=>viewer.Send("/api/admin/content/backups?resource=items&id=11001"),403,"HTTP viewer cannot read protected content backups");
            }
            // A separate real cookie session probes server-side CSRF filters,
            // without depending on ApiClient's correct automatic headers.
            using var handler=new HttpClientHandler{CookieContainer=new CookieContainer(),AllowAutoRedirect=false};
            using var raw=new HttpClient(handler){BaseAddress=new Uri(address),Timeout=TimeSpan.FromSeconds(10)};
            var csrf=JsonNode.Parse(await raw.GetStringAsync("/api/csrf"))!["token"]!.ToString();
            using(var request=new HttpRequestMessage(HttpMethod.Post,"/api/admin/login"))
            {
                request.Headers.Add("Origin",address);request.Headers.Add("X-CSRF-TOKEN",csrf);
                request.Content=new StringContent(JsonSerializer.Serialize(new{userName="qa_content_owner",password=ownerPassword}),Encoding.UTF8,"application/json");
                using var response=await raw.SendAsync(request);Check(response.StatusCode==HttpStatusCode.OK,"isolated raw HTTP owner session established with CSRF");
            }
            var fresh=await owner.Send("/api/admin/content/items/11001");
            string payload=JsonSerializer.Serialize(new{editToken=fresh["editToken"]!.ToString(),values=new{durability="444"},reason="Synthetic raw HTTP CSRF guard test"});
            using(var request=new HttpRequestMessage(HttpMethod.Patch,"/api/admin/content/items/11001"))
            {
                request.Headers.Add("Origin",address);request.Content=new StringContent(payload,Encoding.UTF8,"application/json");
                using var response=await raw.SendAsync(request);Check(response.StatusCode==HttpStatusCode.BadRequest,"HTTP content PATCH rejects missing anti-forgery header");
            }
            using(var request=new HttpRequestMessage(HttpMethod.Patch,"/api/admin/content/items/11001"))
            {
                request.Headers.Add("Origin","http://wrong-origin.invalid");request.Content=new StringContent(payload,Encoding.UTF8,"application/json");
                using var response=await raw.SendAsync(request);Check(response.StatusCode==HttpStatusCode.Forbidden,"HTTP content PATCH rejects mismatched Origin");
            }
            Check(await ContentSnapshot(game,"iteminfo","ItemID",11001)==before,"failed HTTP CSRF/Origin probes do not alter the content row");
            return true;
        }
        finally
        {
            if(!process.HasExited){process.Kill();await process.WaitForExitAsync();}
            await File.WriteAllTextAsync(Path.Combine(work,"server-stdout.log"),await stdout);
            await File.WriteAllTextAsync(Path.Combine(work,"server-stderr.log"),await stderr);
        }
    }

    static Task<JsonNode> ContentChange(ApiClient client,string resource,int id,JsonNode snapshot,Dictionary<string,string> values,string reason="Synthetic content transaction QA") =>
        client.Send("/api/admin/content/"+resource+"/"+id,"PATCH",new{editToken=snapshot["editToken"]!.ToString(),values,reason});
    static Task<JsonNode> ContentRestore(ApiClient client,JsonNode snapshot,string backup) =>
        client.Send("/api/admin/content/restore","POST",new{backupId=backup,editToken=snapshot["editToken"]!.ToString(),reason="Synthetic content restore transaction QA"});
    static long ContentNumber(JsonNode n)=>long.Parse(n.ToString(),NumberStyles.Integer,CultureInfo.InvariantCulture);
    static void ContentOnlyChanged(JsonNode before,JsonNode after,string[] changed,string description)
    {
        var a=before.DeepClone().AsObject();var b=after.DeepClone().AsObject();
        foreach(var name in changed){a.Remove(name);b.Remove(name);}
        Check(JsonNode.DeepEquals(a,b),description);
    }

    static string ContentQuote(string value)=>"["+value.Replace("]","]]",StringComparison.Ordinal)+"]";
    static void ContentFixtureName(string name,string tag)
    {
        if(!Regex.IsMatch(name,@"^CodexWebTest_(Game|Member|Admin)_Content_[a-f0-9]{32}$") || !name.EndsWith(tag,StringComparison.Ordinal))
            throw new Exception("Unsafe content fixture database name rejected");
    }
    static async Task<SqlConnection> ContentOpen(string database)
    {
        if(database!="master" && !Regex.IsMatch(database,@"^CodexWebTest_(Game|Member|Admin)_Content_[a-f0-9]{32}$")) throw new Exception("Nonfixture SQL database rejected");
        var b=new SqlConnectionStringBuilder{DataSource=@".\SQLEXPRESS",InitialCatalog=database,IntegratedSecurity=true,Encrypt=false,TrustServerCertificate=true,Pooling=false,ConnectTimeout=5,ApplicationName="Nage9 isolated content QA"};
        var c=new SqlConnection(b.ConnectionString);try{await c.OpenAsync();return c;}catch{c.Dispose();throw;}
    }
    static async Task ContentExec(string database,string sql,params SqlParameter[] parameters)
    {
        using var c=await ContentOpen(database);using var q=Db.Cmd(c,sql,null,parameters);q.CommandTimeout=30;await q.ExecuteNonQueryAsync();
    }
    static JsonObject[] ContentCatalogColumns(string catalog,string database,string table)=>
        JsonNode.Parse(File.ReadAllText(Path.Combine(catalog,database,"columns.json")))!.AsArray()
            .Select(x=>x!.AsObject()).Where(x=>x["table"]!.ToString()==table).OrderBy(x=>x["column_id"]!.GetValue<int>()).ToArray();
    static string ContentColumnType(JsonObject c)
    {
        string t=c["type"]!.ToString();int size=c["max_length"]!.GetValue<int>();
        return t switch
        {
            "int" or "bigint" or "smallint" or "tinyint" or "bit" or "real" or "float" or "datetime" => t,
            "char" or "varchar" or "binary" or "varbinary" => t+"("+(size<0?"max":size.ToString(CultureInfo.InvariantCulture))+")",
            "nchar" or "nvarchar" => t+"("+(size<0?"max":(size/2).ToString(CultureInfo.InvariantCulture))+")",
            "numeric" or "decimal" => t+"("+c["precision"]+","+c["scale"]+")",
            _=>throw new Exception("Unsupported fixture SQL type "+t)
        };
    }
    static async Task ContentCreateTable(string database,string table,JsonObject[] columns)
    {
        if(columns.Length==0)throw new Exception("Missing fixture catalog schema: "+table);
        var declarations=new List<string>();
        foreach(var c in columns)
        {
            string collation=c["collation_name"]?.ToString()??"";
            if(collation!="" && !Regex.IsMatch(collation,@"^[A-Za-z0-9_]+$"))throw new Exception("Invalid catalog collation");
            declarations.Add(ContentQuote(c["name"]!.ToString())+" "+ContentColumnType(c)+(collation==""?"":" COLLATE "+collation)+
                (c["is_identity"]!.GetValue<bool>()?" IDENTITY(1,1)":"")+(c["is_nullable"]!.GetValue<bool>()?" NULL":" NOT NULL"));
        }
        var primary=columns.Where(c=>c["is_primary_key"]!.GetValue<int>()==1).Select(c=>ContentQuote(c["name"]!.ToString())).ToArray();
        if(primary.Length>0)declarations.Add("PRIMARY KEY("+string.Join(",",primary)+")");
        await ContentExec(database,"CREATE TABLE dbo."+ContentQuote(table)+"("+string.Join(",",declarations)+")");
    }
    static async Task ContentSeed(string database,string table,JsonObject[] columns,Dictionary<string,object> values)
    {
        var names=new List<string>();var slots=new List<string>();var parameters=new List<SqlParameter>();
        foreach(var col in columns.Where(c=>!c["is_identity"]!.GetValue<bool>()&&!c["is_computed"]!.GetValue<bool>()))
        {
            string name=col["name"]!.ToString(),type=col["type"]!.ToString();int size=col["max_length"]!.GetValue<int>();
            object value=values.TryGetValue(name,out var chosen)?chosen:type switch
            {
                "char" or "varchar" or "nchar" or "nvarchar"=>"",
                "binary" or "varbinary"=>new byte[Math.Max(0,size)],
                "datetime"=>new DateTime(2001,1,1),
                _=>0
            };
            string parameter="@p"+parameters.Count.ToString(CultureInfo.InvariantCulture);
            var p=new SqlParameter(parameter,value);
            if(value is byte[])p.SqlDbType=type=="binary"?SqlDbType.Binary:SqlDbType.VarBinary;
            names.Add(ContentQuote(name));slots.Add(parameter);parameters.Add(p);
        }
        await ContentExec(database,"INSERT dbo."+ContentQuote(table)+"("+string.Join(",",names)+") VALUES("+string.Join(",",slots)+")",parameters.ToArray());
    }
    static async Task ContentAddAdmin(string database,string name,string password,string role)
    {
        await ContentExec(database,"INSERT dbo.AdminUsers(UserName,PasswordHash,Role,Enabled,SecurityStamp) VALUES(@n,@h,@r,1,@s)",
            Db.P("@n",name,SqlDbType.VarChar,32),Db.P("@h",SqlConnectionService.Hasher.HashPassword(null!,password),SqlDbType.NVarChar,512),Db.P("@r",role,SqlDbType.VarChar,16),Db.P("@s",Guid.NewGuid().ToString("N"),SqlDbType.VarChar,64));
    }
    // Admin lockout: counter resets after an expired lock and an active lock is never extended.
    static async Task ContentLockoutTests(WebSettings settings,string admin)
    {
        const string name="qa_content_lockout";string password=Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        await ContentAddAdmin(admin,name,password,"viewer");
        async Task<(int failed,DateTime? until)> State()
        {
            using var c=await ContentOpen(admin);using var q=Db.Cmd(c,"SELECT FailedLogins,LockedUntil FROM dbo.AdminUsers WHERE UserName=@n",null,Db.P("@n",name,SqlDbType.VarChar,32));
            using var r=await q.ExecuteReaderAsync();await r.ReadAsync();return (r.GetInt32(0),r.IsDBNull(1)?null:r.GetDateTime(1));
        }
        using var probe=new ApiClient(settings);
        for(int n=0;n<5;n++)await Denied(()=>probe.Login(name,"wrong-password-"+n),401,"lockout fixture rejects wrong password "+(n+1));
        var locked=await State();Check(locked.failed==5&&locked.until!=null,"five failures lock the admin account");
        await Denied(()=>probe.Login(name,password),401,"locked account rejects even the correct password");
        await Denied(()=>probe.Login(name,"wrong-again"),401,"failure while locked is rejected");
        var still=await State();Check(still.failed==5&&still.until==locked.until,"attempts during an active lock do not extend it or count");
        await ContentExec(admin,"UPDATE dbo.AdminUsers SET LockedUntil=DATEADD(minute,-1,GETUTCDATE()) WHERE UserName=@n",Db.P("@n",name,SqlDbType.VarChar,32));
        await Denied(()=>probe.Login(name,"one-typo"),401,"one typo after lock expiry is rejected");
        var reset=await State();Check(reset.failed==1&&reset.until==null,"expired lock restarts the counter instead of relocking on one typo");
        await probe.Login(name,password);
        var ok=await State();Check(probe.UserName==name&&ok.failed==0&&ok.until==null,"correct password after lock expiry signs in and clears the counter");
    }
    static async Task<long> ContentCount(string database,string table)
    {
        if(table is not ("ContentBackups" or "AdminAuditLog"))throw new Exception("Unsupported fixture count table");
        using var c=await ContentOpen(database);using var q=Db.Cmd(c,"SELECT COUNT(*) FROM dbo."+ContentQuote(table));return Convert.ToInt64(await q.ExecuteScalarAsync(),CultureInfo.InvariantCulture);
    }
    static async Task<string> ContentSnapshot(string database,string table,string key,int id)
    {
        if(table!="iteminfo"&&table!="npcinfo")throw new Exception("Unsupported fixture snapshot table");
        using var c=await ContentOpen(database);using var q=Db.Cmd(c,"SELECT * FROM dbo."+ContentQuote(table)+" WHERE "+ContentQuote(key)+"=@id",null,Db.P("@id",id,SqlDbType.Int));
        using var reader=await q.ExecuteReaderAsync();var rows=new List<Dictionary<string,object?>>();
        while(await reader.ReadAsync())
        {
            var row=new Dictionary<string,object?>();
            for(int i=0;i<reader.FieldCount;i++)row[reader.GetName(i)]=reader.IsDBNull(i)?null:reader.GetValue(i);
            rows.Add(row);
        }
        return JsonSerializer.Serialize(rows);
    }
}
