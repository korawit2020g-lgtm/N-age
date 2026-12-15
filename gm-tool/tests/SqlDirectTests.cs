using System.Data.SqlClient;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;
using NageWeb;

internal static partial class Program
{
    static async Task ProbePcProfile(string path,string output)
    {
        ConfigStore.PathName=Path.GetFullPath(path);var p=ConfigStore.Load();p.Validate();var secrets=ConfigStore.Secrets(p);
        if(p.Authentication=="SqlPassword"&&secrets.SqlPassword=="")throw new InvalidOperationException("No saved SQL credential; no connection attempted.");
        var connected=await SqlConnectionService.Connect(p,secrets.SqlPassword,secrets.WindowsPassword);
        var owners=await connected.db.Query($"SELECT UserName FROM {connected.db.W}AdminUsers WHERE Enabled=1 AND Role='owner' ORDER BY Id");
        GameState state;
        try{state=await Task.Run(connected.guard.Check).WaitAsync(TimeSpan.FromSeconds(12));}
        catch(TimeoutException){state=new(false,true,"ตรวจสถานะ WMI ข้ามเครื่องหมดเวลา ต้องตรวจบัญชี Windows และการเชื่อมต่อ WMI ของเซิร์ฟเวอร์");}
        var result=new{sqlConnected=true,host=p.Host,port=p.Port,owners=owners.Select(x=>x["UserName"]!.ToString()).ToArray(),windowsProcessStateKnown=state.Known,gameRunning=state.Running,gameStatus=state.Message,sqlWritesPerformed=false};
        File.WriteAllText(output,JsonSerializer.Serialize(result,new JsonSerializerOptions{WriteIndented=true}));Console.WriteLine(JsonSerializer.Serialize(result));
    }
    static async Task ExportDisplayCatalog(string path,string output)
    {
        ConfigStore.PathName=Path.GetFullPath(path);var p=ConfigStore.Load();p.Validate();var secrets=ConfigStore.Secrets(p);
        if(p.Authentication=="SqlPassword"&&secrets.SqlPassword=="")throw new InvalidOperationException("No saved SQL credential; no connection attempted.");
        using var c=new SqlConnection(p.ConnectionString(secrets.SqlPassword,p.GameDatabase));await c.OpenAsync();
        async Task<object> Read(string sql){using var q=Db.Cmd(c,sql);return await Db.Rows(q);}
        var result=new{maps=await Read("SELECT mid,mapname FROM dbo.mapprop ORDER BY mid"),items=await Read("SELECT ItemID,ItemName,item_part,catag FROM dbo.iteminfo ORDER BY ItemID"),martial=await Read("SELECT Spact_No AS id,Name AS name FROM dbo.SpMsInfo ORDER BY Spact_No"),brandish=await Read("SELECT Spact_No AS id,Name AS name FROM dbo.SpBrInfo ORDER BY Spact_No"),chakra=await Read("SELECT EspCesAct_No AS id,EspCesName AS name FROM dbo.EspCesAct ORDER BY EspCesAct_No"),prana=await Read("SELECT EspPesAct_No AS id,EspPesName AS name FROM dbo.EspPesAct ORDER BY EspPesAct_No")};
        File.WriteAllText(output,JsonSerializer.Serialize(result,new JsonSerializerOptions{WriteIndented=true,Encoder=System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping}));Console.WriteLine("Display catalogs exported read-only; no game or member data changed.");
    }
    static async Task PrepareSavedSchema(string path)
    {
        ConfigStore.PathName=Path.GetFullPath(path);var p=ConfigStore.Load();p.Validate();var secrets=ConfigStore.Secrets(p);
        if(p.Authentication=="SqlPassword"&&secrets.SqlPassword=="")throw new InvalidOperationException("No saved SQL credential; no schema changes attempted.");
        await SqlConnectionService.PrepareSchema(p,secrets.SqlPassword);await ProbeSavedConfig(path);
    }
    static async Task ProbeSavedConfig(string path)
    {
        ConfigStore.PathName=Path.GetFullPath(path);var p=ConfigStore.Load();p.Validate();var secrets=ConfigStore.Secrets(p);
        if(p.Authentication=="SqlPassword"&&secrets.SqlPassword=="")throw new InvalidOperationException("No saved SQL credential for this endpoint; no connection attempted.");
        try{var result=await SqlConnectionService.Probe(p,secrets.SqlPassword);Console.WriteLine(JsonSerializer.Serialize(new{status="CONNECTED_READ_ONLY",host=p.Host,port=p.Port,result.Machine,result.Instance,result.Version,result.GameDatabase,result.MemberDatabase,result.AdminDatabase,result.AdminReady}));}
        catch(SqlException e){Console.WriteLine(JsonSerializer.Serialize(new{status="FAILED",number=e.Number,error=SqlConnectionService.Error(e)}));Environment.ExitCode=2;}
    }
    static async Task<object> RunDirect(string root)
    {
        Environment.SetEnvironmentVariable("NAGEWEB_TEST_MODE","1");
        var state=JsonNode.Parse(File.ReadAllText(Path.Combine(root,".staging/web-qa-state.json")))!;
        directSettings=JsonSerializer.Deserialize<WebSettings>(File.ReadAllText(state["Settings"]!.ToString()))!;directSettings.Validate();directSettings.TestGameState="stopped";
        Check(directSettings.Testing&&directSettings.TestSqlLogin.StartsWith("CodexWebTest_App_")&&directSettings.GameDatabase.StartsWith("CodexWebTest_Game_"),"direct SQL uses isolated database clones and restricted SQL principal");
        TestProfiles(root);
        Check(GameProcessGuard.IsGameProcess("[23]map_ServerMap.exe")&&GameProcessGuard.IsGameProcess("[31]npc_cv_f02.exe")&&GameProcessGuard.IsGameProcess("SYSTEM_SERVER.EXE"),"process guard recognizes core processes and maps/NPCs case-insensitively");
        Check(!GameProcessGuard.IsGameProcess("Nage9-GMTool.exe")&&!GameProcessGuard.IsGameProcess("sqlservr.exe"),"GMTool and SQL service are not mistaken for game processes");
        Check(GameProcessGuard.Assess("SERVER-A","SERVER-B",[] ) is {Known:false,Running:true},"a different Windows host never proves the SQL host stopped");
        Check(GameProcessGuard.Assess("SERVER-A","server-a",["explorer.exe"]) is {Known:true,Running:false},"matching host with no game processes reports stopped");
        Check(GameProcessGuard.Assess("SERVER-A","SERVER-A",["[1]map_borbon.exe"]) is {Known:true,Running:true},"running map prevents offline-only operations");
        var localGuard=new GameProcessGuard(Environment.MachineName,"localhost","","");
        Check(localGuard.Check().Known,"local SQL host process enumeration succeeds without remote credentials");
        var wrongGuard=new GameProcessGuard("CodexNonexistentHost","localhost","","");
        Check(wrongGuard.Check() is {Known:false,Running:true},"actual WMI host mismatch fails closed");
        Sql(root,"DELETE {ADMIN}.dbo.AdminUsers;DELETE {GAME}.dbo.proditem WHERE ownerid=900004;UPDATE {GAME}.dbo.CharInfo SET Str=100,Exp=1000,iitem_=0x"+new string('0',2160)+",titem_=0x"+new string('0',1440)+",baseskill=0,pskill=0x"+new string('0',64)+" WHERE charPropID=900004");
        string ownerPassword=Convert.ToHexString(RandomNumberGenerator.GetBytes(24));
        Check(await SqlConnectionService.InitializeForTest(directSettings,"qa_sqldirect",ownerPassword),"standalone setup creates first GMTool owner without a web service");
        var initialOwner=Sql(root,"SELECT UserName,PasswordHash FROM {ADMIN}.dbo.AdminUsers WHERE UserName='qa_sqldirect'")[0]!.ToJsonString();
        Sql(root,"DROP TABLE {ADMIN}.dbo.PackedBackups;UPDATE {ADMIN}.dbo.WebSchemaInfo SET Version=1 WHERE Id=1");
        Check(!await SqlConnectionService.InitializeForTest(directSettings,"unused_owner",ownerPassword),"standalone setup upgrades schema 1 to 2 when an owner already exists");
        Check(Sql(root,"SELECT UserName,PasswordHash FROM {ADMIN}.dbo.AdminUsers WHERE UserName='qa_sqldirect'")[0]!.ToJsonString()==initialOwner&&Sql(root,"SELECT Version FROM {ADMIN}.dbo.WebSchemaInfo")[0]!["Version"]!.GetValue<int>()==2,"standalone upgrade preserves original owner hash and creates packed backups");
        Sql(root,"USE {ADMIN};GRANT SELECT,INSERT ON dbo.PackedBackups TO NageWebApp");
        api=new ApiClient(directSettings);
        Check(api.IsDirectSql,"native ApiClient selects direct SQL transport without HTTP");
        await Denied(()=>api.Send("/api/admin/characters"),401,"SQL transport rejects unauthenticated reads");
        await Denied(()=>api.Login("qa_sqldirect","wrong-password"),401,"SQL connection alone does not bypass GMTool owner login");
        await api.Login("qa_sqldirect",ownerPassword);
        Check(api.IsOwner&&api.CanEdit&&api.Testing,"direct SQL authenticates existing hashed owner account");
        Check((await api.Send("/api/admin/status"))["gameStateKnown"]!.GetValue<bool>(),"direct SQL dashboard includes verified game state");
        Check((await api.Send("/api/admin/accounts")).AsArray().Count>0,"direct SQL reads original-format player accounts");
        Check((await api.Send("/api/admin/maps")).AsArray().Count>0,"direct SQL reads map catalog");
        Check((await api.Send("/api/admin/characters?q=WebQA")).AsArray().Count==1,"direct SQL search finds only the synthetic fixture");
        var original=Sql(root,"SELECT charPropID,Lv,Exp,money,bankmoney FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004 ORDER BY charPropID");string others=Fingerprint(original);
        var character=await api.Send("/api/admin/characters/900004");
        await api.Send("/api/admin/characters/900004","PATCH",new{group="stats",editToken=character["editToken"]!.ToString(),values=new{Exp="9007199254740993",Str="345"},reason="Direct SQL exact bigint fixture edit"});
        var updated=await api.Send("/api/admin/characters/900004");
        Check(updated["Exp"]!.ToString()=="9007199254740993"&&updated["Str"]!.GetValue<int>()==345,"direct SQL preserves exact 64-bit EXP and selected stats");
        await Denied(()=>api.Send("/api/admin/characters/900004","PATCH",new{group="money",editToken=character["editToken"]!.ToString(),values=new{money="999"},reason="Direct SQL stale write rejection"}),409,"direct SQL enforces optimistic concurrency");
        await api.Send("/api/admin/characters/900004","PATCH",new{group="money",editToken=updated["editToken"]!.ToString(),values=new{money="54321"},reason="Direct SQL fixture money update"});
        Check((await api.Send("/api/admin/characters/900004"))["money"]!.GetValue<int>()==54321,"direct SQL saves wallet changes");
        Check(Fingerprint(Sql(root,"SELECT charPropID,Lv,Exp,money,bankmoney FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004 ORDER BY charPropID"))==others,"direct scalar edits leave all other characters unchanged");
        var gms=(await api.Send("/api/admin/gms")).AsArray();string gmName="gm"+Guid.NewGuid().ToString("N")[..7];
        await api.Send("/api/admin/gms","POST",new{login=gmName,password="QaSQL123",templateId=gms[0]!["mpropid"]!.GetValue<int>(),reason="Direct SQL create copied template GM"});
        var gm=(await api.Send("/api/admin/gms")).AsArray().Single(r=>r!["mlogin_id"]!.ToString()==gmName)!;
        Check(gm["mpropid"]!.GetValue<int>()<100000&&gm["mlogin_pw"]==null,"direct SQL GM creation preserves native ID range and hides game passwords");
        await api.Send("/api/admin/gms/"+gm["mpropid"],"PATCH",new{login=gmName,password="QaSQL456",templateId=0,editToken=gm["editToken"]!.ToString(),reason="Direct SQL fixture GM password update"});
        gm=(await api.Send("/api/admin/gms")).AsArray().Single(r=>r!["mlogin_id"]!.ToString()==gmName)!;
        await api.Send("/api/admin/gms/"+gm["mpropid"],"DELETE",new{login=gmName,templateId=0,editToken=gm["editToken"]!.ToString(),reason="Direct SQL delete synthetic GM only"});
        Check(!(await api.Send("/api/admin/gms")).AsArray().Any(r=>r!["mlogin_id"]!.ToString()==gmName),"direct SQL GM update and delete commit with audit");
        string viewerPassword=Convert.ToHexString(RandomNumberGenerator.GetBytes(20));
        await api.Send("/api/admin/users","POST",new{userName="qa_toolviewer",password=viewerPassword,role="viewer",enabled=true,reason="Direct SQL least privilege viewer test"});
        using(var viewer=new ApiClient(directSettings))
        {
            await viewer.Login("qa_toolviewer",viewerPassword);Check(!viewer.IsOwner&&!viewer.CanEdit,"direct SQL exposes viewer capability flags");
            await Denied(()=>viewer.Send("/api/admin/gms"),403,"direct SQL viewer cannot read native GM accounts");
            await Denied(()=>viewer.Send("/api/admin/characters/900004","PATCH",new{group="money",editToken=updated["editToken"]!.ToString(),values=new{money="1"},reason="Viewer must never write this fixture"}),403,"direct SQL viewer cannot mutate scalar character fields");
            await viewer.Logout();await Denied(()=>viewer.Send("/api/admin/me"),401,"direct SQL logout clears authenticated session");
        }
        string currentOwnerId=(await api.Send("/api/admin/users")).AsArray().Single(r=>r!["UserName"]!.ToString()=="qa_sqldirect")!["Id"]!.ToString();
        await Denied(()=>api.Send("/api/admin/users/"+currentOwnerId,"PATCH",new{userName="qa_sqldirect",password="",role="viewer",enabled=true,reason="Do not demote current owner"}),409,"current owner cannot demote themselves in SQL Direct");
        using(var c=await new Db(directSettings).Open())
        {
            bool denied=false;try{using var q=Db.Cmd(c,$"EXEC {new Db(directSettings).G}SetChrValue");await q.ExecuteNonQueryAsync();}catch(SqlException e){denied=e.Number==229;}
            Check(denied,"direct SQL principal cannot execute dangerous native SetChrValue");
            var probe=await SqlConnectionService.ProbeForTest(c,new ConnectionProfile{GameDatabase=directSettings.GameDatabase,MemberDatabase=directSettings.MemberDatabase,AdminDatabase=directSettings.AdminDatabase,Authentication="Windows",Host="localhost"});
            Check(probe.AdminReady&&probe.Machine.Length>0,"SQL connection probe validates selected game/member/admin databases and physical host");
        }
        await PackedTests(root,"",viewerPassword);
        var audit=(await api.Send("/api/admin/audit")).AsArray();
        Check(audit.Any(r=>r!["Ip"]!.ToString().StartsWith("sql-direct:"))&&!audit.ToJsonString().Contains(ownerPassword)&&!audit.ToJsonString().Contains(viewerPassword)&&!audit.ToJsonString().Contains("QaSQL456"),"direct SQL audit identifies desktop origin and excludes all passwords");
        Sql(root,"UPDATE {ADMIN}.dbo.AdminUsers SET SecurityStamp='qa-revoked' WHERE UserName='qa_sqldirect'");
        await Denied(()=>api.Send("/api/admin/me"),401,"direct SQL rechecks security stamp and revokes active session");
        return new{status="PASS",version="3.0.0",total=Checks.Count,checks=Checks,transport="Direct SQL, no HTTP server",restrictedSqlPrincipal=true,originalDatabasesChanged=false,productionSql2014Tested=false,productionTcpPortVerified=false,remoteWmiTested=false,localProcessGuardTested=true,dpapiRoundTripTested=true};
    }
    static void TestProfiles(string root)
    {
        var valid=new ConnectionProfile{Host="127.0.0.1",SqlUser="qa_login",Encrypt=false};
        foreach(var invalid in new[]{valid with{Host="127.0.0.1;Password=unsafe"},valid with{Port=0},valid with{Port=65536},valid with{GameDatabase="NAGE];DROP DATABASE x"},valid with{AdminDatabase="NAGE"},valid with{Authentication="Other"},valid with{Host="140.99.98.145",Encrypt=false},valid with{GameHost=@"wrong\instance"}})
        {bool blocked=false;try{invalid.Validate();}catch(ArgumentException){blocked=true;}Check(blocked,"invalid or unsafe SQL config rejected: "+Checks.Count);}
        string password="Qa_SQL;='!$()"+Guid.NewGuid().ToString("N"),winPassword="Qa_WIN_"+Guid.NewGuid().ToString("N");
        var b=new SqlConnectionStringBuilder(valid.ConnectionString(password,"NAGE"));
        Check(b.DataSource=="tcp:127.0.0.1,1290"&&b.Password==password&&!b.PersistSecurityInfo&&!b.Pooling,"SQL config uses requested port 1290 and escapes special password characters");
        Check(new SqlConnectionStringBuilder((valid with{Port=15333,Authentication="Windows"}).ConnectionString("ignored","NAGE")).IntegratedSecurity,"Windows SQL authentication supported without SQL password");
        string previous=ConfigStore.PathName;var p=valid with{RememberSqlPassword=true,RememberWindowsPassword=true,WindowsUser=@"QA\Test"};
        ConfigStore.PathName=Path.Combine(root,".staging/config-test-"+p.ProfileId+".json");
        try
        {
            ConfigStore.SaveSecrets(p,password,winPassword);ConfigStore.Save(p);
            var loaded=ConfigStore.Load();var s=ConfigStore.Secrets(loaded);
            Check(s.SqlPassword==password&&s.WindowsPassword==winPassword,"Windows DPAPI restores optional SQL and Windows credentials for current user");
            Check(!File.ReadAllText(ConfigStore.PathName).Contains(password)&&!File.ReadAllText(ConfigStore.SecretFile(p)).Contains(password)&&!File.ReadAllText(ConfigStore.SecretFile(p)).Contains(winPassword),"neither GMToolConfig nor secret vault contains plaintext passwords");
            Check(ConfigStore.Secrets(p with{Host="localhost"}).SqlPassword=="","stored SQL credential is not reused for a changed endpoint");
            Check(ConfigStore.Secrets(p with{GameHost="other-host"}).WindowsPassword=="","stored Windows credential is not reused for another game host");
            ConfigStore.SaveSecrets(p with{RememberSqlPassword=false,RememberWindowsPassword=false},"","");
            Check(!File.Exists(ConfigStore.SecretFile(p)),"disabling password memory removes only this generated profile's vault");
        }
        finally{if(File.Exists(ConfigStore.PathName))File.Delete(ConfigStore.PathName);ConfigStore.PathName=previous;}
    }
}
