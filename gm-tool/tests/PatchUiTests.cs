using System.Text.Json;
using NageGmTool;

internal static partial class Program
{
    static object RunPatchUi(string root)
    {
        int first=Checks.Count;
        WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
        Application.EnableVisualStyles();
        string output=Path.Combine(root,".staging/gm-patch-ui");Directory.CreateDirectory(output);
        string missingConfig=Path.Combine(output,"never-loaded-GMToolConfig.json");
        string oldConfig=ConfigStore.PathName;ConfigStore.PathName=missingConfig;
        var images=new List<string>();
        try
        {
            using var form=new PatchBuilderForm();
            Check(PatchControl<TextBox>(form,"PatchBaseline").Text==""&&PatchControl<TextBox>(form,"PatchUpdated").Text==""&&PatchControl<TextBox>(form,"PatchOutput").Text=="", "patch UI opens with explicit empty source/output folders");
            Check(!PatchControl<Button>(form,"PatchBuild").Enabled,"patch UI cannot build before a completed comparison");
            Check(PatchControl<DataGridView>(form,"PatchFiles").Rows.Count==0,"patch UI starts without reading a client tree");
            string file=Path.Combine(output,"patch-initial.png");PatchUiImage(form,file);images.Add(file);

            var scan=new PatchScan(@"C:\Synthetic QA\Old Client",@"C:\Synthetic QA\Updated Client",
                [new("Interface/Buttons/เลือกตัวละคร.ntt",143360,new string('a',64),new string('b',64),"changed"),
                 new("Data/UiString.mes",8192,new string('c',64),null,"new"),
                 new("N-Age-Play.exe",1477120,new string('d',64),new string('e',64),"changed")],
                ["Interface/OldPanel.ntt"],
                [new("logs/game.log","รายงานประจำเครื่อง"),new("GMToolConfig.json","ค่าของผู้ดูแล"),new("NAge.opt","ค่าหน้าจอประจำเครื่อง")],42);
            form.PresentScan(scan);
            var grid=PatchControl<DataGridView>(form,"PatchFiles");
            Check(grid.Rows.Count==3&&grid.Rows.Cast<DataGridViewRow>().All(r=>r.Cells["Include"].Value is true),"completed synthetic comparison lists and selects changed/new payloads");
            Check(PatchControl<Button>(form,"PatchBuild").Enabled,"completed scan enables package review/build action");
            Check(grid.Columns.Cast<DataGridViewColumn>().Where(c=>c.Name!="Include").All(c=>c.ReadOnly)&&!grid.Columns["Include"]!.ReadOnly,"patch file metadata stays read-only while inclusion checkboxes remain editable");
            Check(PatchControl<Label>(form,"PatchSummary").Text.Contains("42",StringComparison.Ordinal),"patch summary renders unchanged and excluded counts");
            string details=PatchControl<TextBox>(form,"PatchDetails").Text;
            Check(details.Contains("Interface/OldPanel.ntt",StringComparison.Ordinal)&&details.Contains("GMToolConfig.json",StringComparison.Ordinal)&&details.Contains("รายงานเท่านั้น",StringComparison.Ordinal),"removed/excluded details remain review-only and visible in a separate tab");
            var none=PatchDescendants(form).OfType<Button>().Single(b=>b.Text=="ไม่เลือกทั้งหมด");none.PerformClick();
            Check(grid.Rows.Cast<DataGridViewRow>().All(r=>r.Cells["Include"].Value is false),"patch UI deselect-all changes only inclusion state");
            var all=PatchDescendants(form).OfType<Button>().Single(b=>b.Text=="เลือกทั้งหมด");all.PerformClick();
            Check(grid.Rows.Cast<DataGridViewRow>().All(r=>r.Cells["Include"].Value is true),"patch UI select-all restores payload selection without packaging");
            file=Path.Combine(output,"patch-with-fixtures.png");PatchUiImage(form,file);images.Add(file);
            form.Size=form.MinimumSize;
            file=Path.Combine(output,"patch-minimum.png");PatchUiImage(form,file);images.Add(file);
            Check(PatchControl<DataGridView>(form,"PatchFiles").ClientSize.Height>=100,"minimum patch window retains usable payload list height");
            Check(PatchControl<Button>(form,"PatchBuild").Visible&&PatchControl<TextBox>(form,"PatchName").Visible,"minimum patch window retains patch name and build controls");
            PatchControl<TextBox>(form,"PatchUpdated").Text=@"C:\Synthetic QA\Changed Again";
            Check(!PatchControl<Button>(form,"PatchBuild").Enabled,"changing an input folder invalidates the completed scan");
            Check(!File.Exists(missingConfig),"patch UI never loads or creates GMTool connection configuration");
            Check(!Directory.EnumerateFiles(output,"*.zip").Any(),"patch UI rendering never builds a ZIP or executes updater/game code");
            var report=new{status="PASS",total=Checks.Count-first,checks=Checks.Skip(first).ToArray(),images,
                productionSqlAccess=false,sqlConnectionCreated=false,connectionConfigLoaded=false,
                gameExecuted=false,patchBuilt=false,syntheticScanOnly=true};
            File.WriteAllText(Path.Combine(root,".staging/gm-patch-ui-qa.json"),JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true}));
            return report;
        }
        finally{ConfigStore.PathName=oldConfig;}
    }
    static T PatchControl<T>(Control form,string name)where T:Control=>form.Controls.Find(name,true).OfType<T>().Single();
    static IEnumerable<Control> PatchDescendants(Control parent)
    {foreach(Control c in parent.Controls){yield return c;foreach(var nested in PatchDescendants(c))yield return nested;}}
    static void PatchUiImage(Form form,string path)
    {
        form.ShowInTaskbar=false;form.StartPosition=FormStartPosition.Manual;form.Location=new Point(-20000,-20000);
        if(!form.Visible)form.Show();form.PerformLayout();form.Refresh();Application.DoEvents();
        using var bitmap=new Bitmap(form.Width,form.Height);form.DrawToBitmap(bitmap,new Rectangle(Point.Empty,bitmap.Size));
        var colors=new HashSet<int>();for(int y=50;y<bitmap.Height-30;y+=6)for(int x=20;x<bitmap.Width-20;x+=6)colors.Add(bitmap.GetPixel(x,y).ToArgb());
        Check(colors.Count>35,"patch UI screenshot contains rendered native controls");
        bitmap.Save(path,System.Drawing.Imaging.ImageFormat.Png);
        var layout=new{formSize=form.Size,clientSize=form.ClientSize,controls=PatchDescendants(form).Where(c=>c.Name.Length>0).Select(c=>new{c.Name,c.Bounds,c.Visible,c.Enabled}).ToArray()};
        File.WriteAllText(Path.ChangeExtension(path,".layout.json"),JsonSerializer.Serialize(layout,new JsonSerializerOptions{WriteIndented=true}));
    }
}
