using System.Data;
using System.Data.SqlClient;
using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;
using NageWeb;

internal static partial class Program
{
    static async Task<object> RunWorld(string root)
    {
        int first=Checks.Count;string tag=Guid.NewGuid().ToString("N");
        string game="CodexWebTest_Game_Content_"+tag,member="CodexWebTest_Member_Content_"+tag,admin="CodexWebTest_Admin_Content_"+tag,login="CodexWebTest_App_Content_"+tag;
        var created=new List<string>();bool loginCreated=false;string? oldMode=Environment.GetEnvironmentVariable("NAGEWEB_TEST_MODE");
        string catalog=Path.Combine(root,"deliverables/Nage9-SQL-Admin-Catalog");
        string password=Convert.ToHexString(RandomNumberGenerator.GetBytes(24)),viewerPw=Convert.ToHexString(RandomNumberGenerator.GetBytes(24)),editorPw=Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        var settings=new WebSettings{SqlServer=@".\SQLEXPRESS",GameDatabase=game,MemberDatabase=member,AdminDatabase=admin,EncryptSql=false,Testing=true,TestGameState="stopped",ListenUrl="http://127.0.0.1:18092",PublicOrigin="http://127.0.0.1:18092"};
        try
        {
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE","1");settings.Validate();
            foreach(string name in new[]{game,member,admin})
            {
                ContentFixtureName(name,tag);using var c=await ContentOpen("master");using var absent=Db.Cmd(c,"SELECT DB_ID(@n)",null,Db.P("@n",name,SqlDbType.NVarChar,128));
                Check(await absent.ExecuteScalarAsync() is null or DBNull,"world fixture name is new and GUID-scoped");using var q=Db.Cmd(c,"CREATE DATABASE "+ContentQuote(name));await q.ExecuteNonQueryAsync();created.Add(name);
            }
            foreach(string table in new[]{"iteminfo","npcinfo","NpcPos","StoreItem","StoreInfo","mapprop","CharInfo","manage"})await ContentCreateTable(game,table,ContentCatalogColumns(catalog,"NAGE",table));
            foreach(string table in new[]{"chr_log_info","LoginTable"})await ContentCreateTable(member,table,ContentCatalogColumns(catalog,"NageMember",table));
            await ContentExec(admin,File.ReadAllText(Path.Combine(root,"web-admin/sql/AdminSchema.sql")));
            Check(await SqlConnectionService.InitializeForTest(settings,"qa_world_owner",password),"world setup creates a fresh isolated owner and tool schema");
            Task Seed(string table,Dictionary<string,object> values)=>ContentSeed(game,table,ContentCatalogColumns(catalog,"NAGE",table),values);
            foreach(int id in new[]{11001,21001})await Seed("iteminfo",new(){["ItemID"]=id,["ItemName"]="QA_Item",["durability"]=100d,["maxcount"]=50d});
            foreach(int id in new[]{10101,10102})await Seed("npcinfo",new(){["propid"]=id,["e_name"]="QA_NPC",["level"]=10,["hp"]=800,["ap"]=40,["dp"]=30,["exp"]=123L});
            await Seed("mapprop",new(){["mindex"]=1,["mid"]=1,["mapname"]="QA_Map",["city"]=(byte)1});
            foreach(int id in new[]{500,501})await Seed("StoreInfo",new(){["storeIndex"]=id,["ownerID"]=id,["store_name"]="QA_Store",["map"]=1});
            await Seed("NpcPos",new(){["map"]=1,["city"]=1,["npc_id1"]=10102,["npc_n1"]=2});await ContentExec(game,"DBCC CHECKIDENT('dbo.NpcPos',RESEED,70000) WITH NO_INFOMSGS");
            await Seed("NpcPos",new(){["npc_storeid"]=500,["map"]=1,["city"]=1,["cx"]=123.25f,["cz"]=456.5f,["minx"]=120f,["minz"]=450f,["maxx"]=130f,["maxz"]=460f,["npc_id1"]=10101,["npc_n1"]=4,["npc_id2"]=10102,["npc_n2"]=1});
            await Seed("StoreItem",new(){["storeid"]=501,["itemid"]=21001,["maxstored"]=10,["stored"]=2});await ContentExec(game,"DBCC CHECKIDENT('dbo.StoreItem',RESEED,70000) WITH NO_INFOMSGS");
            await Seed("StoreItem",new(){["storeid"]=500,["itemid"]=11001,["maxstored"]=20,["stored"]=5,["sold_cnt"]=17,["sold_money"]=9007199254740993L});
            await ContentAddAdmin(admin,"qa_world_viewer",viewerPw,"viewer");await ContentAddAdmin(admin,"qa_world_editor",editorPw,"editor");
            string sqlPw=Convert.ToHexString(RandomNumberGenerator.GetBytes(32));await ContentExec("master","CREATE LOGIN "+ContentQuote(login)+" WITH PASSWORD=N'"+sqlPw+"',CHECK_POLICY=OFF,CHECK_EXPIRATION=OFF");loginCreated=true;
            foreach(string database in created)await ContentExec(database,"CREATE USER [ContentFixtureApp] FOR LOGIN "+ContentQuote(login));
            await ContentExec(game,"GRANT SELECT ON dbo.NpcPos TO ContentFixtureApp;GRANT UPDATE ON dbo.NpcPos(npc_n1,npc_n2,npc_n3,npc_n4,npc_n5,npc_n6,npc_n7,npc_n8,npc_n9,npc_n10) TO ContentFixtureApp;GRANT SELECT ON dbo.StoreItem TO ContentFixtureApp;GRANT UPDATE ON dbo.StoreItem(maxstored) TO ContentFixtureApp;GRANT SELECT ON dbo.iteminfo TO ContentFixtureApp;GRANT SELECT ON dbo.npcinfo TO ContentFixtureApp;GRANT SELECT ON dbo.mapprop TO ContentFixtureApp;GRANT SELECT ON dbo.StoreInfo TO ContentFixtureApp;GRANT SELECT ON dbo.CharInfo TO ContentFixtureApp;GRANT SELECT ON dbo.manage TO ContentFixtureApp;");
            await ContentExec(member,"GRANT SELECT ON dbo.chr_log_info TO ContentFixtureApp;GRANT SELECT ON dbo.LoginTable TO ContentFixtureApp;");
            await ContentExec(admin,"GRANT SELECT,UPDATE ON dbo.AdminUsers TO ContentFixtureApp;GRANT SELECT,INSERT ON dbo.AdminAuditLog TO ContentFixtureApp;GRANT SELECT ON dbo.PackedBackups TO ContentFixtureApp;GRANT SELECT,INSERT ON dbo.ContentBackups TO ContentFixtureApp;GRANT VIEW DEFINITION ON dbo.ContentBackups TO ContentFixtureApp;");
            settings.TestSqlLogin=login;settings.Validate();using var owner=new ApiClient(settings);
            await Denied(()=>owner.Send("/api/admin/content/spawns"),401,"anonymous direct world read denied");await owner.Login("qa_world_owner",password);
            string otherSpawn=await WorldSnapshot(game,"NpcPos",1),otherShop=await WorldSnapshot(game,"StoreItem",1);
            await WorldMigration(root,owner,admin,settings);
            foreach(var (kind,columns) in new[]{("spawns",33),("shops",10)})
            {
                var list=(await owner.Send($"/api/admin/content/{kind}?q=70001")).AsArray();var state=await owner.Send($"/api/admin/content/{kind}/70001");
                Check(list.Count==1&&list[0]!["id"]!.GetValue<int>()==70001,"catalog retains full SQL identity above65535: "+kind);
                Check(state["row"]!.AsObject().Count==columns&&state["editToken"]!.ToString().Length==64,"complete world scalar snapshot and token: "+kind);
                string[] allowed=state["editableFields"]!.AsArray().Select(n=>n!["name"]!.ToString()).Order().ToArray();
                Check(allowed.SequenceEqual((kind=="spawns"?Enumerable.Range(1,10).Select(n=>"npc_n"+n):new[]{"maxstored"}).Order()),"only verified native count/cap metadata is writable: "+kind);
                string field=kind=="spawns"?"npc_n1":"maxstored",value=kind=="spawns"?"9":"25",table=kind=="spawns"?"NpcPos":"StoreItem";
                string before=await WorldSnapshot(game,table,70001);var edit=await ContentChange(owner,kind,70001,state,new(){[field]=value});var after=await owner.Send($"/api/admin/content/{kind}/70001");
                Check(after["row"]![field]!.ToString()==value,"direct world edit commits selected native value: "+kind);
                ContentOnlyChanged(state["row"]!,after["row"]!,[field],"world edit preserves all readonly fields: "+kind);
                await Denied(()=>ContentChange(owner,kind,70001,state,new(){[field]=value}),409,"stale world token denied: "+kind);
                var backup=await owner.Send("/api/admin/content/backups/"+edit["backupId"]);
                Check(backup["id"]!.GetValue<int>()==70001&&backup["resource"]!.ToString()==kind&&backup["changedFields"]!.AsArray().Single()!.ToString()==field,"backup records full identity and only changed field: "+kind);
                await ContentRestore(owner,after,edit["backupId"]!.ToString());Check(await WorldSnapshot(game,table,70001)==before,"world full-row exact restore round trip: "+kind);
                await Denied(()=>ContentRestore(owner,after,edit["backupId"]!.ToString()),409,"stale world restore replay denied: "+kind);
            }
            var spawn=await owner.Send("/api/admin/content/spawns/70001");var shop=await owner.Send("/api/admin/content/shops/70001");
            Check(spawn["row"]!["cx"]!.ToString()=="123.25"&&shop["row"]!["sold_money"]!.ToString()=="9007199254740993","readonly real position and bigint money preserve exact values");
            foreach(var (name,pw) in new[]{("qa_world_viewer",viewerPw),("qa_world_editor",editorPw)})
            {
                using var limited=new ApiClient(settings);await limited.Login(name,pw);Check((await limited.Send("/api/admin/content/shops?q=70001")).AsArray().Count==1,"world "+limited.Role+" retains readonly inspection");
                await Denied(()=>ContentChange(limited,"spawns",70001,spawn,new(){["npc_n1"]="5"}),403,"world write requires owner for "+limited.Role);
                await Denied(()=>limited.Send("/api/admin/content/backups?resource=shops&id=70001"),403,"world backup access requires owner for "+limited.Role);
            }
            settings.TestGameState="running";try{await Denied(()=>ContentChange(owner,"spawns",70001,spawn,new(){["npc_n1"]="5"}),409,"running game blocks world writes");}finally{settings.TestGameState="stopped";}
            foreach(var (kind,field,value) in new[]{("spawns","npc_n1","256"),("spawns","npc_n1","1.5"),("spawns","cx","1"),("spawns","npc_id1","10102"),("shops","maxstored","32768"),("shops","stored","1"),("shops","sold_money","1")})
                await Denied(()=>ContentChange(owner,kind,70001,kind=="spawns"?spawn:shop,new(){[field]=value}),400,"invalid/protected world field rejected: "+kind+"/"+field+"="+value);
            await WorldReject(()=>ContentChange(owner,"spawns",70001,spawn,new(){["npc_n3"]="1"}),"zero NPC-ID slot cannot acquire a spawn count");
            await WorldReject(()=>ContentChange(owner,"shops",70001,shop,new(){["maxstored"]="4"}),"positive shop cap cannot be below current stock");
            await WorldNativeEdges(owner,game,admin);
            await WorldReferences(owner,game,admin);
            await WorldAtomic(owner,game,admin);
            await WorldHttp(root,settings,password,viewerPw,game,tag);
            Check(await WorldSnapshot(game,"NpcPos",1)==otherSpawn&&await WorldSnapshot(game,"StoreItem",1)==otherShop,"world tests preserve both nonselected definitions exactly");
            using(var c=await new Db(settings).Open())
            {
                int rejected=0;
                foreach(string statement in new[]{"UPDATE "+new Db(settings).G+"NpcPos SET cx=cx WHERE posindex=70001","UPDATE "+new Db(settings).G+"StoreItem SET sold_money=sold_money WHERE aindex=70001"})
                {try{using var command=Db.Cmd(c,statement);await command.ExecuteNonQueryAsync();}catch(SqlException e)when(e.Number is 229 or 230){rejected++;}}
                Check(rejected==2,"column-only SQL grants independently deny raw coordinate and accounting updates");
            }
            string audit=(await owner.Send("/api/admin/audit")).ToJsonString();Check(audit.Contains("spawns")&&audit.Contains("shops")&&!audit.Contains(password)&&!audit.Contains(viewerPw),"world audit is scoped and excludes authentication secrets");
            return new{status="PASS",total=Checks.Count-first,checks=Checks.Skip(first).ToArray(),syntheticOnly=true,isolatedDatabaseNames=created.ToArray(),fixturesDeletedOnExit=true,actualDirectSql=true,actualLoopbackHttp=true,existingGameDatabasesReadOrChanged=false,gameProcessesExecuted=false,liveSql2014Tested=false};
        }
        finally
        {
            SqlConnection.ClearAllPools();foreach(string name in created.AsEnumerable().Reverse()){ContentFixtureName(name,tag);await ContentExec("master","ALTER DATABASE "+ContentQuote(name)+" SET SINGLE_USER WITH ROLLBACK IMMEDIATE;DROP DATABASE "+ContentQuote(name));}
            if(loginCreated){if(!login.EndsWith(tag,StringComparison.Ordinal))throw new Exception("Unsafe world fixture cleanup");await ContentExec("master","DROP LOGIN "+ContentQuote(login));}
            Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE",oldMode);
        }
    }

