using System.Globalization;
using System.Text.Json.Nodes;

namespace NageGmTool;
static class PackedUi
{
    public static readonly string[] AreaKeys=["inventory","warehouse","equipment","hand"];
    public static readonly string[] AreaNames=["กระเป๋า (18 ช่อง)","คลังส่วนตัว (12 ช่อง)","อุปกรณ์สวมใส่ (อ่าน)","ของในมือ (อ่าน)"];
    public static NumericUpDown Number(int value,int max=5000,int min=0)=>new(){Minimum=min,Maximum=max,Value=Math.Clamp(value,min,max),Width=150,ThousandsSeparator=true,Margin=new Padding(6)};
    public static async Task Work(Form owner,Func<Task> action)
    {
        owner.Enabled=false;owner.UseWaitCursor=true;
        try{await action();}catch(Exception e){if(Ui.Alive(owner))Ui.Error(owner,e);}finally{if(Ui.Alive(owner)){owner.Enabled=true;owner.UseWaitCursor=false;}}
    }
    public static void OwnerNotice(Control parent)=>parent.Controls.Add(Ui.Label("แก้ไขได้เฉพาะ Owner • หยุดโปรแกรมเกมทั้งหมดก่อนแก้ แล้วเปิดเกมใหม่หลังเสร็จ"));
    public static string Reason(TextBox input){var s=input.Text.Trim();if(s.Length<5||s.Length>250)throw new ArgumentException("ระบุเหตุผล 5–250 ตัวอักษร");return s;}
    public static JsonArray Slots(JsonNode state,string key)=>state["areas"]!.AsArray().Single(a=>a!["key"]!.ToString()==key)!["slots"]!.AsArray();
    public static string ItemLabel(JsonNode row)=>$"{row["itemId"]} / {ThaiDisplay.ItemName(Ui.Value(row,"name"))} × {row["count"]} (หมายเลข {row["serial"]})";
}

