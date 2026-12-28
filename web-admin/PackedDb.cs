using System.Data;
using System.Data.SqlClient;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageWeb;
public sealed partial class Db
{
    sealed record PackedRow(int Id,string Name,int Used,int Level,int Class,Dictionary<string,byte[]> Fields)
    {
        public string Token=>Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes($"{Id}:{Used}:{Level}:{Class}:"+PackedCodec.Hash(Fields))));
        public Dictionary<string,byte[]> Scope(string scope)=>(scope=="inventory"?new[]{"iitem_","titem_"}:scope=="equipment"?new[]{"eitem_","hitem_"}:scope=="skills"?new[]{"cskill","pskill","_skpoint"}:throw new ApiError(400,"หมวดสำรองไม่ถูกต้อง")).ToDictionary(k=>k,k=>Fields[k]);
    }
    const string PackedColumns="charPropID,charName,used,Lv,baseskill,skpoint,hitem_,eitem_,iitem_,titem_,cskill,pskill";
    async Task<PackedRow> ReadPacked(int id,SqlConnection c,SqlTransaction? tx=null)
    {
        using var q=Cmd(c,$"SELECT {PackedColumns} FROM {G}CharInfo "+(tx==null?"":"WITH(UPDLOCK,HOLDLOCK) ")+"WHERE charPropID=@id",tx,P("@id",id,SqlDbType.Int));
        using var r=await q.ExecuteReaderAsync();if(!await r.ReadAsync())throw new ApiError(404,"ไม่พบตัวละคร");
        var fields=new Dictionary<string,byte[]>();foreach(string name in new[]{"hitem_","eitem_","iitem_","titem_","cskill","pskill"}){if(r[name] is not byte[] b)throw new ApiError(409,"ข้อมูล binary ไม่ครบ");fields[name]=b;}
        fields["_skpoint"]=[Convert.ToByte(r["skpoint"])];PackedCodec.Validate(fields);
        var row=new PackedRow(id,((string)r["charName"]).TrimEnd(),Convert.ToInt32(r["used"]),Convert.ToInt32(r["Lv"]),Convert.ToInt32(r["baseskill"]),fields);
        if(await r.ReadAsync())throw new ApiError(409,"รหัสตัวละครซ้ำ");return row;
    }
    public async Task<List<Dictionary<string,object?>>> ItemCatalog(string q)
    {
        var raw = (q ?? "").Trim();
        var clip = raw[..Math.Min(64, raw.Length)];
        List<Dictionary<string,object?>> rows;
        if (System.Text.RegularExpressions.Regex.IsMatch(clip, @"[\u0E00-\u0E7F]"))
        {
            var ids = ThaiItemNames.SearchIds(clip, 100);
            if (ids.Length == 0) return [];
            var ps = ids.Select((id, n) => P("@ti" + n, id, SqlDbType.Int)).ToArray();
            rows = await Query($"SELECT TOP 100 ItemID,ItemName,durability,maxcount,item_part,catag FROM {G}iteminfo WHERE ItemID IN (" + string.Join(',', ps.Select(p => p.ParameterName)) + ") ORDER BY ItemID", ps);
        }
        else
        {
            rows = await Query($"SELECT TOP 100 ItemID,ItemName,durability,maxcount,item_part,catag FROM {G}iteminfo WHERE ItemName LIKE @q ESCAPE '~' OR CONVERT(varchar(16),ItemID)=@id ORDER BY ItemID", P("@q", Like(clip), SqlDbType.NVarChar, 150), P("@id", clip, SqlDbType.VarChar, 64));
        }
        foreach (var r in rows) r["ItemName"] = ThaiItemNames.Resolve(Convert.ToInt32(r["ItemID"]), r["ItemName"]?.ToString());
        return rows;
    }
    public async Task<List<Dictionary<string,object?>>> ItemCatalogBatch(string text)
    {
        var ids=new List<int>();
        foreach(string part in (text??"").Split(',',StringSplitOptions.RemoveEmptyEntries))
            if(!int.TryParse(part,System.Globalization.NumberStyles.None,System.Globalization.CultureInfo.InvariantCulture,out int id)||id<1||id>65535)throw new ApiError(400,"รหัสไอเทมไม่ถูกต้อง");
            else if(!ids.Contains(id))ids.Add(id);
        if(ids.Count==0)return [];
        if(ids.Count>100)throw new ApiError(400,"ค้นหาได้ครั้งละไม่เกิน 100 รหัส");
        var ps=ids.Select((id,n)=>P("@i"+n,id,SqlDbType.Int)).ToArray();
        return await Query($"SELECT ItemID,ItemName,durability,maxcount,item_part,catag FROM {G}iteminfo WHERE ItemID IN ("+string.Join(',',ps.Select(p=>p.ParameterName))+") ORDER BY ItemID",ps);
    }
    // Name search deliberately stays NVarChar: game name columns are char/Chinese_PRC_CI_AS while the
    // connection's default (Admin DB) collation may differ (e.g. Thai_CI_AS). A VarChar parameter is
    // encoded with the connection code page and loses CJK text, so it would never match (verified on QA copies).
    async Task<Dictionary<string,object?>> ItemDefinition(int id,SqlConnection c,SqlTransaction? tx)
    {
        if(id<1||id>65535)throw new ApiError(400,"รหัสไอเทมอยู่นอกช่วง");
        using var q=Cmd(c,$"SELECT ItemID,ItemName,durability,maxcount FROM {G}iteminfo WHERE ItemID=@id",tx,P("@id",id,SqlDbType.Int));
        var rows=await Rows(q);if(rows.Count!=1)throw new ApiError(400,"ไม่พบรหัสไอเทมที่ไม่ซ้ำในตารางของเซิร์ฟเวอร์");
        if(rows[0]["maxcount"]==null||rows[0]["durability"]==null)throw new ApiError(409,"ค่าความทนทานหรือจำนวนซ้อนสูงสุดของไอเทมนี้เป็น NULL ใน iteminfo กรุณาแก้ค่าต้นแบบก่อน จึงไม่เดาค่าเป็น 0");
        double max=Convert.ToDouble(rows[0]["maxcount"]),dur=Convert.ToDouble(rows[0]["durability"]);
        if(max<1||max>255||max!=Math.Truncate(max)||dur<0||dur>32767||dur!=Math.Truncate(dur))throw new ApiError(400,"ค่าตั้งต้นไอเทมไม่ตรงกับช่วงที่ native server รองรับ");
        return rows[0];
    }
    async Task<(bool Ready,bool AccountOnline,string Reason)> EvaluateOfflineDeleteGuard(int charId,SqlConnection c,SqlTransaction? tx)
    {
        if(!s.GameRunning())return (true,false,"");
        var ids=await AccountIds(c,tx,charId);
        if(ids.Count!=1)return (false,false,"ยังยืนยันบัญชีเจ้าของไม่ได้ ต้องหยุดเซิร์ฟเวอร์เกมก่อนลบไอเท็มของตัวละครนี้");
        using(var sessions=Cmd(c,$"SELECT propid FROM {M}LoginTable "+(tx==null?"":"WITH(TABLOCKX,HOLDLOCK)"),tx))
        {
            var online=await Rows(sessions);
            if(online.Any(x=>Convert.ToInt32(x["propid"])==ids[0]))
                return (false,true,"บัญชีนี้ออนไลน์อยู่ ให้ผู้เล่นออกจากเกมก่อนแล้วรอ 30 วินาที");
        }
        using var settled=Cmd(c,$"SELECT glogin,glogout,DATEDIFF(second,glogout,GETDATE()) AS elapsed FROM {G}CharInfo WHERE charPropID=@id",tx,P("@id",charId,SqlDbType.Int));
        using var r=await settled.ExecuteReaderAsync();
        if(!await r.ReadAsync())return (false,false,"ไม่พบตัวละคร");
        var glogin=r["glogin"] as DateTime?;
        var glogout=r["glogout"] as DateTime?;
        if(glogout is null||(glogin is not null&&glogin>glogout))
            return (false,true,"ตัวละครยังอยู่ในสถานะเข้าเกม ให้ออกจากเกมก่อนแล้วรอ 30 วินาที");
        int elapsed=r["elapsed"] is DBNull?0:Convert.ToInt32(r["elapsed"]);
        if(elapsed<30)
        {
            int wait=Math.Max(1,30-elapsed);
            return (false,false,$"ตัวละครเพิ่งออกจากเกม กรุณารออีก {wait} วินาที แล้วกดรีเฟรชก่อนลบไอเท็ม");
        }
        return (true,false,"");
    }
    async Task<object> InventoryView(PackedRow row,SqlConnection c)
    {
        var guard=await EvaluateOfflineDeleteGuard(row.Id,c,null);
        var ids=new HashSet<int>();foreach(var a in PackedCodec.Areas.Values)for(int i=0;i<a.slots;i++){int id=PackedCodec.Word(row.Fields[a.column],i*60);if(id!=0)ids.Add(id);}
        var names=new Dictionary<int,string>();
        if(ids.Count>0)
        {
            var ps=ids.Select((id,n)=>P("@i"+n,id,SqlDbType.Int)).ToArray();
            using var q=Cmd(c,$"SELECT ItemID,ItemName FROM {G}iteminfo WHERE ItemID IN ("+string.Join(',',ps.Select(p=>p.ParameterName))+")",null,ps);
            foreach(var r in await Rows(q))
            {
                int iid = Convert.ToInt32(r["ItemID"]);
                names.TryAdd(iid, ThaiItemNames.Resolve(iid, r["ItemName"]?.ToString()));
            }
        }
        var areas=new List<object>();
        foreach(var (key,a) in PackedCodec.Areas)
        {
            var slots=new List<object>();var data=row.Fields[a.column];
            for(int i=0;i<a.slots;i++)
            {
                int o=i*60,id=PackedCodec.Word(data,o);
                slots.Add(new{slot=i,itemId=id,name=id==0?"":names.GetValueOrDefault(id,"ไม่พบชื่อใน iteminfo"),serial=PackedCodec.Dword(data,o+2).ToString(CultureInfo.InvariantCulture),durability=PackedCodec.Word(data,o+8),count=PackedCodec.Word(data,o+56),maxCount=PackedCodec.Word(data,o+58),empty=id==0});
            }
            areas.Add(new{key,writable=key is "inventory" or "warehouse",deletable=true,slots});
        }
        return new{characterId=row.Id,name=row.Name,editToken=row.Token,gameRunning=s.GameRunning(),offlineReady=guard.Ready,accountOnline=guard.AccountOnline,offlineReason=guard.Reason,areas};
    }
    public async Task<object> Inventory(int id){using var c=await Open();return await InventoryView(await ReadPacked(id,c),c);}
    async Task<List<Dictionary<string,object?>>> BasicLevels(SqlConnection c,SqlTransaction? tx=null)
    {
        var sql=string.Join(" UNION ALL ",PackedCodec.BasicTables.Select((t,i)=>$"SELECT {i} AS skill,{(i is 4 or 5?"lv":"level")} AS level,exp FROM {G}{t} WHERE {(i is 4 or 5?"lv":"level")} BETWEEN 0 AND 100"));
        using var q=Cmd(c,sql+" ORDER BY skill,level",tx);return await Rows(q);
    }
    async Task<List<Dictionary<string,object?>>> SpecialDefinitions(int baseSkill,SqlConnection c,SqlTransaction? tx=null)
    {
        string? sql=baseSkill switch
        {
            0 or 2=>$"SELECT Spact_No AS id,Name AS name,Max_Spact_PT AS maxPoints,need_sk_lv AS needSkillLevel FROM {G}{(baseSkill==0?"SpMsInfo":"SpBrInfo")}",
            6 or 7=>$"SELECT {(baseSkill==6?"EspCesAct_No":"EspPesAct_No")} AS id,{(baseSkill==6?"EspCesName":"EspPesName")} AS name,maxSpactPt AS maxPoints,need_skill_lv AS needSkillLevel FROM {G}{(baseSkill==6?"EspCesAct":"EspPesAct")}",
            _=>null
        };
        if(sql==null)return [];
        using var q=Cmd(c,sql+" ORDER BY id",tx);var rows=await Rows(q);
        return rows.Where(r=>Convert.ToInt32(r["id"]) is >=1 and <=29).ToList();
    }
    async Task<object> SkillsView(PackedRow row,SqlConnection c)
    {
        var levels=await BasicLevels(c);var basic=new List<object>();
        for(int i=0;i<8;i++)
        {
            uint exp=PackedCodec.Dword(row.Fields["cskill"],i*4);var list=levels.Where(x=>Convert.ToInt32(x["skill"])==i).ToList();
            basic.Add(new{index=i,name=PackedCodec.BasicNames[i],exp=exp.ToString(CultureInfo.InvariantCulture),level=list.Where(x=>Convert.ToInt64(x["exp"])<=exp).Select(x=>Convert.ToInt32(x["level"])).DefaultIfEmpty(0).Max(),levels=list});
        }
        var special=await SpecialDefinitions(row.Class,c);foreach(var r in special)r["points"]=row.Fields["pskill"][Convert.ToInt32(r["id"])-1];
        return new{characterId=row.Id,name=row.Name,baseSkill=row.Class,editToken=row.Token,gameRunning=s.GameRunning(),availablePoints=row.Fields["_skpoint"][0],basic,special};
    }
    public async Task<object> Skills(int id){using var c=await Open();return await SkillsView(await ReadPacked(id,c),c);}
    async Task ExclusivePacked(SqlConnection c,SqlTransaction tx)
    {
        using var q=Cmd(c,"DECLARE @r int;EXEC @r=sys.sp_getapplock @Resource=N'NageWeb.Packed',@LockMode='Exclusive',@LockOwner='Transaction',@LockTimeout=5000;SELECT @r",tx);
        if(Convert.ToInt32(await q.ExecuteScalarAsync())<0)throw new ApiError(409,"มีผู้ดูแลกำลังแก้ข้อมูล กรุณาลองใหม่");
        if(s.GameRunning())throw new ApiError(409,"หยุดโปรแกรมเกมทั้งหมดก่อนแก้ไอเทม คลัง หรือสกิล แล้วเปิดเกมใหม่หลังบันทึก");
        using var l=Cmd(c,$"SELECT propid FROM {M}LoginTable WITH(TABLOCKX,HOLDLOCK)",tx);await Rows(l);
    }
    static void MatchToken(PackedRow row,string? token)
    { if(!CryptographicOperations.FixedTimeEquals(Encoding.ASCII.GetBytes(row.Token),Encoding.ASCII.GetBytes(token??"")))throw new ApiError(409,"ข้อมูลเปลี่ยนแล้ว กรุณาโหลดใหม่");if(row.Used!=1)throw new ApiError(409,"ตัวละครไม่ได้อยู่ในสถานะใช้งาน"); }
    async Task<string> SavePacked(SqlConnection c,SqlTransaction tx,PackedRow row,string scope,Dictionary<string,byte[]> before,Actor actor,string action,string reason,string? restoredFrom=null,bool allowWhileGameRunning=false)
    {
        var after=row.Scope(scope);if(PackedCodec.Hash(before)==PackedCodec.Hash(after))throw new ApiError(400,"ยังไม่มีข้อมูลเปลี่ยนแปลง");
        var ps=new List<SqlParameter>{P("@id",row.Id,SqlDbType.Int)};var set=new List<string>();
        foreach(var (key,b) in after)
        {
            if(before[key].SequenceEqual(b))continue;
            string column=key=="_skpoint"?"skpoint":key;
            string parameter="@v"+ps.Count;set.Add("["+column+"]="+parameter);
            ps.Add(key=="_skpoint"?P(parameter,b[0],SqlDbType.TinyInt):P(parameter,b,SqlDbType.Binary,b.Length));
        }
        using(var q=Cmd(c,$"UPDATE {G}CharInfo SET "+string.Join(',',set)+" WHERE charPropID=@id",tx,ps.ToArray()))if(await q.ExecuteNonQueryAsync()!=1)throw new ApiError(409,"จำนวนตัวละครไม่ถูกต้อง");
        string backupId=Guid.NewGuid().ToString("N");
        using(var b=Cmd(c,$"INSERT {W}PackedBackups(BackupId,CharId,Scope,Actor,Reason,BeforeJson,AfterHash,RestoredFrom,CreatedUtc) VALUES(@b,@id,@scope,@actor,@reason,@json,@hash,@from,GETUTCDATE())",tx,P("@b",backupId,SqlDbType.VarChar,32),P("@id",row.Id,SqlDbType.Int),P("@scope",scope,SqlDbType.VarChar,16),P("@actor",actor.Name,SqlDbType.VarChar,32),P("@reason",reason,SqlDbType.NVarChar,250),P("@json",PackedCodec.Snapshot(before),SqlDbType.NVarChar,-1),P("@hash",PackedCodec.Hash(after),SqlDbType.VarChar,64),P("@from",restoredFrom,SqlDbType.VarChar,32)))await b.ExecuteNonQueryAsync();
        await Audit(c,tx,actor,action,row.Id.ToString(),reason,new{scope,hash=PackedCodec.Hash(before),data=PackedSummary(scope,before)},new{scope,hash=PackedCodec.Hash(after),data=PackedSummary(scope,after),backupId,restoredFrom});
        if(!allowWhileGameRunning&&s.GameRunning())throw new ApiError(409,"เกมเริ่มทำงานระหว่างแก้ จึงยกเลิกทั้งรายการ");return backupId;
    }
    static object PackedSummary(string scope,Dictionary<string,byte[]> fields)
    {
        if(scope=="skills")return new{basicExp=Enumerable.Range(0,8).ToDictionary(i=>PackedCodec.BasicNames[i],i=>PackedCodec.Dword(fields["cskill"],i*4).ToString(CultureInfo.InvariantCulture)),points=Enumerable.Range(1,29).Where(i=>fields["pskill"][i-1]!=0).ToDictionary(i=>i.ToString(),i=>(int)fields["pskill"][i-1]),availablePoints=fields["_skpoint"][0]};
        var items=new List<object>();foreach(var (column,b) in fields){string areaName=column switch{"iitem_"=>"inventory","titem_"=>"warehouse","eitem_"=>"equipment","hitem_"=>"hand",_=>column};for(int i=0;i<b.Length/60;i++)if(PackedCodec.Word(b,i*60)!=0)items.Add(new{area=areaName,slot=i+1,itemId=PackedCodec.Word(b,i*60),serial=PackedCodec.Dword(b,i*60+2).ToString(CultureInfo.InvariantCulture),count=PackedCodec.Word(b,i*60+56),durability=PackedCodec.Word(b,i*60+8)});}return items;
    }
    static (string column,int slots) WritableArea(string? area)
    {if(area is not("inventory" or "warehouse"))throw new ApiError(400,"เลือกกระเป๋าหรือคลังส่วนตัว");return PackedCodec.Areas[area];}
    static void Slot(int slot,int count){if(slot<0||slot>=count)throw new ApiError(400,"หมายเลขช่องไม่ถูกต้อง");}
    public async Task<string> ChangeInventory(int id,InventoryChange r,Actor actor)
    {
        if(r.Operation=="delete")
        {
            var res=await DeleteInventoryItems(id,new InventoryDeleteRequest([new InventoryDeleteItem(r.Area,r.Slot,r.ItemId)],r.EditToken,r.Reason),actor);
            return (string)res.GetType().GetProperty("backupId")!.GetValue(res)!;
        }
        Reason(r.Reason);var area=WritableArea(r.Area);using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await ExclusivePacked(c,tx);var row=await ReadPacked(id,c,tx);MatchToken(row,r.EditToken);var before=row.Scope("inventory").ToDictionary(x=>x.Key,x=>x.Value.ToArray());var data=row.Fields[area.column];
            if(r.Operation=="grant")
            {
                var def=await ItemDefinition(r.ItemId,c,tx);int max=Convert.ToInt32(def["maxcount"]),dur=Convert.ToInt32(def["durability"]);
                if(r.Count<1||r.Count>5000)throw new ApiError(400,"จำนวนเสกต้องอยู่ระหว่าง 1–5000");
                // Empty slot rule (same as delete/edit/move): itemId==0. A grant overwrites all 60 bytes,
                // so stale non-zero bytes left in a zero-itemId legacy slot are cleared, not preserved.
                int stacks=(r.Count+max-1)/max;var free=Enumerable.Range(0,area.slots).Where(i=>PackedCodec.Word(data,i*60)==0).ToList();
                if(r.Slot!=-1){Slot(r.Slot,area.slots);free=free.Where(i=>i>=r.Slot).ToList();if(!free.Contains(r.Slot))throw new ApiError(409,"ช่องปลายทางมีข้อมูลอยู่");}
                if(free.Count<stacks)throw new ApiError(409,"ช่องว่างไม่พอ ไม่มีการเสกของบางส่วน");
                using var lockq=Cmd(c,$"SELECT ISNULL(MAX(prodid),@min) FROM {G}proditem WITH(TABLOCKX,HOLDLOCK) WHERE prodid>@min AND prodid<@max",tx,P("@min",r.ItemId*30000,SqlDbType.Int),P("@max",r.ItemId*30000+30000,SqlDbType.Int));
                int serial=Convert.ToInt32(await lockq.ExecuteScalarAsync());
                // Legacy saves can contain instances missing from proditem. Reserve
                // beyond those serials too, while all packed mutations are serialized.
                using(var all=Cmd(c,$"SELECT hitem_,eitem_,iitem_,titem_ FROM {G}CharInfo WITH(HOLDLOCK)",tx))
                using(var reader=await all.ExecuteReaderAsync())while(await reader.ReadAsync())for(int n=0;n<4;n++)if(reader[n] is byte[] b)foreach(uint v in PackedCodec.Serials([b]))if(v>r.ItemId*30000L&&v<r.ItemId*30000L+30000)serial=Math.Max(serial,(int)v);
                using(var map=Cmd(c,$"SELECT prodID FROM {G}mapitem WHERE prodID>@min AND prodID<@max",tx,P("@min",r.ItemId*30000,SqlDbType.Int),P("@max",r.ItemId*30000+30000,SqlDbType.Int)))foreach(var m in await Rows(map))serial=Math.Max(serial,Convert.ToInt32(m["prodID"]));
                if((long)serial+stacks>=r.ItemId*30000L+30000)throw new ApiError(409,"ช่วง serial ไอเทมนี้เต็ม");
                int left=r.Count;
                foreach(int i in free.Take(stacks))
                {
                    int count=Math.Min(left,max);left-=count;serial++;
                    using var ins=Cmd(c,$"INSERT {G}proditem(itemid,prodid,ownerid,dura,gettime) VALUES(@iid,@serial,@id,@dur,GETDATE())",tx,P("@iid",r.ItemId,SqlDbType.Int),P("@serial",serial,SqlDbType.Int),P("@id",id,SqlDbType.Int),P("@dur",dur,SqlDbType.Int));await ins.ExecuteNonQueryAsync();
                    PackedCodec.Item(r.ItemId,serial,count,max,dur).CopyTo(data,i*60);
                }
            }
            else
            {
                Slot(r.Slot,area.slots);int offset=r.Slot*60,itemId=PackedCodec.Word(data,offset);if(itemId==0)throw new ApiError(409,"ช่องต้นทางไม่มีไอเทม");
                if(r.Operation=="edit")
                {
                    var def=await ItemDefinition(itemId,c,tx);int max=Convert.ToInt32(def["maxcount"]),dur=Convert.ToInt32(def["durability"]);
                    if(r.Count<1||r.Count>max||r.Durability is null||r.Durability<0||r.Durability>dur)throw new ApiError(400,"จำนวนหรือความทนทานเกินค่าของไอเทม");
                    PackedCodec.Word(data,offset+8,r.Durability.Value);PackedCodec.Word(data,offset+56,r.Count);PackedCodec.Word(data,offset+58,max);
                }
                else if(r.Operation=="move")
                {
                    var dest=WritableArea(r.DestinationArea);Slot(r.DestinationSlot,dest.slots);
                    if(dest.column==area.column&&r.Slot==r.DestinationSlot)throw new ApiError(400,"ต้นทางและปลายทางเป็นช่องเดียวกัน");
                    var other=row.Fields[dest.column];byte[] temp=other.AsSpan(r.DestinationSlot*60,60).ToArray();
                    data.AsSpan(offset,60).CopyTo(other.AsSpan(r.DestinationSlot*60,60));temp.CopyTo(data,offset);
                }
                else throw new ApiError(400,"คำสั่งไอเทมไม่ถูกต้อง");
            }
            string backup=await SavePacked(c,tx,row,"inventory",before,actor,"inventory."+r.Operation,r.Reason.Trim());tx.Commit();return backup;
        }catch{try{tx.Rollback();}catch{}throw;}
    }
    public async Task<object> DeleteInventoryItems(int id,InventoryDeleteRequest r,Actor actor)
    {
        Reason(r.Reason);
        if(r.Items==null||r.Items.Count<1||r.Items.Count>40)throw new ApiError(400,"กรุณาเลือกไอเท็มที่ต้องการลบ 1–40 ช่อง");
        var seen=new HashSet<string>(StringComparer.Ordinal);
        foreach(var it in r.Items)
        {
            if(string.IsNullOrEmpty(it.Area)||!PackedCodec.Areas.TryGetValue(it.Area,out var meta))
                throw new ApiError(400,"หมวดไอเท็มไม่ถูกต้อง");
            Slot(it.Slot,meta.slots);
            if(!seen.Add(it.Area+":"+it.Slot))
                throw new ApiError(400,"พบช่องไอเท็มซ้ำในรายการลบ");
        }
        using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            using(var lk=Cmd(c,"DECLARE @r int;EXEC @r=sys.sp_getapplock @Resource=N'NageWeb.Packed',@LockMode='Exclusive',@LockOwner='Transaction',@LockTimeout=5000;SELECT @r",tx))
            {
                if(Convert.ToInt32(await lk.ExecuteScalarAsync())<0)throw new ApiError(409,"มีผู้ดูแลกำลังแก้ข้อมูล กรุณาลองใหม่");
            }
            if(s.GameRunning())
            {
                var guard=await EvaluateOfflineDeleteGuard(id,c,tx);
                if(!guard.Ready)throw new ApiError(409,guard.Reason);
            }
            var row=await ReadPacked(id,c,tx);MatchToken(row,r.EditToken);
            bool touchInv=r.Items.Any(x=>x.Area is "inventory" or "warehouse");
            bool touchEq=r.Items.Any(x=>x.Area is "equipment" or "hand");
            var beforeInv=touchInv?row.Scope("inventory").ToDictionary(x=>x.Key,x=>x.Value.ToArray()):null;
            var beforeEq=touchEq?row.Scope("equipment").ToDictionary(x=>x.Key,x=>x.Value.ToArray()):null;
            var deleted=new List<object>(r.Items.Count);
            foreach(var it in r.Items)
            {
                var meta=PackedCodec.Areas[it.Area];
                var data=row.Fields[meta.column];
                int offset=it.Slot*60;
                int itemId=PackedCodec.Word(data,offset);
                if(itemId==0)throw new ApiError(409,$"ไม่พบไอเท็มใน {it.Area} ช่อง #{it.Slot+1}");
                if(it.ExpectedItemId>0&&itemId!=it.ExpectedItemId)
                    throw new ApiError(409,$"ไอเท็มใน {it.Area} ช่อง #{it.Slot+1} เปลี่ยนไปแล้ว กรุณารีเฟรชหน้า");
                deleted.Add(new
                {
                    area=it.Area,
                    slot=it.Slot+1,
                    itemId,
                    serial=PackedCodec.Dword(data,offset+2).ToString(CultureInfo.InvariantCulture),
                    count=PackedCodec.Word(data,offset+56),
                    durability=PackedCodec.Word(data,offset+8)
                });
                Array.Clear(data,offset,60);
            }
            string action=r.Items.Count>1?"inventory.delete_batch":"inventory.delete";
            var backupIds=new List<string>();
            if(beforeInv!=null)backupIds.Add(await SavePacked(c,tx,row,"inventory",beforeInv,actor,action,r.Reason.Trim(),null,allowWhileGameRunning:true));
            if(beforeEq!=null)backupIds.Add(await SavePacked(c,tx,row,"equipment",beforeEq,actor,action,r.Reason.Trim(),null,allowWhileGameRunning:true));
            tx.Commit();
            return new
            {
                message=$"ลบไอเท็ม {deleted.Count} ชิ้นและสำรองข้อมูลแล้ว",
                deletedCount=deleted.Count,
                backupId=backupIds[0],
                backupIds,
                deleted
            };
        }catch{try{tx.Rollback();}catch{}throw;}
    }
    public async Task<string> ChangeSkills(int id,SkillChange r,Actor actor)
    {
        Reason(r.Reason);if(r.BasicExp==null||r.Points==null||r.BasicExp.Count>8||r.Points.Count>29)throw new ApiError(400,"ข้อมูลสกิลไม่ถูกต้อง");
        using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await ExclusivePacked(c,tx);var row=await ReadPacked(id,c,tx);MatchToken(row,r.EditToken);var before=row.Scope("skills").ToDictionary(x=>x.Key,x=>x.Value.ToArray());
            foreach(var (key,value) in r.BasicExp)
            {
                if(!int.TryParse(key,NumberStyles.None,CultureInfo.InvariantCulture,out int index)||index<0||index>=8||!int.TryParse(value,NumberStyles.None,CultureInfo.InvariantCulture,out int exp)||exp<0)throw new ApiError(400,"EXP สกิลต้องเป็นจำนวนเต็ม 0–2147483647 และช่อง 0–7");
                PackedCodec.Dword(row.Fields["cskill"],index*4,(uint)exp);
            }
            var definitions=await SpecialDefinitions(row.Class,c,tx);
            foreach(var (key,value) in r.Points)
            {
                if(!int.TryParse(key,NumberStyles.None,CultureInfo.InvariantCulture,out int skill)||skill<1||skill>29)throw new ApiError(400,"รหัสสกิลไม่ถูกต้อง");
                var matches=definitions.Where(d=>Convert.ToInt32(d["id"])==skill).ToList();
                if(matches.Count!=1||value<0||value>Convert.ToInt32(matches[0]["maxPoints"])||value>255)throw new ApiError(400,"สกิลไม่ตรงสายหรือแต้มเกินค่าที่กำหนด");
                row.Fields["pskill"][skill-1]=(byte)value;
            }
            if(r.AvailablePoints is int points){if(points<0||points>255)throw new ApiError(400,"แต้มคงเหลือต้องอยู่ระหว่าง 0–255");row.Fields["_skpoint"][0]=(byte)points;}
            string backup=await SavePacked(c,tx,row,"skills",before,actor,"skills.update",r.Reason.Trim());tx.Commit();return backup;
        }catch{try{tx.Rollback();}catch{}throw;}
    }
    public Task<List<Dictionary<string,object?>>> PackedBackups(int id,string? scope=null)
    {
        if(scope!=null&&scope is not("inventory" or "equipment" or "skills"))throw new ApiError(400,"หมวดสำรองไม่ถูกต้อง");
        return Query($"SELECT TOP 100 BackupId,Scope,Actor,Reason,CreatedUtc,RestoredFrom FROM {W}PackedBackups WHERE CharId=@id"+(scope==null?"":" AND Scope=@scope")+" ORDER BY CreatedUtc DESC,BackupId",P("@id",id,SqlDbType.Int),P("@scope",scope,SqlDbType.VarChar,16));
    }
    public async Task<string> RestorePacked(int id,PackedRestore r,Actor actor)
    {
        Reason(r.Reason);if(!Regex.IsMatch(r.BackupId??"","\\A[a-f0-9]{32}\\z"))throw new ApiError(400,"รหัสสำรองไม่ถูกต้อง");
        using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await ExclusivePacked(c,tx);var row=await ReadPacked(id,c,tx);MatchToken(row,r.EditToken);
            using var q=Cmd(c,$"SELECT Scope,BeforeJson,AfterHash FROM {W}PackedBackups WITH(HOLDLOCK) WHERE BackupId=@b AND CharId=@id",tx,P("@b",r.BackupId,SqlDbType.VarChar,32),P("@id",id,SqlDbType.Int));
            var list=await Rows(q);if(list.Count!=1)throw new ApiError(404,"ไม่พบสำรองของตัวละครนี้");if(list[0]["Scope"] is not ("inventory" or "equipment" or "skills")||list[0]["BeforeJson"] is not string beforeJson||list[0]["AfterHash"] is not string afterHash)throw new ApiError(409,"รูปแบบสำรองไม่ถูกต้อง");string scope=(string)list[0]["Scope"]!;var before=row.Scope(scope).ToDictionary(x=>x.Key,x=>x.Value.ToArray());
            if(PackedCodec.Hash(before)!=afterHash)throw new ApiError(409,"ข้อมูลเปลี่ยนหลังรายการนี้ ต้องคืนรายการล่าสุดในหมวดเดียวกันก่อน");
            var restore=PackedCodec.ReadSnapshot(beforeJson);
            if(restore.Count!=before.Count||restore.Any(x=>!before.ContainsKey(x.Key)||x.Value.Length!=before[x.Key].Length))throw new ApiError(409,"รูปแบบสำรองไม่ตรงกับชุดนี้");
            foreach(var x in restore)row.Fields[x.Key]=x.Value;
            if(scope=="inventory")
            {
                var added=PackedCodec.Serials(restore.Values);added.ExceptWith(PackedCodec.Serials(before.Values));
                if(PackedCodec.Serials([row.Fields["hitem_"],row.Fields["eitem_"]]).Overlaps(added))throw new ApiError(409,"serial ในสำรองอยู่ในมือหรืออุปกรณ์แล้ว");
                await PreventRestoredDuplicates(c,tx,id,before,restore);
            }
            else if(scope=="equipment")
            {
                var added=PackedCodec.Serials(restore.Values);added.ExceptWith(PackedCodec.Serials(before.Values));
                if(PackedCodec.Serials([row.Fields["iitem_"],row.Fields["titem_"]]).Overlaps(added))throw new ApiError(409,"serial ในสำรองอยู่ในกระเป๋าหรือคลังแล้ว");
                await PreventRestoredDuplicates(c,tx,id,before,restore);
            }
            string backup=await SavePacked(c,tx,row,scope,before,actor,"packed.restore",r.Reason.Trim(),r.BackupId);tx.Commit();return backup;
        }catch{try{tx.Rollback();}catch{}throw;}
    }
    async Task PreventRestoredDuplicates(SqlConnection c,SqlTransaction tx,int id,Dictionary<string,byte[]> before,Dictionary<string,byte[]> after)
    {
        var added=PackedCodec.Serials(after.Values);added.ExceptWith(PackedCodec.Serials(before.Values));if(added.Count==0)return;
        using var q=Cmd(c,$"SELECT hitem_,eitem_,iitem_,titem_ FROM {G}CharInfo WITH(HOLDLOCK) WHERE charPropID<>@id",tx,P("@id",id,SqlDbType.Int));
        using(var reader=await q.ExecuteReaderAsync())while(await reader.ReadAsync())for(int n=0;n<4;n++)if(reader[n] is byte[] b&&PackedCodec.Serials([b]).Overlaps(added))throw new ApiError(409,"serial ในสำรองอยู่กับตัวละครอื่นแล้ว จึงไม่สร้างของซ้ำ");
        using var map=Cmd(c,$"SELECT prodID FROM {G}mapitem WHERE prodID>0",tx);foreach(var r in await Rows(map))if(added.Contains(Convert.ToUInt32(r["prodID"])))throw new ApiError(409,"serial ในสำรองอยู่บนแผนที่แล้ว");
    }
}