    static async Task WorldMigration(string root,ApiClient owner,string admin,WebSettings settings)
    {
        string credential=await WorldRows(admin,"SELECT PasswordHash,SecurityStamp FROM dbo.AdminUsers WHERE UserName='qa_world_owner'");
        await WorldDropResourceChecks(admin);await ContentExec(admin,"ALTER TABLE dbo.ContentBackups ADD CHECK(Resource IN('items','npcs'));ALTER TABLE dbo.ContentBackups ADD CONSTRAINT WorldFixtureUnrelated CHECK(DefinitionId>0)");
        string id=Guid.NewGuid().ToString("N");await ContentExec(admin,"INSERT dbo.ContentBackups(BackupId,Resource,DefinitionId,Actor,Reason,BeforeJson,AfterJson,BeforeHash,AfterHash,ChangedFieldsJson) VALUES(@id,'items',11001,'qa_world_owner',N'Legacy fixture','{}','{}',@h,@h,'[]')",Db.P("@id",id,SqlDbType.VarChar,32),Db.P("@h",new string('0',64),SqlDbType.VarChar,64));
        string backup=await WorldRows(admin,"SELECT * FROM dbo.ContentBackups");var old=await owner.Send("/api/admin/content/spawns/70001");Check(!old["backupAvailable"]!.GetValue<bool>(),"legacy unnamed Resource CHECK makes world data readonly");
        await Denied(()=>ContentChange(owner,"spawns",70001,old,new(){["npc_n1"]="5"}),503,"legacy CHECK blocks world writes until explicit migration");
        string sql=File.ReadAllText(Path.Combine(root,"web-admin/sql/ContentSchema.sql"));await ContentExec(admin,sql);await ContentExec(admin,sql);
        bool available=(await owner.Send("/api/admin/content/shops/70001"))["backupAvailable"]!.GetValue<bool>();
        if(!available)
        {
            using var c=await new Db(settings).Open();using var diagnostic=Db.Cmd(c,"SELECT name,definition,is_disabled,is_not_trusted FROM "+ContentQuote(admin)+".sys.check_constraints WHERE parent_object_id=(SELECT object_id FROM "+ContentQuote(admin)+".sys.tables WHERE name='ContentBackups')");
            Console.WriteLine("World fixture constraint visibility: "+JsonSerializer.Serialize(await Db.Rows(diagnostic)));
            Console.WriteLine("World fixture admin constraint state: "+await WorldRows(admin,"SELECT name,definition,is_disabled,is_not_trusted FROM sys.check_constraints WHERE parent_object_id=OBJECT_ID('dbo.ContentBackups')"));
        }
        Check(available,"explicit idempotent migration enables world snapshots");
        Check(await WorldRows(admin,"SELECT * FROM dbo.ContentBackups")==backup&&await WorldRows(admin,"SELECT PasswordHash,SecurityStamp FROM dbo.AdminUsers WHERE UserName='qa_world_owner'")==credential,"migration preserves legacy snapshots and owner credentials");
        Check((await WorldRows(admin,"SELECT name FROM sys.check_constraints WHERE name='WorldFixtureUnrelated'")).Contains("WorldFixtureUnrelated"),"migration preserves unrelated CHECK constraints");
        await WorldDropResourceChecks(admin);await ContentExec(admin,"ALTER TABLE dbo.ContentBackups ADD CHECK(Resource<>'forbidden')");string drift=await WorldRows(admin,"SELECT name,definition,is_disabled,is_not_trusted FROM sys.check_constraints WHERE parent_object_id=OBJECT_ID('dbo.ContentBackups') ORDER BY name");
        bool refused=false;try{await ContentExec(admin,sql);}catch(SqlException){refused=true;}
        Check(refused&&await WorldRows(admin,"SELECT name,definition,is_disabled,is_not_trusted FROM sys.check_constraints WHERE parent_object_id=OBJECT_ID('dbo.ContentBackups') ORDER BY name")==drift,"unknown Resource CHECK is rejected without partially dropping constraints");
        await WorldDropResourceChecks(admin);await ContentExec(admin,"ALTER TABLE dbo.ContentBackups ADD CHECK(Resource IN('items','npcs'))");await ContentExec(admin,sql);
    }

