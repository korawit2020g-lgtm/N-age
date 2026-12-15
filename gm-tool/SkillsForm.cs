using System.Globalization;
using System.Text.Json.Nodes;

namespace NageGmTool;
// Numeric change detection for the skills grid: "0100" equals "100", and rows that did not
// change are never validated (legacy over-cap values must not block unrelated edits).
internal static class SkillEdits
{
    public static bool Same(string? text,string? old)
    {
        string a=(text??"").Trim(),b=(old??"").Trim();
        if(a==b)return true;
        return long.TryParse(a,NumberStyles.None,CultureInfo.InvariantCulture,out long x)&&long.TryParse(b,NumberStyles.Integer,CultureInfo.InvariantCulture,out long y)&&x==y;
    }
    // Returns false when unchanged; throws only when a changed value is invalid.
    public static bool Changed(string? text,string? old,long min,long max,string error,out long value)
    {
        value=0;
        if(Same(text,old))return false;
        if(!long.TryParse((text??"").Trim(),NumberStyles.None,CultureInfo.InvariantCulture,out value)||value<min||value>max)throw new ArgumentException(error);
        return true;
    }
}
sealed class SkillsForm:Form
{
    readonly ApiClient api;readonly int id;
    readonly DataGridView basic=Ui.Grid(),special=Ui.Grid();readonly NumericUpDown available=PackedUi.Number(0,255);
    readonly TextBox reason=Ui.Input();readonly Label title=Ui.Label("กำลังโหลด…",true);
    JsonNode? snapshot;bool filling;
    public SkillsForm(ApiClient client,int characterId)
    {
        api=client;id=characterId;Ui.Form(this,"Nage9 GMTool — สกิล",new Size(1080,760));
        var layout=new TableLayoutPanel{Dock=DockStyle.Fill,RowCount=4,ColumnCount=1,Padding=new Padding(12)};
        layout.RowStyles.Add(new(SizeType.Absolute,50));layout.RowStyles.Add(new(SizeType.Absolute,55));layout.RowStyles.Add(new(SizeType.Percent,100));layout.RowStyles.Add(new(SizeType.Absolute,190));
        var bar=new FlowLayoutPanel{Dock=DockStyle.Fill};
        bar.Controls.Add(Ui.Button("โหลดข้อมูลล่าสุด",async(_,_)=>{if(Dirty()&&MessageBox.Show(this,"ทิ้งค่าสกิลที่ยังไม่บันทึกและโหลดใหม่?","โหลดใหม่",MessageBoxButtons.YesNo)!=DialogResult.Yes)return;await PackedUi.Work(this,LoadState);}));
        var max=Ui.Button("ตั้งค่าสูงสุดทั้งหมด",(_,_)=>SetAll(true),true);max.Enabled=api.IsOwner;bar.Controls.Add(max);
        var reset=Ui.Button("รีเซ็ตสกิลทั้งหมด",(_,_)=>SetAll(false));reset.Enabled=api.IsOwner;bar.Controls.Add(reset);
        var backups=Ui.Button("สำรอง / คืนข้อมูล…",async(_,_)=>{using var f=new PackedBackupsForm(api,id,"skills");if(f.ShowDialog(this)==DialogResult.OK)await PackedUi.Work(this,LoadState);});backups.Enabled=api.IsOwner;bar.Controls.Add(backups);
        var tabs=new TabControl{Dock=DockStyle.Fill};var p1=new TabPage("ทักษะพื้นฐาน / EXP");var p2=new TabPage("สกิลพิเศษตามสาย");p1.Controls.Add(basic);p2.Controls.Add(special);tabs.TabPages.AddRange([p1,p2]);
        var bottom=Ui.Flow(true);var line=new FlowLayoutPanel{AutoSize=true,Width=1000};line.Controls.Add(Ui.Label("แต้มสกิลคงเหลือ"));line.Controls.Add(available);available.Enabled=api.IsOwner;
        bottom.Controls.Add(line);var whyLine=new FlowLayoutPanel{AutoSize=true,Width=1000};whyLine.Controls.Add(Ui.Label("เหตุผล"));reason.Width=750;reason.MaxLength=250;whyLine.Controls.Add(reason);bottom.Controls.Add(whyLine);
        var save=Ui.Button("ตรวจค่าสกิลก่อนบันทึก (Ctrl+S)",async(_,_)=>await Save(),true);save.Enabled=api.IsOwner;bottom.Controls.Add(save);bottom.Controls.Add(Ui.Label("Owner เท่านั้น • หยุดเกมก่อนแก้ • เป็นการตั้งค่า GM ข้ามค่าใช้จ่าย/เงื่อนไขการเรียน แต่จำกัดแต้มต่อสกิลตามตารางจริง"));
        layout.Controls.Add(title,0,0);layout.Controls.Add(bar,0,1);layout.Controls.Add(tabs,0,2);layout.Controls.Add(bottom,0,3);Controls.Add(layout);
        basic.ReadOnly=false;special.ReadOnly=false;basic.DataError+=(_,e)=>{e.ThrowException=false;};special.DataError+=(_,e)=>{e.ThrowException=false;};
        basic.CurrentCellDirtyStateChanged+=(_,_)=>{if(basic.IsCurrentCellDirty)basic.CommitEdit(DataGridViewDataErrorContexts.Commit);};
        basic.CellValueChanged+=(_,e)=>
        {
            if(filling||e.RowIndex<0||basic.Columns[e.ColumnIndex].Name!="setLevel"||snapshot==null)return;
            string selected=basic.Rows[e.RowIndex].Cells["setLevel"].Value?.ToString()??"—";
            if(selected=="—")return;
            var levels=snapshot["basic"]![e.RowIndex]!["levels"]!.AsArray();var level=levels.FirstOrDefault(x=>x!["level"]!.ToString()==selected);
            if(level!=null)basic.Rows[e.RowIndex].Cells["exp"].Value=level["exp"]!.ToString();
        };
        FormClosing+=(_,e)=>{if(Dirty()&&MessageBox.Show(this,"ทิ้งค่าสกิลที่ยังไม่บันทึก?","สกิล",MessageBoxButtons.YesNo)!=DialogResult.Yes)e.Cancel=true;};
        Shown+=async(_,_)=>await PackedUi.Work(this,LoadState);
    }
    protected override bool ProcessCmdKey(ref Message msg,Keys keyData)
    {
        if(api.IsOwner&&snapshot!=null)
        {
            if(keyData==(Keys.Control|Keys.S)){_ = Save();return true;}
            if(keyData==(Keys.Control|Keys.M)){SetAll(true);return true;}
        }
        return base.ProcessCmdKey(ref msg,keyData);
    }
    void TextColumn(DataGridView g,string key,string label,bool writable=false)
    {g.Columns.Add(new DataGridViewTextBoxColumn{Name=key,HeaderText=label,ReadOnly=!writable||!api.IsOwner,SortMode=DataGridViewColumnSortMode.NotSortable});}
    async Task LoadState()
    {
        snapshot=await api.Send($"/api/admin/characters/{id}/skills");filling=true;
        try
        {
            int klass=snapshot["baseSkill"]!.GetValue<int>();
            title.Text=$"{snapshot["name"]}  /  สกิลสาย {klass}"+(snapshot["gameRunning"]!.GetValue<bool>()?"  ·  เกมกำลังทำงาน":"");
            basic.Tag=new DisplayOptions(TableView.BasicSkills);special.Tag=new DisplayOptions(TableView.SpecialSkills,SkillClass:klass);
            basic.Rows.Clear();basic.Columns.Clear();special.Rows.Clear();special.Columns.Clear();
            TextColumn(basic,"index","ช่อง");TextColumn(basic,"name","ทักษะ");TextColumn(basic,"level","ระดับอ้างอิง");TextColumn(basic,"exp","EXP ใหม่",true);
            basic.Columns.Add(new DataGridViewComboBoxColumn{Name="setLevel",HeaderText="เลือกเลเวลจากตาราง",ReadOnly=!api.IsOwner,SortMode=DataGridViewColumnSortMode.NotSortable,FlatStyle=FlatStyle.Flat});
            foreach(var b in snapshot["basic"]!.AsArray())
            {
                int n=basic.Rows.Add(b!["index"]!.ToString(),b["name"]!.ToString(),b["level"]!.ToString(),b["exp"]!.ToString());
                var cell=(DataGridViewComboBoxCell)basic.Rows[n].Cells["setLevel"];cell.Items.Add("—");foreach(var level in b["levels"]!.AsArray())cell.Items.Add(level!["level"]!.ToString());cell.Value="—";
            }
            TextColumn(special,"id","ID");TextColumn(special,"name","สกิล");TextColumn(special,"current","แต้มเดิม");TextColumn(special,"max","สูงสุด");TextColumn(special,"points","แต้มใหม่",true);TextColumn(special,"need","ต้องการทักษะระดับ");
            foreach(var b in snapshot["special"]!.AsArray())special.Rows.Add(b!["id"]!.ToString(),b["name"]!.ToString(),b["points"]!.ToString(),b["maxPoints"]!.ToString(),b["points"]!.ToString(),b["needSkillLevel"]!.ToString());
            available.Value=snapshot["availablePoints"]!.GetValue<int>();reason.Clear();
        }finally{filling=false;}
    }
    bool Dirty()
    {
        if(snapshot==null||filling)return false;
        basic.EndEdit();special.EndEdit();
        return available.Value!=snapshot["availablePoints"]!.GetValue<int>()||basic.Rows.Cast<DataGridViewRow>().Any(r=>!SkillEdits.Same(r.Cells["exp"].Value?.ToString(),snapshot["basic"]![r.Index]!["exp"]!.ToString()))||special.Rows.Cast<DataGridViewRow>().Any(r=>!SkillEdits.Same(r.Cells["points"].Value?.ToString(),r.Cells["current"].Value?.ToString()));
    }
    void SetAll(bool max)
    {
        if(snapshot==null||!api.IsOwner)return;filling=true;
        try
        {
            foreach(DataGridViewRow r in basic.Rows)
            {
                var levels=snapshot["basic"]![r.Index]!["levels"]!.AsArray();
                var target=levels.OrderBy(x=>int.Parse(x!["level"]!.ToString())).LastOrDefault();
                r.Cells["exp"].Value=max?target?["exp"]?.ToString()??"0":"0";r.Cells["setLevel"].Value="—";
            }
            foreach(DataGridViewRow r in special.Rows)r.Cells["points"].Value=max?r.Cells["max"].Value:"0";
        }finally{filling=false;}
    }
    async Task Save()=>await PackedUi.Work(this,async()=>
    {
        if(snapshot==null||!api.IsOwner)return;basic.EndEdit();special.EndEdit();string why=PackedUi.Reason(reason);
        var exps=new Dictionary<string,string>();var points=new Dictionary<string,int>();var changes=new List<(string,string,string)>();
        foreach(DataGridViewRow r in basic.Rows)
        {
            string old=snapshot["basic"]![r.Index]!["exp"]!.ToString();
            if(!SkillEdits.Changed(r.Cells["exp"].Value?.ToString(),old,0,int.MaxValue,"EXP ทักษะต้องเป็นจำนวนเต็ม 0–2147483647",out long exp))continue;
            exps[r.Index.ToString()]=exp.ToString(CultureInfo.InvariantCulture);changes.Add((ThaiDisplay.Word(r.Cells["name"].Value!.ToString()!)+" EXP",old,exps[r.Index.ToString()]));
        }
        foreach(DataGridViewRow r in special.Rows)
        {
            string old=r.Cells["current"].Value!.ToString()!;
            if(!SkillEdits.Changed(r.Cells["points"].Value?.ToString(),old,0,int.Parse(r.Cells["max"].Value!.ToString()!),"แต้มสกิลอยู่นอกช่วงที่กำหนด: "+r.Cells["name"].Value,out long parsed))continue;
            int value=(int)parsed;points[r.Cells["id"].Value!.ToString()!]=value;changes.Add((ThaiDisplay.SkillName(snapshot["baseSkill"]!.GetValue<int>(),r.Cells["id"].Value!.ToString()!,r.Cells["name"].Value!.ToString()!),old,value.ToString()));
        }
        int? free=available.Value==snapshot["availablePoints"]!.GetValue<int>()?null:(int)available.Value;if(free!=null)changes.Add(("แต้มคงเหลือ",snapshot["availablePoints"]!.ToString(),free.ToString()!));
        if(changes.Count==0)throw new ArgumentException("ยังไม่มีข้อมูลเปลี่ยน");Enabled=true;
        if(!Ui.Review(this,"ยืนยันแก้สกิล "+snapshot["name"],changes,why))return;Enabled=false;
        await api.Send($"/api/admin/characters/{id}/skills","PATCH",new{basicExp=exps,points,availablePoints=free,editToken=snapshot["editToken"]!.ToString(),reason=why});
        // A committed update is already backed up; do not retry from an old form.
        snapshot=null;
        try{await LoadState();MessageBox.Show(this,"บันทึกสกิลและสำรองก่อนแก้แล้ว");}catch{MessageBox.Show(this,"บันทึกสำเร็จ แต่โหลดใหม่ไม่สำเร็จ กรุณาเปิดตัวละครอีกครั้ง");Close();}
    });
}