sealed class InventoryForm:Form
{
    readonly ApiClient api;readonly int id;readonly DataGridView grid=Ui.Grid();
    readonly ComboBox area=new(){DropDownStyle=ComboBoxStyle.DropDownList,Width=270};
    readonly Label title=Ui.Label("กำลังโหลด…",true);readonly FlowLayoutPanel actions=new(){Dock=DockStyle.Fill,WrapContents=true};
    JsonNode? snapshot;
    string Key=>PackedUi.AreaKeys[area.SelectedIndex];
    public InventoryForm(ApiClient client,int characterId)
    {
        api=client;id=characterId;Ui.Form(this,"Nage9 GMTool — ไอเทมและคลัง",new Size(1080,720));
        grid.CellFormatting+=(_,e)=>{if(grid.Columns[e.ColumnIndex].Name=="slot"&&int.TryParse(e.Value?.ToString(),out int n)){e.Value=(n+1).ToString();e.FormattingApplied=true;}};
        var layout=new TableLayoutPanel{Dock=DockStyle.Fill,ColumnCount=1,RowCount=5,Padding=new Padding(12)};
        foreach(var style in new[]{new RowStyle(SizeType.Absolute,52),new RowStyle(SizeType.Absolute,55),new RowStyle(SizeType.Percent,100),new RowStyle(SizeType.Absolute,105),new RowStyle(SizeType.Absolute,50)})layout.RowStyles.Add(style);
        var top=new FlowLayoutPanel{Dock=DockStyle.Fill};area.Items.AddRange(PackedUi.AreaNames);area.SelectedIndex=0;area.SelectedIndexChanged+=(_,_)=>Bind();
        top.Controls.Add(area);top.Controls.Add(Ui.Button("โหลดข้อมูลล่าสุด",async(_,_)=>await PackedUi.Work(this,LoadState)));
        layout.Controls.Add(title,0,0);layout.Controls.Add(top,0,1);layout.Controls.Add(grid,0,2);layout.Controls.Add(actions,0,3);
        var note=Ui.Label("เสกเป็นไอเทมตามรหัสจริงใน iteminfo • ย้าย/สลับจะเก็บ serial และคุณสมบัติเดิม • สำรองก่อนเปลี่ยนทุกครั้ง");layout.Controls.Add(note,0,4);Controls.Add(layout);
        Shown+=async(_,_)=>await PackedUi.Work(this,LoadState);
    }
    async Task LoadState(){var data=await api.Send($"/api/admin/characters/{id}/inventory");if(!Ui.Alive(this))return;snapshot=data;title.Text=$"{snapshot["name"]}  /  ไอเทมและคลัง"+(snapshot["gameRunning"]!.GetValue<bool>()?"  ·  เกมกำลังทำงาน":"");Bind();}
    void Bind()
    {
        if(snapshot==null)return;Ui.Bind(grid,PackedUi.Slots(snapshot,Key),TableView.Inventory);
        foreach(var pair in new[]{("slot","ช่อง"),("itemId","รหัสไอเทม"),("name","ชื่อไอเทม"),("serial","หมายเลขไอเทม"),("durability","ความทนทาน"),("count","จำนวน"),("maxCount","กองสูงสุด"),("empty","ว่าง")})if(grid.Columns.Contains(pair.Item1))grid.Columns[pair.Item1]!.HeaderText=pair.Item2;
        Ui.ClearControls(actions);bool edit=api.IsOwner&&area.SelectedIndex<2;
        Button Add(string label,Func<Task> action,bool primary=false,bool enabled=true){var b=Ui.Button(label,async(_,_)=>await PackedUi.Work(this,action),primary);b.Enabled=enabled;actions.Controls.Add(b);return b;}
        Add("เสกไอเทม… (&G)",async()=>{Enabled=true;using var f=new ItemGrantForm(api,id,snapshot!,Key);if(f.ShowDialog(this)==DialogResult.OK){Enabled=false;await LoadState();}},true,edit);
        Add("แก้จำนวน / ความทนทาน… (&E)",()=>EditSlot(false),enabled:edit);
        Add("ย้าย / สลับช่อง… (&M)",()=>EditSlot(true),enabled:edit);
        Add("ลบไอเทมในช่อง…",async()=>
        {
            var row=Selected();if(row==null)return;Enabled=true;
            if(!Ui.Reason(this,"ลบไอเทม",out string why)||!Ui.Review(this,"ยืนยันลบไอเทม",[("ช่อง "+(row["slot"]!.GetValue<int>()+1),PackedUi.ItemLabel(row),"ว่าง")],why))return;
            Enabled=false;await api.Send($"/api/admin/characters/{id}/inventory","POST",new{operation="delete",area=Key,slot=row["slot"]!.GetValue<int>(),itemId=0,count=0,durability=(int?)null,destinationSlot=0,editToken=snapshot!["editToken"]!.ToString(),reason=why});await LoadState();
        },enabled:edit);
        Add("สำรอง / คืนข้อมูล…",async()=>{Enabled=true;using var f=new PackedBackupsForm(api,id,"inventory");if(f.ShowDialog(this)==DialogResult.OK){Enabled=false;await LoadState();}},enabled:api.IsOwner);
        actions.SetFlowBreak(actions.Controls[^1],true);PackedUi.OwnerNotice(actions);
    }
    JsonNode? Selected(){string? slot=Ui.Selected(grid,"slot");return slot==null?null:PackedUi.Slots(snapshot!,Key).Single(x=>x!["slot"]!.ToString()==slot);}
    async Task EditSlot(bool move)
    {
        var row=Selected();if(row==null)return;if(row["itemId"]!.GetValue<int>()==0)throw new ArgumentException("เลือกช่องที่มีไอเทม");
        Enabled=true;using var f=new ItemSlotForm(api,id,snapshot!,Key,row,move);if(f.ShowDialog(this)==DialogResult.OK){Enabled=false;await LoadState();}
    }
}