    static async Task WorldReferences(ApiClient owner,string game,string admin)
    {
        foreach(var (kind,table,change,reset,field,value,label) in new[]{
            ("spawns","NpcPos","map=32","map=1","npc_n1","5","missing map"),
            ("spawns","NpcPos","city=3","city=1","npc_n1","5","map/city mismatch"),
            ("spawns","NpcPos","npc_id1=10103","npc_id1=10101","npc_n1","5","missing NPC definition"),
            ("spawns","NpcPos","npc_storeid=999","npc_storeid=500","npc_n1","5","missing NPC store"),
            ("shops","StoreItem","itemid=12345","itemid=11001","maxstored","25","missing shop item"),
            ("shops","StoreItem","storeid=999","storeid=500","maxstored","25","missing shop owner")})
        {
            string key=table=="NpcPos"?"posindex":"aindex";await ContentExec(game,$"UPDATE dbo.{table} SET {change} WHERE {key}=70001");
            try{string before=await WorldSnapshot(game,table,70001);long count=await ContentCount(admin,"ContentBackups");var state=await owner.Send($"/api/admin/content/{kind}/70001");await WorldReject(()=>ContentChange(owner,kind,70001,state,new(){[field]=value}),label+" reference rejected");Check(await WorldSnapshot(game,table,70001)==before&&await ContentCount(admin,"ContentBackups")==count,label+" refusal is atomic");}
            finally{await ContentExec(game,$"UPDATE dbo.{table} SET {reset} WHERE {key}=70001");}
        }
    }

