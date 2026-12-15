using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Security.Cryptography;
using System.Buffers.Binary;
using NageGmTool;

internal static partial class Program
{
    static JsonArray Sql(string root,string text)
    {
        var psi=new ProcessStartInfo(@"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe"){UseShellExecute=false,CreateNoWindow=true,RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true};
        foreach(string arg in new[]{"-NoProfile","-ExecutionPolicy","Bypass","-File",Path.Combine(root,"web-admin/tests/Sql-QA.ps1")})psi.ArgumentList.Add(arg);
        using var p=Process.Start(psi)!;p.StandardInput.Write(JsonSerializer.Serialize(new{Sql=text}));p.StandardInput.Close();string output=p.StandardOutput.ReadToEnd(),error=p.StandardError.ReadToEnd();p.WaitForExit();if(p.ExitCode!=0)throw new Exception("Isolated SQL test helper: "+error);return JsonNode.Parse(output)!.AsArray();
    }
    static byte[] Bytes(JsonNode node)=>node.AsArray().Select(v=>(byte)v!.GetValue<int>()).ToArray();
    static JsonNode Area(JsonNode state,string key)=>state["areas"]!.AsArray().Single(a=>a!["key"]!.ToString()==key)!;
    static JsonNode Slot(JsonNode state,string key,int index)=>Area(state,key)["slots"]![index]!;
    static async Task<JsonNode> Inventory()=>await api!.Send("/api/admin/characters/900004/inventory");
    static async Task<JsonNode> Skills()=>await api!.Send("/api/admin/characters/900004/skills");
    static Task<JsonNode> ItemChange(JsonNode state,string op,string area="inventory",int slot=-1,int iid=11001,int count=1,int? dura=null,string? dest=null,int destSlot=0,string reason="QA packed inventory transaction")=>api!.Send("/api/admin/characters/900004/inventory","POST",new{operation=op,area,slot,itemId=iid,count,durability=dura,destinationArea=dest,destinationSlot=destSlot,editToken=state["editToken"]!.ToString(),reason});
    static Task<JsonNode> SkillChange(JsonNode state,Dictionary<string,string>? exp=null,Dictionary<string,int>? points=null,int? free=null,string reason="QA packed skill transaction")=>api!.Send("/api/admin/characters/900004/skills","PATCH",new{basicExp=exp??[],points=points??[],availablePoints=free,editToken=state["editToken"]!.ToString(),reason});
    static Task<JsonNode> Restore(JsonNode state,string backup)=>api!.Send("/api/admin/characters/900004/packed-restore","POST",new{backupId=backup,editToken=state["editToken"]!.ToString(),reason="QA restore exact packed snapshot"});
    static string Fingerprint(JsonNode node)=>Convert.ToHexString(SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(node.ToJsonString())));
    static async Task PackedTests(string root,string cer,string viewerPw)
    {
        await api!.RequirePackedFeatures();Check((await api.Send("/api/admin/capabilities"))["version"]!.GetValue<int>()==2,"backend advertises packed feature version 2");
        var others=Sql(root,"SELECT charPropID,hitem_,eitem_,iitem_,titem_,cskill,pskill,skpoint FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004 ORDER BY charPropID");string originalOthers=Fingerprint(others);
        JsonNode inv=await Inventory();Check(Area(inv,"inventory")["slots"]!.AsArray().Count==18&&Area(inv,"warehouse")["slots"]!.AsArray().Count==12&&Area(inv,"equipment")["slots"]!.AsArray().Count==9,"native item layout exposes 18 bag, 12 bank, 9 equipment slots");
        var catalog=(await api.Send("/api/admin/items?q=11001")).AsArray().Single(x=>x!["ItemID"]!.GetValue<int>()==11001)!;Check(catalog["ItemName"]!.ToString().Length>0,"item catalog reads real server IDs and Unicode names");
        var grant=await ItemChange(inv,"grant",count:51);inv=await Inventory();
        var food=Area(inv,"inventory")["slots"]!.AsArray().Where(x=>x!["itemId"]!.GetValue<int>()==11001).ToArray();
        Check(food.Length==2&&food[0]!["count"]!.GetValue<int>()==50&&food[1]!["count"]!.GetValue<int>()==1,"grant divides 51 food into native maxcount stacks 50 and 1");
        Check(food.Select(x=>x!["serial"]!.ToString()).Distinct().Count()==2,"grant allocates distinct instance serials");
        Check(Sql(root,"SELECT COUNT(*) AS N FROM {GAME}.dbo.proditem WHERE ownerid=900004 AND itemid=11001")[0]!["N"]!.GetValue<int>()==2,"each granted stack is recorded in native proditem ledger");
        int foodSlot=food[0]!["slot"]!.GetValue<int>();string foodSerial=food[0]!["serial"]!.ToString();
        await Denied(()=>ItemChange(inv,"grant",count:5000),409,"full-storage grant rejects whole request instead of partial delivery");
        Check((await Inventory())["editToken"]!.ToString()==inv["editToken"]!.ToString(),"failed full-storage grant changes no packed data");
        await Denied(()=>ItemChange(inv,"grant",iid:65535),400,"grant rejects missing item definitions");
        await Denied(()=>ItemChange(inv,"grant",count:0),400,"grant rejects zero quantity");
        await Denied(()=>ItemChange(inv,"grant",area:"equipment"),400,"equipment cannot be overwritten by a bag/bank request");
        var previous=inv;
        await ItemChange(inv,"grant",iid:21001);inv=await Inventory();
        var weapon=Area(inv,"inventory")["slots"]!.AsArray().Single(x=>x!["itemId"]!.GetValue<int>()==21001)!;int weaponSlot=weapon["slot"]!.GetValue<int>();
        Check(weapon["durability"]!.GetValue<int>()==7770&&weapon["count"]!.GetValue<int>()==1,"weapon uses actual server durability and nonstack count");
        await Denied(()=>ItemChange(previous,"grant"),409,"stale inventory token rejects duplicate/resubmitted grant");
        var raw=Sql(root,"SELECT iitem_ FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!;byte[] bag=Bytes(raw["iitem_"]!);
        byte[] nativeWeapon=bag.AsSpan(weaponSlot*60,60).ToArray();
        Check(BinaryPrimitives.ReadUInt16LittleEndian(nativeWeapon)==21001&&BinaryPrimitives.ReadUInt32LittleEndian(nativeWeapon.AsSpan(2))==uint.Parse(weapon["serial"]!.ToString())&&BinaryPrimitives.ReadUInt16LittleEndian(nativeWeapon.AsSpan(8))==7770&&nativeWeapon.AsSpan(10,46).IndexOfAnyExcept((byte)0)<0,"serialized 60-byte item matches native ID, serial, durability and zero-default payload");
        Directory.CreateDirectory(Path.Combine(root,".staging"));File.WriteAllText(Path.Combine(root,".staging/gm-native-codec-fixture.json"),JsonSerializer.Serialize(new{item=Convert.ToBase64String(nativeWeapon),itemId=21001,serial=weapon["serial"]!.ToString(),durability=7770,count=1,maxCount=1}));
        // Nonzero opaque attributes must survive editing and swapping, not be regenerated.
        bag[foodSlot*60+20]=0xa5;bag[foodSlot*60+21]=0x5a;
        Sql(root,"UPDATE {GAME}.dbo.CharInfo SET iitem_=0x"+Convert.ToHexString(bag)+" WHERE charPropID=900004");inv=await Inventory();
        await ItemChange(inv,"edit",slot:foodSlot,count:40,dura:0);inv=await Inventory();
        bag=Bytes(Sql(root,"SELECT iitem_ FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!["iitem_"]!);
        Check(bag[foodSlot*60+20]==0xa5&&bag[foodSlot*60+21]==0x5a&&Slot(inv,"inventory",foodSlot)["serial"]!.ToString()==foodSerial,"count/durability edit preserves opaque properties and instance serial");
        await Denied(()=>ItemChange(inv,"edit",slot:foodSlot,count:51,dura:0),400,"stack edit rejects quantity beyond native catalog limit");
        await Denied(()=>ItemChange(inv,"edit",slot:weaponSlot,count:1,dura:7771),400,"durability edit rejects values above native item default");
        await ItemChange(inv,"move",slot:foodSlot,dest:"warehouse",destSlot:0);inv=await Inventory();
        Check(Slot(inv,"inventory",foodSlot)["empty"]!.GetValue<bool>()&&Slot(inv,"warehouse",0)["serial"]!.ToString()==foodSerial,"move transfers exact instance from bag to warehouse");
        await ItemChange(inv,"move",slot:weaponSlot,dest:"warehouse",destSlot:0);inv=await Inventory();
        Check(Slot(inv,"inventory",weaponSlot)["serial"]!.ToString()==foodSerial&&Slot(inv,"warehouse",0)["itemId"]!.GetValue<int>()==21001,"occupied destination swaps complete item instances");
        var bankBefore=Sql(root,"SELECT titem_ FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!["titem_"]!.ToJsonString();
        var deleted=await ItemChange(inv,"delete",area:"warehouse",slot:0);inv=await Inventory();
        Check(Slot(inv,"warehouse",0)["empty"]!.GetValue<bool>(),"delete clears exactly one complete 60-byte warehouse slot");
        await Restore(inv,deleted["backupId"]!.ToString());inv=await Inventory();
        int otherId=others[0]!["charPropID"]!.GetValue<int>();byte[] otherBag=Bytes(others[0]!["iitem_"]!);
        var parallel=await Task.WhenAll(Enumerable.Range(0,2).Select(async _=>{try{await ItemChange(inv,"grant");return 200;}catch(ApiException e){return e.Status;}}));
        Check(parallel.Count(x=>x==200)==1&&parallel.Count(x=>x==409)==1,"concurrent grants from one snapshot commit once and reject stale duplicate");inv=await Inventory();
        // Native legacy records may be missing from the serial registry.
        var unregistered=otherBag.ToArray();Array.Clear(unregistered,0,60);BinaryPrimitives.WriteUInt16LittleEndian(unregistered,11001);BinaryPrimitives.WriteUInt32LittleEndian(unregistered.AsSpan(2),330030123);BinaryPrimitives.WriteUInt16LittleEndian(unregistered.AsSpan(56),1);BinaryPrimitives.WriteUInt16LittleEndian(unregistered.AsSpan(58),50);
        try
        {
            Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET iitem_=0x{Convert.ToHexString(unregistered)} WHERE charPropID={otherId}");
            await ItemChange(inv,"grant");inv=await Inventory();
            Check(Area(inv,"inventory")["slots"]!.AsArray().Any(x=>x!["serial"]!.ToString()=="330030124"),"allocator skips unregistered legacy serials found in other character blobs");
        }
        finally{Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET iitem_=0x{Convert.ToHexString(otherBag)} WHERE charPropID={otherId}");}
        Check(Sql(root,"SELECT titem_ FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!["titem_"]!.ToJsonString()==bankBefore,"restore returns the exact pre-delete binary warehouse snapshot");
        // A serial moved to another character must not be recreated by restore.
        deleted=await ItemChange(inv,"delete",area:"warehouse",slot:0);inv=await Inventory();
        byte[] modifiedOther=otherBag.ToArray();nativeWeapon.CopyTo(modifiedOther,0);
        try
        {
            Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET iitem_=0x{Convert.ToHexString(modifiedOther)} WHERE charPropID={otherId}");
            await Denied(()=>Restore(inv,deleted["backupId"]!.ToString()),409,"restore refuses serial already held by another character");
        }
        finally{Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET iitem_=0x{Convert.ToHexString(otherBag)} WHERE charPropID={otherId}");}
        await Restore(inv,deleted["backupId"]!.ToString());inv=await Inventory();
        // Failure after item allocation and row update must roll back all three.
        var token=inv["editToken"]!.ToString();int registryCount=Sql(root,"SELECT COUNT(*) AS N FROM {GAME}.dbo.proditem")[0]!["N"]!.GetValue<int>();
        Sql(root,"ALTER TABLE {ADMIN}.dbo.PackedBackups ADD CONSTRAINT CodexWebTest_RejectBackup CHECK(Reason NOT LIKE 'QA rollback%')");
        try{await Denied(()=>ItemChange(inv,"grant",reason:"QA rollback induced backup failure"),503,"backup insertion failure is reported without silent partial grant");}
        finally{Sql(root,"ALTER TABLE {ADMIN}.dbo.PackedBackups DROP CONSTRAINT CodexWebTest_RejectBackup");}
        Check((await Inventory())["editToken"]!.ToString()==token&&Sql(root,"SELECT COUNT(*) AS N FROM {GAME}.dbo.proditem")[0]!["N"]!.GetValue<int>()==registryCount,"grant, ledger and backup share one rollback transaction");
        using(var viewer=directSettings==null?new ApiClient("https://localhost:18443",cer):new ApiClient(directSettings))
        {
            await viewer.Login("qa_toolviewer",viewerPw);Check((await viewer.Send("/api/admin/characters/900004/inventory"))["areas"]!=null,"viewer can inspect inventory without mutation access");
            await Denied(()=>viewer.Send("/api/admin/characters/900004/inventory","POST",new{operation="grant",area="inventory",slot=-1,itemId=11001,count=1,editToken=token,reason="QA forbidden viewer item grant"}),403,"viewer cannot grant items server-side");
            await Denied(()=>viewer.Send("/api/admin/characters/900004/skills","PATCH",new{basicExp=new{ },points=new{ },editToken=token,reason="QA forbidden viewer skill edit"}),403,"viewer cannot edit packed skills server-side");
        }
        var skills=await Skills();Check(skills["basic"]!.AsArray().Count==8&&skills["special"]!.AsArray().Count>0,"skills decode eight basic EXP entries and class-specific special skills");
        var rawSkills=Sql(root,"SELECT cskill,pskill FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!;byte[] cskill=Bytes(rawSkills["cskill"]!),pskill=Bytes(rawSkills["pskill"]!);
        // Mark reserved tails: unrelated bytes must survive a legitimate edit.
        cskill[51]=0x5a;pskill[31]=0xa5;Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET cskill=0x{Convert.ToHexString(cskill)},pskill=0x{Convert.ToHexString(pskill)} WHERE charPropID=900004");skills=await Skills();
        var changed=await SkillChange(skills,new(){["0"]="12345678"},new(){["1"]=5},12);skills=await Skills();
        rawSkills=Sql(root,"SELECT cskill,pskill,skpoint FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!;cskill=Bytes(rawSkills["cskill"]!);pskill=Bytes(rawSkills["pskill"]!);
        Check(BinaryPrimitives.ReadUInt32LittleEndian(cskill)==12345678&&pskill[0]==5&&rawSkills["skpoint"]!.GetValue<int>()==12,"skill update writes little-endian EXP and one-based special point index");
        Check(cskill[51]==0x5a&&pskill[31]==0xa5,"skill update preserves reserved cskill and pskill tail bytes");
        await Denied(()=>SkillChange(skills,new(){["8"]="1"}),400,"basic skill rejects unverified indices outside eight entries");
        await Denied(()=>SkillChange(skills,new(){["0"]="2147483648"}),400,"basic skill rejects signed native EXP overflow");
        await Denied(()=>SkillChange(skills,points:new(){["1"]=255}),400,"special skill rejects points above table limit");
        await Denied(()=>SkillChange(skills,points:new(){["29"]=1}),400,"special skill rejects ID absent for the character class");
        await Denied(()=>SkillChange(skills,free:256),400,"free skill points reject byte overflow");
        var maxExp=skills["basic"]!.AsArray().ToDictionary(x=>x!["index"]!.ToString(),x=>x!["levels"]!.AsArray().OrderBy(l=>l!["level"]!.GetValue<int>()).Last()!["exp"]!.ToString());
        var maxPoints=skills["special"]!.AsArray().ToDictionary(x=>x!["id"]!.ToString(),x=>x!["maxPoints"]!.GetValue<int>());
        await SkillChange(skills,maxExp,maxPoints);skills=await Skills();Check(skills["special"]!.AsArray().All(x=>x!["points"]!.GetValue<int>()==x["maxPoints"]!.GetValue<int>()),"maximum-all action respects individual class skill caps");
        var reset=await SkillChange(skills,points:maxPoints.ToDictionary(x=>x.Key,_=>0));skills=await Skills();
        Check(skills["special"]!.AsArray().All(x=>x!["points"]!.GetValue<int>()==0),"reset-all special skills changes only known point bytes");
        await Denied(()=>Restore(skills,changed["backupId"]!.ToString()),409,"out-of-order restore cannot overwrite later skill edits");
        await Restore(skills,reset["backupId"]!.ToString());skills=await Skills();Check(skills["special"]!.AsArray().All(x=>x!["points"]!.GetValue<int>()==x["maxPoints"]!.GetValue<int>()),"skill restore recovers exact pre-reset allocations");
        foreach(int klass in new[]{0,2,6,7})
        {
            Sql(root,$"UPDATE {{GAME}}.dbo.CharInfo SET baseskill={klass},pskill=0x{new string('0',64)} WHERE charPropID=900004");skills=await Skills();var defs=skills["special"]!.AsArray();Check(defs.Count>0&&defs.Select(x=>x!["id"]!.GetValue<int>()).Distinct().Count()==defs.Count,"special catalog verified for native class "+klass);
            int skillId=defs[0]!["id"]!.GetValue<int>();await SkillChange(skills,points:new(){[skillId.ToString()]=1});
            byte[] b=Bytes(Sql(root,"SELECT pskill FROM {GAME}.dbo.CharInfo WHERE charPropID=900004")[0]!["pskill"]!);Check(b[skillId-1]==1,"special skill writes correct byte for native class "+klass);
        }
        Sql(root,"UPDATE {GAME}.dbo.CharInfo SET baseskill=0,pskill=0x"+new string('0',64)+" WHERE charPropID=900004");
        Check(Fingerprint(Sql(root,"SELECT charPropID,hitem_,eitem_,iitem_,titem_,cskill,pskill,skpoint FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004 ORDER BY charPropID"))==originalOthers,"all original characters retain exact item and skill bytes");
        var backups=(await api.Send("/api/admin/characters/900004/packed-backups")).AsArray();Check(backups.Count>10&&backups.All(x=>x!["BeforeJson"]==null),"backup listing exposes metadata without raw binary payload");
        var scoped=(await api.Send("/api/admin/characters/900004/packed-backups?scope=inventory")).AsArray();Check(scoped.Count>0&&scoped.All(x=>x!["Scope"]!.ToString()=="inventory"),"backup filtering returns only the requested category");
        await Denied(()=>api.Send("/api/admin/characters/900004/packed-backups?scope=invalid"),400,"backup category rejects unrecognized input");
        var readableAudit=(await api.Send("/api/admin/audit")).AsArray();Check(readableAudit.Any(x=>x?["Action"]?.ToString()=="skills.update"&&x["AfterJson"]!.ToString().Contains("basicExp"))&&readableAudit.Any(x=>x?["Action"]?.ToString()=="inventory.grant"&&x["AfterJson"]!.ToString().Contains("durability")),"audit records decoded item and skill values alongside binary backup hashes");
        // Restart only the owned QA web child to emulate the native game running.
        await RestartPackedServer(root,"running");inv=await Inventory();skills=await Skills();
        await Denied(()=>ItemChange(inv,"grant"),409,"running game blocks inventory grants before any write");
        await Denied(()=>SkillChange(skills,new(){["0"]="1"}),409,"running game blocks packed skill writes");
        await Denied(()=>Restore(inv,backups[0]!["BackupId"]!.ToString()),409,"running game blocks binary restore");
        await RestartPackedServer(root,"stopped");
    }
    static async Task RestartPackedServer(string root,string mode)
    {
        if(directSettings!=null){directSettings.TestGameState=mode;return;}
        if(server is {HasExited:false}){server.Kill();await server.WaitForExitAsync();server.Dispose();}
        var state=JsonNode.Parse(File.ReadAllText(Path.Combine(root,".staging/web-qa-state.json")))!;string config=Path.Combine(state["Work"]!.ToString(),"tls-settings.json");
        var settings=JsonNode.Parse(File.ReadAllText(config))!;settings["TestGameState"]=mode;File.WriteAllText(config,settings.ToJsonString());
        var psi=new ProcessStartInfo(Path.Combine(root,"deliverables/Nage9-WebAdmin/app/Nage9WebAdmin.exe")){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};psi.ArgumentList.Add("--config");psi.ArgumentList.Add(config);psi.Environment["NAGEWEB_TEST_MODE"]="1";
        server=Process.Start(psi)!;server.OutputDataReceived+=(_,_)=>{};server.ErrorDataReceived+=(_,_)=>{};server.BeginOutputReadLine();server.BeginErrorReadLine();
        for(int n=0;n<40;n++){try{await api!.Send("/api/public/info");return;}catch(HttpRequestException){await Task.Delay(250);}}
        throw new Exception("Owned test server did not restart");
    }
}