sealed class ItemGrantForm:Form
{
    readonly ApiClient api;readonly int id;readonly JsonNode snapshot;readonly string area;
    readonly TextBox query=Ui.Input(),itemId=Ui.Input(),reason=Ui.Input();readonly NumericUpDown count=PackedUi.Number(1,5000,1);
    readonly DataGridView grid=Ui.Grid();JsonArray items=[];
    public ItemGrantForm(ApiClient client,int characterId,JsonNode state,string destination)
    {
        api=client;id=characterId;snapshot=state;area=destination;Ui.Form(this,"เสกไอเทม — "+state["name"],new Size(950,730));
        var layout=new TableLayoutPanel{Dock=DockStyle.Fill,RowCount=3,ColumnCount=1,Padding=new Padding(12)};layout.RowStyles.Add(new(SizeType.Absolute,58));layout.RowStyles.Add(new(SizeType.Percent,100));layout.RowStyles.Add(new(SizeType.Absolute,230));
        var search=new FlowLayoutPanel{Dock=DockStyle.Fill};query.PlaceholderText="ชื่อไอเทม หรือ ItemID";query.MaxLength=64;search.Controls.Add(query);search.Controls.Add(Ui.Button("ค้นหา",async(_,_)=>await PackedUi.Work(this,Search),true));
        query.KeyDown+=async(_,e)=>{if(e.KeyCode==Keys.Enter){e.SuppressKeyPress=true;await PackedUi.Work(this,Search);}};
        grid.SelectionChanged+=(_,_)=>{var v=Ui.Selected(grid,"ItemID");if(v!=null)itemId.Text=v;};
        var bottom=Ui.Flow(true);var fields=Ui.Fields();itemId.Width=180;itemId.MaxLength=5;reason.Width=600;reason.MaxLength=250;
        Ui.Field(fields,"ItemID ที่ต้องการ",itemId);Ui.Field(fields,"จำนวนรวม",count);Ui.Field(fields,"เหตุผล",reason);bottom.Controls.Add(fields);
        bottom.Controls.Add(Ui.Label("ปลายทาง: "+(area=="inventory"?"กระเป๋า":"คลังส่วนตัว")+" • แบ่งกองตาม maxcount และใช้ช่องว่างอัตโนมัติ"));
        bottom.Controls.Add(Ui.Button("ตรวจรายการก่อนเสก (&S)",async(_,_)=>await Save(),true));layout.Controls.Add(search,0,0);layout.Controls.Add(grid,0,1);layout.Controls.Add(bottom,0,2);Controls.Add(layout);
        Shown+=async(_,_)=>await PackedUi.Work(this,Search);
    }
    async Task Search(){items=await ItemTranslations.Search(api,query.Text);Ui.Bind(grid,items,TableView.Items);}
    async Task Save()=>await PackedUi.Work(this,async()=>
    {
        if(!int.TryParse(itemId.Text,NumberStyles.None,CultureInfo.InvariantCulture,out int iid)||iid<1||iid>65535)throw new ArgumentException("รหัสไอเทมไม่ถูกต้อง");
        string why=PackedUi.Reason(reason);var found=(await api.Send("/api/admin/items?q="+iid)).AsArray().Where(x=>x!["ItemID"]!.GetValue<int>()==iid).ToArray();
        if(found.Length!=1)throw new ArgumentException("ไม่พบรหัสไอเทมที่ไม่ซ้ำ");
        var item=found[0]!;int max=(int)item["maxcount"]!.GetValue<double>();if(max<1)throw new ArgumentException("ไอเทมไม่มี maxcount ที่ใช้ได้");
        int qty=(int)count.Value;Enabled=true;
        if(!Ui.Review(this,"ยืนยันเสกไอเทม",[("ไอเทม","—",$"{iid} / {ThaiDisplay.ItemName(Ui.Value(item,"ItemName"))}"),("จำนวนรวม","0",qty.ToString()),("ปลายทาง","ช่องว่าง",$"{(area=="inventory"?"กระเป๋า":"คลังส่วนตัว")} / {(qty+max-1)/max} ช่อง")],why))return;
        Enabled=false;await api.Send($"/api/admin/characters/{id}/inventory","POST",new{operation="grant",area,slot=-1,itemId=iid,count=qty,durability=(int?)null,destinationSlot=0,editToken=snapshot["editToken"]!.ToString(),reason=why});DialogResult=DialogResult.OK;Close();
    });
}

sealed class ItemSlotForm:Form
{
    readonly ApiClient api;readonly int id;readonly JsonNode state,row;readonly string area;readonly bool move;
    readonly NumericUpDown count,durability,slot=PackedUi.Number(1,18,1);readonly ComboBox destination=new(){DropDownStyle=ComboBoxStyle.DropDownList,Width=310};readonly TextBox reason=Ui.Input();
    public ItemSlotForm(ApiClient client,int characterId,JsonNode snapshot,string source,JsonNode item,bool moving)
    {
        api=client;id=characterId;state=snapshot;row=item;area=source;move=moving;Ui.Form(this,moving?"ย้าย / สลับไอเทม":"แก้จำนวนและความทนทาน",new Size(720,475));MaximizeBox=false;
        count=PackedUi.Number(item["count"]!.GetValue<int>(),255,1);durability=PackedUi.Number(item["durability"]!.GetValue<int>(),32767);
        destination.Items.AddRange(PackedUi.AreaNames[..2]);destination.SelectedIndex=source=="inventory"?1:0;destination.SelectedIndexChanged+=(_,_)=>slot.Maximum=destination.SelectedIndex==0?18:12;slot.Maximum=destination.SelectedIndex==0?18:12;
        var body=Ui.Flow(true);body.Controls.Add(Ui.Label(PackedUi.ItemLabel(row)));var fields=Ui.Fields();
        if(moving){Ui.Field(fields,"ปลายทาง",destination);Ui.Field(fields,"ช่อง (เริ่มที่ 1)",slot);}else{Ui.Field(fields,"จำนวน",count);Ui.Field(fields,"ความทนทาน",durability);}
        reason.Width=490;reason.MaxLength=250;Ui.Field(fields,"เหตุผล",reason);body.Controls.Add(fields);body.Controls.Add(Ui.Label(moving?"ถ้าปลายทางมีของ จะสลับกันทั้งชิ้นพร้อม serial และคุณสมบัติ":"คุณสมบัติอื่นและ serial คงเดิม ตรวจขอบเขตกับข้อมูลไอเทมที่เซิร์ฟเวอร์"));
        var save=Ui.Button("ตรวจรายการ (&S)",async(_,_)=>await Save(),true);body.Controls.Add(save);AcceptButton=save;Controls.Add(body);
    }
    async Task Save()=>await PackedUi.Work(this,async()=>
    {
        string why=PackedUi.Reason(reason);int sourceSlot=row["slot"]!.GetValue<int>();string dest=PackedUi.AreaKeys[destination.SelectedIndex];
        var changes=new List<(string,string,string)>();
        if(move)
        {
            var target=PackedUi.Slots(state,dest)[(int)slot.Value-1]!;
            changes.Add(("ย้ายจาก",$"{ThaiDisplay.Word(area)} ช่อง {sourceSlot+1}: {PackedUi.ItemLabel(row)}",$"{ThaiDisplay.Word(dest)} ช่อง {slot.Value}"));
            if(!target["empty"]!.GetValue<bool>())changes.Add(("สลับกลับ",PackedUi.ItemLabel(target),$"{ThaiDisplay.Word(area)} ช่อง {sourceSlot+1}"));
        }
        else {changes.Add(("จำนวน",Ui.Value(row,"count"),count.Value.ToString()));changes.Add(("ความทนทาน",Ui.Value(row,"durability"),durability.Value.ToString()));}
        Enabled=true;if(!Ui.Review(this,move?"ยืนยันย้าย / สลับ":"ยืนยันแก้ไอเทม",changes,why))return;Enabled=false;
        await api.Send($"/api/admin/characters/{id}/inventory","POST",new{operation=move?"move":"edit",area,slot=sourceSlot,itemId=0,count=(int)count.Value,durability=(int)durability.Value,destinationArea=dest,destinationSlot=(int)slot.Value-1,editToken=state["editToken"]!.ToString(),reason=why});DialogResult=DialogResult.OK;Close();
    });
}