    static async Task WorldNativeEdges(ApiClient owner,string game,string admin)
    {
        var shop=await owner.Send("/api/admin/content/shops/70001");string original=await WorldSnapshot(game,"StoreItem",70001);
        var edit=await ContentChange(owner,"shops",70001,shop,new(){["maxstored"]="0"});var zero=await owner.Send("/api/admin/content/shops/70001");
        bool preserves=ContentNumber(zero["row"]!["maxstored"]!)==0&&ContentNumber(zero["row"]!["stored"]!)==5&&zero["row"]!["sold_money"]!.ToString()=="9007199254740993";
        await ContentRestore(owner,zero,edit["backupId"]!.ToString());Check(preserves&&await WorldSnapshot(game,"StoreItem",70001)==original,"zero cap preserves stock/money and restores exact shop row");
        var spawn=await owner.Send("/api/admin/content/spawns/70001");original=await WorldSnapshot(game,"NpcPos",70001);
        edit=await ContentChange(owner,"spawns",70001,spawn,new(){["npc_n1"]="255"});var boundary=await owner.Send("/api/admin/content/spawns/70001");
        bool admitted=ContentNumber(boundary["row"]!["npc_n1"]!)==255;await ContentRestore(owner,boundary,edit["backupId"]!.ToString());
        Check(admitted&&await WorldSnapshot(game,"NpcPos",70001)==original,"maximum proven byte-progress count255 round trips without wrapping");
        await ContentExec(game,"UPDATE dbo.NpcPos SET npc_n1=256 WHERE posindex=70001");
        var unsafeLegacy=await owner.Send("/api/admin/content/spawns/70001");edit=await ContentChange(owner,"spawns",70001,unsafeLegacy,new(){["npc_n1"]="4"});
        var repaired=await owner.Send("/api/admin/content/spawns/70001");string safeRow=await WorldSnapshot(game,"NpcPos",70001);long backups=await ContentCount(admin,"ContentBackups");
        await Denied(()=>ContentRestore(owner,repaired,edit["backupId"]!.ToString()),409,"unsafe legacy count256 cannot be restored after a safe repair");
        Check(await WorldSnapshot(game,"NpcPos",70001)==safeRow&&ContentNumber(repaired["row"]!["npc_n1"]!)==4&&await ContentCount(admin,"ContentBackups")==backups,"unsafe world restore rolls back row and backup atomically");
    }

