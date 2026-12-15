using System.Data;
using System.Data.SqlClient;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageWeb;

public sealed record ContentChange(string EditToken, Dictionary<string,string> Values, string Reason);
public sealed record ContentRestore(string BackupId, string EditToken, string Reason);

public sealed partial class Db
{
    sealed record ContentField(string Name,string Label,long Min,long Max,string SqlType,string Evidence);
    sealed record ContentSpec(string Resource,string Table,string Key,string Name,ContentField[] Fields,int MaxId=65535);
    sealed record ContentColumn(int Ordinal,string Name,string SqlType,int Length,int Precision,int Scale,bool Nullable,bool Identity,bool Computed);
    sealed record ContentCell(ContentColumn Column,string? Value,string? TextBytes);
    sealed record ContentSnapshot(int Version,string Resource,int Id,string Table,string Key,List<ContentCell> Cells);
    sealed record ContentRecord(ContentSnapshot Snapshot,string Json,string Hash)
    {
        public Dictionary<string,object?> PublicRow => Snapshot.Cells.ToDictionary(x=>x.Column.Name,ContentPublicValue,StringComparer.Ordinal);
    }
    static readonly ContentSpec ItemContent = new("items","iteminfo","ItemID","ItemName",
    [
        new("durability","ความทนทาน",0,32767,"float","Existing ItemDefinition policy: integral SQL float; native item WORD durability, permitted 0..32767."),
        new("maxcount","จำนวนซ้อนสูงสุด",1,255,"float","Existing ItemDefinition policy: integral SQL float, permitted 1..255; native item count fields are WORDs.")
    ]);
    static readonly ContentSpec NpcContent = new("npcs","npcinfo","propid","e_name",
    [
        new("level","เลเวล",0,65535,"int","GetNpcInfoAll column6 -> raw+1C -> network template+09 uint16; Map reads a WORD."),
        new("ap","พลังโจมตี AP",0,65535,"int","GetNpcInfoAll column11 -> raw+40 -> network template+0F uint16."),
        new("dp","พลังป้องกัน DP",0,65535,"int","GetNpcInfoAll column12 -> raw+44 -> network template+11 uint16."),
        new("hp","HP",0,int.MaxValue,"int","GetNpcInfoAll column13 is SQL_C_LONG int32; network template+13 carries DWORD HP."),
        new("exp","EXP",0,int.MaxValue,"bigint","SQL bigint is read through SQL_C_LONG int32 in GetNpcInfoAll before being zero-extended; do not use the SQL bigint limit.")
    ]);
    static readonly ContentSpec SpawnContent = new("spawns","NpcPos","posindex","posindex",
        Enumerable.Range(1,10).Select(n=>new ContentField("npc_n"+n,"จำนวน NPC ช่อง "+n,0,255,"int",
            "GetNpcPosMapAll -> System 0041A8F0 SQL_C_LONG -> D5D packet DWORD count; NPC 0041A930 compares byte(this+19), increments it once per spawn, so counts above 255 wrap.")).ToArray(),int.MaxValue);
    static readonly ContentSpec ShopContent = new("shops","StoreItem","aindex","itemid",
    [
        new("maxstored","ความจุสินค้า (0 = ปิดรายการ)",0,32767,"int",
            "System NPC-store loader 004292B0 skips maxstored<=0; positive maxstored is narrowed to signed16 and used as a divisor. Preserve stored/sold/restored/keep/accounting.")
    ],int.MaxValue);
    static ContentSpec ContentResource(string resource) => resource switch
    { "items"=>ItemContent,"npcs"=>NpcContent,"spawns"=>SpawnContent,"shops"=>ShopContent,_=>throw new ApiError(400,"หมวดเนื้อหาไม่ถูกต้อง") };
    static string ContentQuote(string identifier)=>"["+identifier.Replace("]","]]",StringComparison.Ordinal)+"]";
    static string ContentHash(string text)=>Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(text)));
    static void ContentOwner(Actor actor)
    { if(actor.Role!="owner")throw new ApiError(403,"เฉพาะ owner จึงแก้เนื้อหาและดูข้อมูลสำรองได้"); }
    void RequireContentStopped()
    { if(s.GameRunning())throw new ApiError(409,"หยุดโปรแกรมเกม N-age ให้ตรวจยืนยันสถานะได้ก่อนแก้ข้อมูลแม่แบบ แล้วเปิดใหม่เพื่อโหลดข้อมูล"); }
    static void ContentId(ContentSpec spec,int id)
    { if(id<1||id>spec.MaxId)throw new ApiError(400,"รหัสแม่แบบอยู่นอกช่วงที่รองรับของ "+spec.Table); }
    static void ContentMatch(string expected,string? actual)
    {
        if(actual==null||actual.Length!=64||!CryptographicOperations.FixedTimeEquals(Encoding.ASCII.GetBytes(expected),Encoding.ASCII.GetBytes(actual)))
            throw new ApiError(409,"ข้อมูลแม่แบบเปลี่ยนแล้ว กรุณาโหลดใหม่ก่อนบันทึก");
    }
    static string ContentSchemaMessage=>"ContentBackups ยังไม่พร้อม กรุณาใช้ อัปเดตตารางเครื่องมือ และอัปเดตสิทธิ์ SQL ตามสคริปต์ Grant ของ GMTool/เว็บด้วย หากมีตารางเดิมอยู่แล้ว ต้องมี CHECK ที่รองรับข้อมูลโลกและ VIEW DEFINITION เฉพาะตาราง ContentBackups";
    static string ContentConstraintText(string text)=>Regex.Replace(text.ToLowerInvariant(),@"[\[\]\(\)\s]","");
    static bool ContentWorldConstraint(string text)=>ContentConstraintText(text) is
        "resourcein'items','npcs','spawns','shops'" or
        "resource='items'orresource='npcs'orresource='spawns'orresource='shops'" or
        "resource='shops'orresource='spawns'orresource='npcs'orresource='items'";
    async Task<bool> ContentBackupAvailable(SqlConnection c,SqlTransaction? tx=null,ContentSpec? spec=null)
    {
        try
        {
            using(var q=Cmd(c,$"SELECT TOP 0 BackupId,Resource,DefinitionId,BeforeJson,AfterJson,BeforeHash,AfterHash,ChangedFieldsJson FROM {W}ContentBackups",tx))
            using(var reader=await q.ExecuteReaderAsync()) { }
            if(spec?.Resource is not ("spawns" or "shops"))return true;
            string sys=ContentQuote(s.AdminDatabase)+".sys.";
            using var check=Cmd(c,$"SELECT cc.definition,cc.is_disabled,cc.is_not_trusted FROM {sys}check_constraints cc JOIN {sys}tables t ON t.object_id=cc.parent_object_id JOIN {sys}schemas sc ON sc.schema_id=t.schema_id WHERE sc.name=N'dbo' AND t.name=N'ContentBackups' AND LOWER(cc.definition) LIKE N'%resource%'",tx);
            int count=0;bool ready=false;
            using(var reader=await check.ExecuteReaderAsync())while(await reader.ReadAsync())
            {count++;ready=!reader.IsDBNull(0)&&ContentWorldConstraint(reader.GetString(0))&&!reader.GetBoolean(1)&&!reader.GetBoolean(2);}
            return count==1&&ready;
        }
        catch(SqlException e) when(e.Number is 208 or 229) { return false; }
    }
    async Task RequireContentBackups(SqlConnection c,SqlTransaction? tx=null,ContentSpec? spec=null)
    { if(!await ContentBackupAvailable(c,tx,spec))throw new ApiError(503,ContentSchemaMessage); }
    async Task ExclusiveContent(SqlConnection c,SqlTransaction tx)
    {
        using var q=Cmd(c,"DECLARE @r int;EXEC @r=sys.sp_getapplock @Resource=N'NageWeb.Content',@LockMode='Exclusive',@LockOwner='Transaction',@LockTimeout=5000;SELECT @r",tx);
        if(Convert.ToInt32(await q.ExecuteScalarAsync())<0)throw new ApiError(409,"มีผู้ดูแลกำลังแก้แม่แบบ กรุณาลองใหม่");
        RequireContentStopped();
    }
    async Task<List<ContentColumn>> ContentColumns(ContentSpec spec,SqlConnection c,SqlTransaction? tx=null)
    {
        string sys="["+s.GameDatabase.Replace("]","]]",StringComparison.Ordinal)+"].sys.";
        using var q=Cmd(c,$"SELECT c.column_id,c.name,t.name AS SqlType,c.max_length,c.precision,c.scale,c.is_nullable,c.is_identity,c.is_computed FROM {sys}columns c JOIN {sys}tables tb ON tb.object_id=c.object_id JOIN {sys}schemas sc ON sc.schema_id=tb.schema_id JOIN {sys}types t ON t.user_type_id=c.user_type_id WHERE sc.name=N'dbo' AND tb.name=@table ORDER BY c.column_id",tx,P("@table",spec.Table,SqlDbType.NVarChar,128));
        var columns=new List<ContentColumn>();
        using(var reader=await q.ExecuteReaderAsync())while(await reader.ReadAsync())columns.Add(new(reader.GetInt32(0),reader.GetString(1),reader.GetString(2),reader.GetInt16(3),reader.GetByte(4),reader.GetByte(5),reader.GetBoolean(6),reader.GetBoolean(7),reader.GetBoolean(8)));
        if(columns.Count==0)throw new ApiError(503,"ไม่พบตารางแม่แบบ "+spec.Table);
        string[] scalar=["tinyint","smallint","int","bigint","bit","float","real","decimal","numeric","money","smallmoney","char","varchar","nchar","nvarchar","datetime","smalldatetime","date","datetime2","uniqueidentifier"];
        if(columns.Any(x=>!scalar.Contains(x.SqlType,StringComparer.Ordinal)))throw new ApiError(409,"ตารางแม่แบบมีชนิดข้อมูลที่ยังไม่รองรับการสำรองเต็มแถว");
        var key=columns.SingleOrDefault(x=>x.Name==spec.Key);
        if(key==null||key.SqlType!="int"||key.Nullable)throw new ApiError(409,"ชนิดรหัสแม่แบบไม่ตรงกับ schema ที่ตรวจไว้");
        if(spec.Resource is "spawns" or "shops")
        {
            string[] required=spec.Resource=="spawns"?
                ["npc_storeid","city","map","bd_id","layer","dir",..Enumerable.Range(1,10).SelectMany(n=>new[]{"npc_id"+n,"npc_n"+n})]:
                ["storeid","itemid","maxstored","stored","sold","restored","keep","sold_cnt"];
            if(!key.Identity||key.Computed||required.Any(name=>!columns.Any(col=>col.Name==name&&col.SqlType=="int"&&!col.Nullable&&!col.Computed&&!col.Identity)))
                throw new ApiError(409,"schema ตารางโลกไม่ตรงกับชนิด int และ identity ที่ตรวจไว้");
            if(spec.Resource=="spawns"&&new[]{"cx","cz","minx","minz","maxx","maxz"}.Any(name=>!columns.Any(col=>col.Name==name&&col.SqlType=="real"&&col.Length==4&&!col.Nullable&&!col.Computed&&!col.Identity)))
                throw new ApiError(409,"พิกัดอ่านอย่างเดียวต้องมีชนิด real ตาม schema NpcPos ที่ตรวจไว้");
            if(spec.Resource=="shops"&&!columns.Any(col=>col.Name=="sold_money"&&col.SqlType=="bigint"&&!col.Nullable&&!col.Computed&&!col.Identity))
                throw new ApiError(409,"ชนิดข้อมูลบัญชีร้านไม่ตรงกับ schema ที่ตรวจไว้");
        }
        foreach(var field in spec.Fields)
        {
            var column=columns.SingleOrDefault(x=>x.Name==field.Name);
            if(column==null||column.SqlType!=field.SqlType||column.Identity||column.Computed||column.SqlType=="float"&&column.Length!=8)
                throw new ApiError(409,"คอลัมน์ "+field.Name+" ไม่ตรงกับ schema ที่ตรวจไว้");
        }
        using var pk=Cmd(c,$"SELECT c.name FROM {sys}indexes i JOIN {sys}tables tb ON tb.object_id=i.object_id JOIN {sys}schemas sc ON sc.schema_id=tb.schema_id JOIN {sys}index_columns ic ON ic.object_id=i.object_id AND ic.index_id=i.index_id JOIN {sys}columns c ON c.object_id=ic.object_id AND c.column_id=ic.column_id WHERE sc.name=N'dbo' AND tb.name=@table AND i.is_primary_key=1 AND ic.key_ordinal>0 ORDER BY ic.key_ordinal",tx,P("@table",spec.Table,SqlDbType.NVarChar,128));
        var keys=new List<string>();using(var reader=await pk.ExecuteReaderAsync())while(await reader.ReadAsync())keys.Add(reader.GetString(0));
        if(keys.Count!=1||keys[0]!=spec.Key)throw new ApiError(409,"ต้องใช้ primary key ของแม่แบบที่ตรวจยืนยันแล้ว");
        return columns;
    }
    static bool ContentText(string type)=>type is "char" or "varchar" or "nchar" or "nvarchar";
    static string? ContentScalarText(object value,string type)
    {
        return value switch
        {
            DBNull=>null,
            double d when double.IsFinite(d)=>d.ToString("R",CultureInfo.InvariantCulture),
            float f when float.IsFinite(f)=>f.ToString("R",CultureInfo.InvariantCulture),
            double or float=>throw new ApiError(409,"ข้อมูลเดิมมีตัวเลขไม่เป็น finite จึงยังสำรองอย่างถูกต้องไม่ได้"),
            DateTime dt=>dt.ToString("O",CultureInfo.InvariantCulture),
            bool b=>b?"1":"0",
            Guid g=>g.ToString("D"),
            IFormattable n=>n.ToString(null,CultureInfo.InvariantCulture),
            string st=>st,
            _=>throw new ApiError(409,"ชนิดข้อมูลแม่แบบไม่รองรับ")
        };
    }
    static object? ContentPublicValue(ContentCell cell)
    {
        string? v=cell.Value;if(v==null)return null;
        return cell.Column.SqlType switch
        {
            "char" or "varchar" or "nchar" or "nvarchar"=>v.TrimEnd(' '),
            "bigint"=>v,
            "tinyint" or "smallint" or "int"=>int.Parse(v,CultureInfo.InvariantCulture),
            "float"=>double.Parse(v,CultureInfo.InvariantCulture),
            "real"=>float.Parse(v,CultureInfo.InvariantCulture),
            "decimal" or "numeric" or "money" or "smallmoney"=>decimal.Parse(v,CultureInfo.InvariantCulture),
            "bit"=>v=="1",
            _=>v
        };
    }
    async Task<ContentRecord> ReadContent(ContentSpec spec,int id,SqlConnection c,SqlTransaction? tx=null)
    {
        ContentId(spec,id);var columns=await ContentColumns(spec,c,tx);
        var select=columns.Select(x=>ContentQuote(x.Name)).ToList();
        var texts=columns.Where(x=>ContentText(x.SqlType)).ToList();
        foreach(var text in texts)select.Add("CONVERT(varbinary(max),"+ContentQuote(text.Name)+") AS "+ContentQuote("__content_raw_"+text.Ordinal));
        using var q=Cmd(c,"SELECT "+string.Join(',',select)+" FROM "+G+ContentQuote(spec.Table)+(tx==null?" ":" WITH(UPDLOCK,HOLDLOCK) ")+"WHERE "+ContentQuote(spec.Key)+"=@id",tx,P("@id",id,SqlDbType.Int));
        using var r=await q.ExecuteReaderAsync();if(!await r.ReadAsync())throw new ApiError(404,"ไม่พบแม่แบบที่มีรหัสนี้");
        var cells=new List<ContentCell>();
        foreach(var col in columns)
        {
            object value=r[col.Name];string? raw=null;
            if(ContentText(col.SqlType)&&value is not DBNull)raw=Convert.ToHexString((byte[])r["__content_raw_"+col.Ordinal]);
            cells.Add(new(col,ContentScalarText(value,col.SqlType),raw));
        }
        if(await r.ReadAsync())throw new ApiError(409,"รหัสแม่แบบไม่เป็นเอกลักษณ์");
        var snapshot=new ContentSnapshot(1,spec.Resource,id,spec.Table,spec.Key,cells);
        string json=JsonSerializer.Serialize(snapshot);return new(snapshot,json,ContentHash(json));
    }
    public async Task<List<Dictionary<string,object?>>> ContentCatalog(string resource,string q)
    {
        var spec=ContentResource(resource);q=(q??"")[..Math.Min(64,(q??"").Length)];
        using var c=await Open();await ContentColumns(spec,c);
        string select,from=G+ContentQuote(spec.Table),nameCondition,key=ContentQuote(spec.Key);
        if(resource=="items") {select="ItemID AS id,ItemName AS name,durability,maxcount";nameCondition="ItemName LIKE @q ESCAPE '~'";}
        else if(resource=="npcs") {select="propid AS id,CASE WHEN LEN(RTRIM(e_name))>0 THEN e_name ELSE k_name END AS name,level,ap,dp,hp,exp";nameCondition="(k_name LIKE @q ESCAPE '~' OR e_name LIKE @q ESCAPE '~')";}
        else if(resource=="spawns")
        {
            select="posindex AS id,N'จุดเกิด '+CONVERT(nvarchar(20),posindex) AS name,map,city,npc_id1,npc_n1";
            nameCondition="(CONVERT(nvarchar(20),map) LIKE @q ESCAPE '~' OR CONVERT(nvarchar(20),npc_id1) LIKE @q ESCAPE '~')";
        }
        else
        {
            from+=" t LEFT JOIN "+G+"iteminfo i ON i.ItemID=t.itemid";key="t.aindex";
            select="t.aindex AS id,CASE WHEN LEN(RTRIM(i.ItemName))>0 THEN i.ItemName ELSE N'ไอเทม '+CONVERT(nvarchar(20),t.itemid) END AS name,t.storeid,t.itemid,t.maxstored,t.stored";
            nameCondition="(i.ItemName LIKE @q ESCAPE '~' OR CONVERT(nvarchar(20),t.storeid) LIKE @q ESCAPE '~' OR CONVERT(nvarchar(20),t.itemid) LIKE @q ESCAPE '~')";
        }
        using var cmd=Cmd(c,$"SELECT TOP 100 {select},@table AS [table] FROM {from} WHERE {nameCondition} OR {key}=@id ORDER BY {key}",null,
            P("@q",Like(q),SqlDbType.NVarChar,150),P("@id",int.TryParse(q,NumberStyles.Integer,CultureInfo.InvariantCulture,out int id)?id:-1,SqlDbType.Int),P("@table",spec.Table,SqlDbType.NVarChar,128));
        return await Rows(cmd);
    }
    public async Task<object> ContentDefinition(string resource,int id)
    {
        var spec=ContentResource(resource);using var c=await Open();var row=await ReadContent(spec,id,c);
        return new{resource,id,table=spec.Table,row=row.PublicRow,editToken=row.Hash,
            editableFields=spec.Fields.Select(f=>new{name=f.Name,label=f.Label,type="integer",min=f.Min.ToString(CultureInfo.InvariantCulture),max=f.Max.ToString(CultureInfo.InvariantCulture),nativeEvidence=f.Evidence}),
            gameRunning=s.GameRunning(),backupAvailable=await ContentBackupAvailable(c,spec:spec)};
    }
    static Dictionary<string,object?> ContentChanges(ContentSpec spec,Dictionary<string,string>? requested)
    {
        if(requested==null||requested.Count==0||requested.Count>spec.Fields.Length)throw new ApiError(400,"ไม่มีช่องตัวเลขที่อนุญาตให้เปลี่ยน");
        var result=new Dictionary<string,object?>(StringComparer.Ordinal);
        foreach(var kv in requested)
        {
            var field=spec.Fields.SingleOrDefault(f=>f.Name==kv.Key);
            if(field==null)throw new ApiError(400,"ไม่อนุญาตให้แก้ "+kv.Key);
            if(kv.Value==null||kv.Value.Length>40||!long.TryParse(kv.Value,NumberStyles.AllowLeadingSign,CultureInfo.InvariantCulture,out long n)||n<field.Min||n>field.Max)
                throw new ApiError(400,"ค่า "+field.Label+" ต้องเป็นจำนวนเต็มในช่วง "+field.Min+"–"+field.Max);
            result.Add(field.Name,field.SqlType=="float"?(object)(double)n:field.SqlType=="bigint"?n:(int)n);
        }
        return result;
    }
    static SqlDbType ContentParameterType(ContentField field)=>field.SqlType switch
    { "float"=>SqlDbType.Float,"bigint"=>SqlDbType.BigInt,_=>SqlDbType.Int };
    async Task UpdateContent(ContentSpec spec,int id,Dictionary<string,object?> values,SqlConnection c,SqlTransaction tx)
    {
        var parameters=new List<SqlParameter>{P("@id",id,SqlDbType.Int)};var set=new List<string>();
        foreach(var kv in values)
        {
            var field=spec.Fields.Single(x=>x.Name==kv.Key);string p="@v"+parameters.Count;
            set.Add(ContentQuote(field.Name)+"="+p);parameters.Add(P(p,kv.Value,ContentParameterType(field)));
        }
        using var q=Cmd(c,"UPDATE "+G+ContentQuote(spec.Table)+" SET "+string.Join(',',set)+" WHERE "+ContentQuote(spec.Key)+"=@id",tx,parameters.ToArray());
        if(await q.ExecuteNonQueryAsync()!=1)throw new ApiError(409,"จำนวนแม่แบบที่บันทึกไม่ถูกต้อง");
    }
    static bool SameContentCell(ContentCell a,ContentCell b)=>a==b;
    static string[] ChangedContentColumns(ContentRecord before,ContentRecord after)
    {
        if(before.Snapshot.Cells.Count!=after.Snapshot.Cells.Count)throw new ApiError(409,"schema เปลี่ยนระหว่างบันทึก");
        return before.Snapshot.Cells.Where((cell,index)=>!SameContentCell(cell,after.Snapshot.Cells[index])).Select(x=>x.Column.Name).ToArray();
    }
    static int ContentWorldInt(ContentRecord row,string name)
    {
        var cell=row.Snapshot.Cells.SingleOrDefault(x=>x.Column.Name==name);
        if(cell?.Column.SqlType!="int"||cell.Value==null||!int.TryParse(cell.Value,NumberStyles.AllowLeadingSign,CultureInfo.InvariantCulture,out int n))
            throw new ApiError(409,"ชนิดข้อมูลอ้างอิงโลกไม่ถูกต้อง: "+name);
        return n;
    }
    async Task ValidateContentWorld(ContentSpec spec,ContentRecord row,SqlConnection c,SqlTransaction tx)
    {
        if(spec.Resource=="spawns")
        {
            int map=ContentWorldInt(row,"map"),city=ContentWorldInt(row,"city");
            if(map<1||map>255||city<0||city>255)throw new ApiError(409,"รหัสแผนที่หรือเมืองเดิมอยู่นอกช่วง byte ของ native");
            using(var q=Cmd(c,$"SELECT COUNT(*),MIN(CONVERT(int,city)),MAX(CONVERT(int,city)) FROM {G}mapprop WITH(HOLDLOCK) WHERE mid=@id",tx,P("@id",map,SqlDbType.Int)))
            using(var r=await q.ExecuteReaderAsync())
            {
                await r.ReadAsync();if(r.GetInt32(0)!=1||r.IsDBNull(1)||r.GetInt32(1)!=city||r.GetInt32(2)!=city)
                    throw new ApiError(409,"แผนที่หรือเมืองของจุดเกิดไม่มีข้อมูลอ้างอิงที่เป็นเอกลักษณ์ใน mapprop");
            }
            bool ended=false;var ids=new HashSet<int>();
            for(int n=1;n<=10;n++)
            {
                int id=ContentWorldInt(row,"npc_id"+n),count=ContentWorldInt(row,"npc_n"+n);
                if(count<0||count>255)throw new ApiError(409,"จำนวน NPC ช่อง "+n+" ต้องอยู่ในช่วง 0–255 เพื่อไม่ให้ตัวนับ byte วนซ้ำ");
                if(id==0){ended=true;if(count!=0)throw new ApiError(409,"ช่องที่ไม่มีรหัส NPC ต้องมีจำนวนเป็น 0");}
                else
                {
                    if(id<1||id>65535||ended)throw new ApiError(409,"รหัส NPC เดิมต้องเป็น uint16 และเรียงต่อเนื่องก่อนช่องรหัส 0");
                    ids.Add(id);
                }
            }
            if(ids.Count==0)throw new ApiError(409,"จุดเกิดต้องมีรหัส NPC เดิมอย่างน้อยหนึ่งช่อง");
            var ps=ids.Select((id,index)=>P("@n"+index,id,SqlDbType.Int)).ToArray();
            using(var q=Cmd(c,$"SELECT propid FROM {G}npcinfo WITH(HOLDLOCK) WHERE propid IN ("+string.Join(',',ps.Select(p=>p.ParameterName))+")",tx,ps))
            using(var r=await q.ExecuteReaderAsync())
            {
                var found=new HashSet<int>();while(await r.ReadAsync())if(!found.Add(r.GetInt32(0)))throw new ApiError(409,"รหัส NPC อ้างอิงซ้ำใน npcinfo");
                if(!found.SetEquals(ids))throw new ApiError(409,"รหัส NPC ของจุดเกิดบางช่องไม่พบใน npcinfo");
            }
            int store=ContentWorldInt(row,"npc_storeid");
            if(store!=0)await RequireContentStore(store,c,tx);
        }
        else if(spec.Resource=="shops")
        {
            int store=ContentWorldInt(row,"storeid"),item=ContentWorldInt(row,"itemid"),cap=ContentWorldInt(row,"maxstored"),stock=ContentWorldInt(row,"stored");
            if(item<1||item>65535)throw new ApiError(409,"รหัสสินค้าเดิมอยู่นอกช่วง native uint16");
            if(cap<0||cap>32767)throw new ApiError(409,"ความจุร้านต้องอยู่ในช่วง 0–32767 เพื่อไม่ให้ divisor signed16 ล้น");
            if(cap>0&&(stock<0||stock>cap))throw new ApiError(409,"ความจุที่เปิดขายต้องไม่น้อยกว่าสต็อกเดิม และสต็อกต้องไม่ติดลบ");
            await RequireContentStore(store,c,tx);
            using(var q=Cmd(c,$"SELECT COUNT(*) FROM {G}iteminfo WITH(HOLDLOCK) WHERE ItemID=@id",tx,P("@id",item,SqlDbType.Int)))
                if(Convert.ToInt32(await q.ExecuteScalarAsync())!=1)throw new ApiError(409,"ไม่พบสินค้าเดิมที่เป็นเอกลักษณ์ใน iteminfo");
            using(var q=Cmd(c,$"SELECT COUNT(*) FROM {G}StoreItem WITH(UPDLOCK,HOLDLOCK) WHERE storeid=@s AND itemid=@i",tx,P("@s",store,SqlDbType.Int),P("@i",item,SqlDbType.Int)))
                if(Convert.ToInt32(await q.ExecuteScalarAsync())!=1)throw new ApiError(409,"ร้านมีรายการสินค้าเดียวกันซ้ำ จึงยังแก้ผ่านตัวโหลด native อย่างแน่นอนไม่ได้");
            using(var q=Cmd(c,$"SELECT COUNT(*) FROM {G}StoreItem WITH(UPDLOCK,HOLDLOCK) WHERE storeid=@s AND maxstored>0",tx,P("@s",store,SqlDbType.Int)))
                if(Convert.ToInt32(await q.ExecuteScalarAsync())>80)throw new ApiError(409,"ร้านมีรายการที่เปิดขายเกินอาร์เรย์ native 80 รายการ");
        }
    }
    async Task RequireContentStore(int id,SqlConnection c,SqlTransaction tx)
    {
        if(id<1||id>=2000000000)throw new ApiError(409,"รหัสร้านเดิมต้องเป็นรหัส SQL ก่อน namespace native 2000000000");
        using var q=Cmd(c,$"SELECT COUNT(*) FROM {G}StoreInfo WITH(HOLDLOCK) WHERE ownerID=@id",tx,P("@id",id,SqlDbType.Int));
        if(Convert.ToInt32(await q.ExecuteScalarAsync())!=1)throw new ApiError(409,"ไม่พบร้านเดิมที่เป็นเอกลักษณ์ใน StoreInfo.ownerID");
    }
    async Task<string> SaveContentBackup(ContentSpec spec,int id,ContentRecord before,ContentRecord after,Actor actor,string reason,SqlConnection c,SqlTransaction tx,string? restoredFrom=null)
    {
        var changed=ChangedContentColumns(before,after);
        if(changed.Length==0)throw new ApiError(400,"ยังไม่มีข้อมูลเปลี่ยนแปลง");
        if(changed.Any(x=>!spec.Fields.Any(f=>f.Name==x)))throw new ApiError(409,"มีคอลัมน์ที่ไม่ได้รับอนุญาตเปลี่ยนระหว่างบันทึก จึงยกเลิกทั้งหมด");
        string backupId=Guid.NewGuid().ToString("N");
        using(var q=Cmd(c,$"INSERT {W}ContentBackups(BackupId,Resource,DefinitionId,Actor,Reason,BeforeJson,AfterJson,BeforeHash,AfterHash,ChangedFieldsJson,RestoredFrom,CreatedUtc) VALUES(@b,@r,@id,@a,@reason,@before,@after,@bh,@ah,@fields,@from,GETUTCDATE())",tx,
            P("@b",backupId,SqlDbType.VarChar,32),P("@r",spec.Resource,SqlDbType.VarChar,8),P("@id",id,SqlDbType.Int),P("@a",actor.Name,SqlDbType.VarChar,32),P("@reason",reason,SqlDbType.NVarChar,250),
            P("@before",before.Json,SqlDbType.NVarChar,-1),P("@after",after.Json,SqlDbType.NVarChar,-1),P("@bh",before.Hash,SqlDbType.VarChar,64),P("@ah",after.Hash,SqlDbType.VarChar,64),
            P("@fields",JsonSerializer.Serialize(changed),SqlDbType.NVarChar,1000),P("@from",restoredFrom,SqlDbType.VarChar,32)))await q.ExecuteNonQueryAsync();
        await Audit(c,tx,actor,restoredFrom==null?"content.update":"content.restore",spec.Resource+":"+id,reason,
            new{resource=spec.Resource,id,values=before.PublicRow,editToken=before.Hash},new{resource=spec.Resource,id,values=after.PublicRow,editToken=after.Hash,changedFields=changed,backupId,restoredFrom});
        RequireContentStopped();return backupId;
    }
    public async Task<string> ChangeContent(string resource,int id,ContentChange r,Actor actor)
    {
        ContentOwner(actor);RequireContentStopped();Reason(r.Reason);var spec=ContentResource(resource);ContentId(spec,id);var values=ContentChanges(spec,r.Values);
        using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await ExclusiveContent(c,tx);await RequireContentBackups(c,tx,spec);var before=await ReadContent(spec,id,c,tx);ContentMatch(before.Hash,r.EditToken);
            await UpdateContent(spec,id,values,c,tx);var after=await ReadContent(spec,id,c,tx);
            var actual=ChangedContentColumns(before,after);if(actual.Any(x=>!values.ContainsKey(x)))throw new ApiError(409,"ข้อมูลอื่นเปลี่ยนจากรายการนี้ จึงยกเลิกทั้งหมด");
            await ValidateContentWorld(spec,after,c,tx);
            string backup=await SaveContentBackup(spec,id,before,after,actor,r.Reason.Trim(),c,tx);tx.Commit();return backup;
        }
        catch{try{tx.Rollback();}catch{}throw;}
    }
    public async Task<List<Dictionary<string,object?>>> ContentBackups(string resource,int id,Actor actor)
    {
        ContentOwner(actor);var spec=ContentResource(resource);ContentId(spec,id);using var c=await Open();await RequireContentBackups(c,spec:spec);
        using var q=Cmd(c,$"SELECT TOP 100 BackupId,Resource,DefinitionId,Actor,Reason,CreatedUtc,RestoredFrom FROM {W}ContentBackups WHERE Resource=@r AND DefinitionId=@id ORDER BY CreatedUtc DESC,BackupId",null,P("@r",resource,SqlDbType.VarChar,8),P("@id",id,SqlDbType.Int));return await Rows(q);
    }
    static void ContentBackupId(string id)
    { if(id==null||!Regex.IsMatch(id,"\\A[0-9a-fA-F]{32}\\z"))throw new ApiError(400,"รหัสข้อมูลสำรองไม่ถูกต้อง"); }
    sealed record ContentBackupRecord(string Id,string Resource,int DefinitionId,string Actor,string Reason,DateTime CreatedUtc,string? RestoredFrom,ContentRecord Before,ContentRecord After,string[] ChangedFields);
    async Task<ContentBackupRecord> ReadContentBackup(string backupId,SqlConnection c,SqlTransaction? tx=null)
    {
        ContentBackupId(backupId);await RequireContentBackups(c,tx);
        using var q=Cmd(c,$"SELECT BackupId,Resource,DefinitionId,Actor,Reason,CreatedUtc,RestoredFrom,BeforeJson,AfterJson,BeforeHash,AfterHash,ChangedFieldsJson FROM {W}ContentBackups "+(tx==null?"":"WITH(HOLDLOCK) ")+"WHERE BackupId=@b",tx,P("@b",backupId,SqlDbType.VarChar,32));
        using var r=await q.ExecuteReaderAsync();if(!await r.ReadAsync())throw new ApiError(404,"ไม่พบข้อมูลสำรองแม่แบบ");
        string resource=r.GetString(1);int id=r.GetInt32(2);var spec=ContentResource(resource);
        ContentRecord Snapshot(int jsonColumn,int hashColumn)
        {
            string json=r.GetString(jsonColumn),hash=r.GetString(hashColumn);if(ContentHash(json)!=hash)throw new ApiError(409,"ข้อมูลสำรองไม่ผ่านการตรวจ hash");
            ContentSnapshot? snapshot;
            try{snapshot=JsonSerializer.Deserialize<ContentSnapshot>(json);}catch(JsonException){throw new ApiError(409,"รูปแบบข้อมูลสำรองไม่ถูกต้อง");}
            if(snapshot==null||snapshot.Version!=1||snapshot.Resource!=resource||snapshot.Id!=id||snapshot.Table!=spec.Table||snapshot.Key!=spec.Key||snapshot.Cells==null||snapshot.Cells.Select(x=>x.Column.Name).Distinct(StringComparer.Ordinal).Count()!=snapshot.Cells.Count)
                throw new ApiError(409,"ข้อมูลสำรองไม่ตรงกับแม่แบบ");
            return new(snapshot,json,hash);
        }
        var before=Snapshot(7,9);var after=Snapshot(8,10);string[]? changed;
        try{changed=JsonSerializer.Deserialize<string[]>(r.GetString(11));}catch(JsonException){throw new ApiError(409,"รายการคอลัมน์สำรองไม่ถูกต้อง");}
        if(changed==null||changed.Length==0||changed.Distinct(StringComparer.Ordinal).Count()!=changed.Length||changed.Any(x=>!spec.Fields.Any(f=>f.Name==x))||!changed.Order(StringComparer.Ordinal).SequenceEqual(ChangedContentColumns(before,after).Order(StringComparer.Ordinal)))
            throw new ApiError(409,"ขอบเขตข้อมูลสำรองไม่ตรงกับคอลัมน์ที่อนุญาต");
        return new(r.GetString(0),resource,id,r.GetString(3),r.GetString(4),DateTime.SpecifyKind(r.GetDateTime(5),DateTimeKind.Utc),r.IsDBNull(6)?null:r.GetString(6),before,after,changed);
    }
    public async Task<object> ContentBackup(string backupId,Actor actor)
    {
        ContentOwner(actor);using var c=await Open();var b=await ReadContentBackup(backupId,c);
        return new{backupId=b.Id,resource=b.Resource,id=b.DefinitionId,rowBefore=b.Before.PublicRow,rowAfter=b.After.PublicRow,changedFields=b.ChangedFields,actor=b.Actor,reason=b.Reason,createdUtc=b.CreatedUtc,restoredFrom=b.RestoredFrom};
    }
    public async Task<string> RestoreContent(ContentRestore r,Actor actor)
    {
        ContentOwner(actor);RequireContentStopped();Reason(r.Reason);ContentBackupId(r.BackupId);
        using var c=await Open();using var tx=c.BeginTransaction(IsolationLevel.Serializable);
        try
        {
            await ExclusiveContent(c,tx);var backup=await ReadContentBackup(r.BackupId,c,tx);var spec=ContentResource(backup.Resource);
            await RequireContentBackups(c,tx,spec);
            var current=await ReadContent(spec,backup.DefinitionId,c,tx);ContentMatch(current.Hash,r.EditToken);
            if(current.Hash!=backup.After.Hash)throw new ApiError(409,"แม่แบบเปลี่ยนหลังรายการนี้ ต้องคืนรายการล่าสุดก่อน จึงไม่ทับข้อมูลที่แก้ภายหลัง");
            var values=new Dictionary<string,object?>(StringComparer.Ordinal);
            foreach(string name in backup.ChangedFields)
            {
                var before=backup.Before.Snapshot.Cells.Single(x=>x.Column.Name==name);var now=current.Snapshot.Cells.Single(x=>x.Column.Name==name);
                if(before.Column!=now.Column)throw new ApiError(409,"schema เปลี่ยนหลังสำรอง จึงยังคืนค่าไม่ได้");
                if(before.Value==null){if(!now.Column.Nullable)throw new ApiError(409,"ค่าสำรอง null ไม่ตรงกับ schema");values.Add(name,null);}
                else
                {
                    // A restore is an exact rollback of an observed typed value,
                    // not a new edit. Legacy values may predate today's editor
                    // bounds (including fractional float values). The verified
                    // full after-snapshot and unchanged schema guard this path.
                    object typed=before.Column.SqlType switch
                    {
                        "float" when double.TryParse(before.Value,NumberStyles.Float,CultureInfo.InvariantCulture,out double n)&&double.IsFinite(n)=>n,
                        "int" when int.TryParse(before.Value,NumberStyles.AllowLeadingSign,CultureInfo.InvariantCulture,out int n)=>n,
                        "bigint" when long.TryParse(before.Value,NumberStyles.AllowLeadingSign,CultureInfo.InvariantCulture,out long n)=>n,
                        _=>throw new ApiError(409,"ชนิดหรือค่าตัวเลขสำรองไม่ตรงกับ SQL schema")
                    };
                    values.Add(name,typed);
                }
            }
            await UpdateContent(spec,backup.DefinitionId,values,c,tx);var after=await ReadContent(spec,backup.DefinitionId,c,tx);
            if(after.Hash!=backup.Before.Hash)throw new ApiError(409,"ผลคืนค่าไม่ตรงกับ snapshot เดิม จึงยกเลิกทั้งหมด");
            await ValidateContentWorld(spec,after,c,tx);
            string id=await SaveContentBackup(spec,backup.DefinitionId,current,after,actor,r.Reason.Trim(),c,tx,backup.Id);tx.Commit();return id;
        }
        catch{try{tx.Rollback();}catch{}throw;}
    }
}