sealed class PackedBackupsForm:Form
{
    readonly ApiClient api;readonly int id;readonly string scope;readonly DataGridView grid=Ui.Grid();JsonArray rows=[];
    public PackedBackupsForm(ApiClient client,int characterId,string category)
    {
        api=client;id=characterId;scope=category;Ui.Form(this,"สำรอง / คืนข้อมูล — "+ThaiDisplay.Word(category),new Size(990,580));
        var bottom=new FlowLayoutPanel{Dock=DockStyle.Bottom,Height=100,Padding=new Padding(10)};
        var note=Ui.Label("เลือกคืนรายการล่าสุดของหมวดนี้ก่อน ระบบตรวจข้อมูลเปลี่ยนแปลงและ serial ซ้ำ พร้อมสำรองก่อนคืนอีกครั้ง");bottom.Controls.Add(note);bottom.SetFlowBreak(note,true);
        bottom.Controls.Add(Ui.Button("คืนรายการที่เลือก…",async(_,_)=>await Restore(),true));Controls.Add(grid);Controls.Add(bottom);
        Shown+=async(_,_)=>await PackedUi.Work(this,async()=>{rows=(await api.Send($"/api/admin/characters/{id}/packed-backups?scope={scope}")).AsArray();Ui.Bind(grid,rows);});
    }
    async Task Restore()=>await PackedUi.Work(this,async()=>
    {
        string? b=Ui.Selected(grid,"BackupId");if(b==null)return;
        // Capture the edit token BEFORE the administrator confirms, so a change made by
        // anyone during the confirmation is detected by the server (409) instead of overwritten.
        var state=await api.Send(scope=="skills"?$"/api/admin/characters/{id}/skills":$"/api/admin/characters/{id}/inventory");
        string token=state["editToken"]?.ToString()??throw new InvalidOperationException("ไม่พบรหัสตรวจข้อมูล กรุณาโหลดใหม่");
        if(!Ui.Alive(this))return;Enabled=true;
        if(!Ui.Reason(this,"เหตุผลคืนข้อมูล",out string why)||!Ui.Review(this,"ยืนยันคืนข้อมูล",[("หมวด",ThaiDisplay.Word(scope),"ก่อนรายการ "+b)],why))return;
        Enabled=false;
        try{await api.Send($"/api/admin/characters/{id}/packed-restore","POST",new{backupId=b,editToken=token,reason=why});}
        catch(ApiException e) when(Ui.StaleToken(e)){throw new InvalidOperationException("ข้อมูลตัวละครเปลี่ยนระหว่างยืนยัน จึงไม่ได้คืนข้อมูล กรุณาปิดหน้าต่างนี้ โหลดข้อมูลล่าสุด แล้วตรวจก่อนคืนอีกครั้ง",e);}
        if(!Ui.Alive(this))return;DialogResult=DialogResult.OK;Close();
    });
}