    static async Task WorldAtomic(ApiClient owner,string game,string admin)
    {
        var state=await owner.Send("/api/admin/content/spawns/70001");string before=await WorldSnapshot(game,"NpcPos",70001);long backups=await ContentCount(admin,"ContentBackups"),audit=await ContentCount(admin,"AdminAuditLog");
        await ContentExec(admin,"CREATE TRIGGER dbo.WorldFixtureAuditFailure ON dbo.AdminAuditLog AFTER INSERT AS BEGIN RAISERROR('Synthetic world audit failure',16,1);ROLLBACK TRANSACTION;END");
        try{await Denied(()=>ContentChange(owner,"spawns",70001,state,new(){["npc_n1"]="6"}),503,"world audit failure aborts write");}finally{await ContentExec(admin,"DROP TRIGGER dbo.WorldFixtureAuditFailure");}
        Check(await WorldSnapshot(game,"NpcPos",70001)==before&&await ContentCount(admin,"ContentBackups")==backups&&await ContentCount(admin,"AdminAuditLog")==audit,"failed world transaction leaves no row/backup/audit partial update");
        var results=await Task.WhenAll(Enumerable.Range(0,2).Select(async n=>{try{await ContentChange(owner,"spawns",70001,state,new(){["npc_n1"]=(6+n).ToString(CultureInfo.InvariantCulture)});return 200;}catch(ApiException e){return e.Status;}}));
        Check(results.Count(n=>n==200)==1&&results.Count(n=>n==409)==1&&await ContentCount(admin,"ContentBackups")==backups+1,"concurrent same-token world changes commit exactly once");
    }

    static async Task WorldHttp(string root,WebSettings settings,string password,string viewerPw,string game,string tag)
    {
        string exe=Path.Combine(root,".staging/gm-world-web/Nage9WebAdmin.exe");if(!File.Exists(exe))throw new Exception("Latest staged world backend is missing");
        string work=Path.Combine(root,".staging/gm-world-http-"+tag);Directory.CreateDirectory(work);var portProbe=new TcpListener(IPAddress.Loopback,0);portProbe.Start();int port=((IPEndPoint)portProbe.LocalEndpoint).Port;portProbe.Stop();string address="http://127.0.0.1:"+port;
        var local=JsonSerializer.Deserialize<WebSettings>(JsonSerializer.Serialize(settings))!;local.ListenUrl=local.PublicOrigin=address;local.ServerRoot=Path.Combine(work,"NoGameServer");local.Validate();string config=Path.Combine(work,"settings.json");await File.WriteAllTextAsync(config,JsonSerializer.Serialize(local));
        var psi=new ProcessStartInfo(exe){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};psi.ArgumentList.Add("--config");psi.ArgumentList.Add(config);psi.Environment["NAGEWEB_TEST_MODE"]="1";
        using var process=Process.Start(psi)??throw new Exception("World HTTP fixture failed to start");Task<string> stdout=process.StandardOutput.ReadToEndAsync(),stderr=process.StandardError.ReadToEndAsync();
        try
        {
            using var owner=new ApiClient(address);bool ready=false;for(int n=0;n<40;n++){if(process.HasExited)break;try{await owner.Send("/api/public/info");ready=true;break;}catch(HttpRequestException){await Task.Delay(250);}}
            Check(ready,"latest staged backend starts with isolated world databases on loopback");await Denied(()=>owner.Send("/api/admin/content/shops"),401,"HTTP world catalog requires login");await owner.Login("qa_world_owner",password);
            foreach(var (kind,table,field,value) in new[]{("spawns","NpcPos","npc_n1","8"),("shops","StoreItem","maxstored","28")})
            {
                var state=await owner.Send($"/api/admin/content/{kind}/70001");string before=await WorldSnapshot(game,table,70001);var edit=await ContentChange(owner,kind,70001,state,new(){[field]=value});var after=await owner.Send($"/api/admin/content/{kind}/70001");Check(after["row"]![field]!.ToString()==value,"actual HTTP world PATCH: "+kind);await ContentRestore(owner,after,edit["backupId"]!.ToString());Check(await WorldSnapshot(game,table,70001)==before,"actual HTTP world restore: "+kind);
            }
            using var viewer=new ApiClient(address);await viewer.Login("qa_world_viewer",viewerPw);var shop=await owner.Send("/api/admin/content/shops/70001");await Denied(()=>ContentChange(viewer,"shops",70001,shop,new(){["maxstored"]="28"}),403,"actual HTTP viewer cannot bypass owner-only world mutation");
        }
        finally{if(!process.HasExited){process.Kill();await process.WaitForExitAsync();}await File.WriteAllTextAsync(Path.Combine(work,"server-stdout.log"),await stdout);await File.WriteAllTextAsync(Path.Combine(work,"server-stderr.log"),await stderr);}
    }
    static async Task WorldDropResourceChecks(string admin)
    {using var c=await ContentOpen(admin);using var q=Db.Cmd(c,"SELECT name FROM sys.check_constraints WHERE parent_object_id=OBJECT_ID('dbo.ContentBackups') AND definition LIKE '%Resource%'");var names=new List<string>();using(var r=await q.ExecuteReaderAsync())while(await r.ReadAsync())names.Add(r.GetString(0));foreach(string name in names)await ContentExec(admin,"ALTER TABLE dbo.ContentBackups DROP CONSTRAINT "+ContentQuote(name));}
    static async Task<string> WorldRows(string database,string sql)
    {using var c=await ContentOpen(database);using var q=Db.Cmd(c,sql);return JsonSerializer.Serialize(await Db.Rows(q));}
    static Task<string> WorldSnapshot(string database,string table,int id)
    {string key=table switch{"NpcPos"=>"posindex","StoreItem"=>"aindex",_=>throw new Exception("Unsafe world snapshot table")};return WorldRows(database,"SELECT * FROM dbo."+ContentQuote(table)+" WHERE "+ContentQuote(key)+"="+id.ToString(CultureInfo.InvariantCulture));}
    static async Task WorldReject(Func<Task> action,string label)
    {try{await action();throw new Exception("Unexpected allowed world request: "+label);}catch(ApiException e){Check(e.Status is 400 or 409,label+(e.Status is 400 or 409?"":" (HTTP "+e.Status+")"));}}
}
