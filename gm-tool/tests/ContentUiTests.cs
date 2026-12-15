using System.Net;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;

internal static partial class Program
{
    sealed class ContentPreviewHandler(string role="owner",bool running=false,bool backups=true):HttpMessageHandler
    {
        public int Writes;
        public int LegacyItemSearchCalls;
        public static JsonObject Definition(string resource,string id,bool running,bool backups)
        {
            JsonObject row=resource=="items"
                ?new(){["ItemID"]=int.Parse(id),["ItemName"]="เสื้อต้นแบบ",["durability"]=100.0,["maxcount"]=1.0,["catag"]=2,["item_part"]=3,["New_File_Name"]="shirt001.bmp",["char_obj"]=12,["char_tex"]=4}
                :new(){["nindex"]=99,["propid"]=int.Parse(id),["k_name"]="มอนสเตอร์ต้นแบบ",["e_name"]="Training NPC",["level"]=30,["ap"]=120,["dp"]=80,["hp"]=5000,["exp"]="10000",["model_index"]=9,["table_index"]=9,["norm_drop"]=3};
            JsonArray fields=[];
            foreach(var (name,label,min,max) in resource=="items"
                ?new[]{("durability","ความทนทานสูงสุด",0L,32767L),("maxcount","จำนวนสูงสุดต่อกอง",1L,255L)}
                :new[]{("level","ระดับมอนสเตอร์",0L,65535L),("ap","พลังโจมตี",0L,65535L),("dp","พลังป้องกัน",0L,65535L),("hp","HP สูงสุด",0L,(long)int.MaxValue),("exp","EXP ที่ได้รับ",0L,(long)int.MaxValue)})
                fields.Add(new JsonObject{["name"]=name,["label"]=label,["type"]="integer",["min"]=min,["max"]=max});
            return new(){["resource"]=resource,["id"]=int.Parse(id),["table"]=resource=="items"?"iteminfo":"npcinfo",["row"]=row,["editToken"]=new string('A',64),["editableFields"]=fields,["gameRunning"]=running,["backupAvailable"]=backups};
        }
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken cancellationToken)
        {
            string path=request.RequestUri!.AbsolutePath;
            JsonNode body;
            if(path=="/api/csrf")body=new JsonObject{["token"]="isolated-preview"};
            else if(path=="/api/admin/login"||path=="/api/admin/logout")body=new JsonObject();
            else if(path=="/api/admin/me")body=new JsonObject{["name"]="preview",["role"]=role,["testing"]=true};
            else if(path=="/api/admin/capabilities")body=new JsonObject{["version"]=2,["contentEditor"]=true};
            else if(path=="/api/admin/status")body=new JsonObject{["gameRunning"]=false,["gameStatus"]="ฐานตัวอย่างแยก",["warning"]="ข้อมูลตัวอย่าง",["counts"]=new JsonObject{["accounts"]=0,["characters"]=0,["gms"]=0,["audits"]=0}};
            else if(path=="/api/admin/content/items")body=new JsonArray(new JsonObject{["id"]=1000,["name"]="เสื้อต้นแบบ",["catag"]=2,["item_part"]=3});
            else if(path=="/api/admin/content/npcs")body=new JsonArray(new JsonObject{["id"]=3001,["name"]="มอนสเตอร์ต้นแบบ",["level"]=30,["hp"]=5000});
            else if(path=="/api/admin/content/items/1000")body=Definition("items","1000",running,backups);
            else if(path=="/api/admin/content/npcs/3001")body=Definition("npcs","3001",running,backups);
            else if(path=="/api/admin/content/backups")body=new JsonArray();
            else if(path=="/api/admin/items")
            {
                ++LegacyItemSearchCalls;
                var match=System.Text.RegularExpressions.Regex.Match(request.RequestUri.Query,@"(?:^\?|&)q=([0-9]+)");
                if(!match.Success)throw new InvalidOperationException("Thai item search did not use a numeric catalog ID");
                body=new JsonArray(new JsonObject{["ItemID"]=int.Parse(match.Groups[1].Value),["ItemName"]="เสื้อต้นแบบ",["catag"]=2,["item_part"]=3});
            }
            else throw new InvalidOperationException("Unexpected preview route: "+path);
            if(request.Method!=HttpMethod.Get&&path!="/api/admin/login"&&path!="/api/admin/logout")++Writes;
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(body.ToJsonString(),Encoding.UTF8,"application/json")});
        }
    }
    static T ContentControl<T>(Control root,string name) where T:Control =>
        root.Controls.Find(name,true).OfType<T>().Single();
    static void ContentImage(Form form,string path)
    {
        form.ShowInTaskbar=false;form.StartPosition=FormStartPosition.Manual;form.Location=new Point(-20000,-20000);
        if(!form.Visible)form.Show();
        form.PerformLayout();form.Refresh();Application.DoEvents();
        using var bitmap=new Bitmap(form.Width,form.Height);
        form.DrawToBitmap(bitmap,new Rectangle(Point.Empty,bitmap.Size));
        var colors=new HashSet<int>();
        for(int y=80;y<bitmap.Height-40;y+=5)for(int x=20;x<bitmap.Width-20;x+=5)colors.Add(bitmap.GetPixel(x,y).ToArgb());
        Check(colors.Count>35,"native content preview contains rendered controls rather than a blank form");
        bitmap.Save(path,System.Drawing.Imaging.ImageFormat.Png);
        if(form.Controls.Find("ContentEditableFields",true).OfType<TableLayoutPanel>().FirstOrDefault() is {} fields)
        {
            var scroll=(ScrollableControl)fields.Parent!;
            var layout=new{formClient=form.ClientSize,fieldPanel=scroll.Bounds,fieldClient=scroll.ClientSize,fields=fields.Bounds,scrollVisible=scroll.VerticalScroll.Visible,
                siblings=scroll.Parent!.Controls.Cast<Control>().Select(x=>new{x.Name,x.Dock,x.Bounds}).ToArray()};
            File.WriteAllText(Path.ChangeExtension(path,".layout.json"),JsonSerializer.Serialize(layout,new JsonSerializerOptions{WriteIndented=true}));
        }
    }
    static object RunContentUi(string root)
    {
        int first=Checks.Count;
        WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
        Application.EnableVisualStyles();
        string output=Path.Combine(root,".staging/gm-content-ui");Directory.CreateDirectory(output);
        var images=new List<string>();
        foreach(var (label,role,running,backups) in new[]{("owner","owner",false,true),("viewer","viewer",false,true),("running","owner",true,true),("missing-backup","owner",false,false)})
        {
            using var handler=new ContentPreviewHandler(role,running,backups);
            using var client=new ApiClient(handler);
            client.Login("preview","preview-not-a-real-password").GetAwaiter().GetResult();
            using var form=new ContentToolsForm(client);
            form.LoadInitialAsync().GetAwaiter().GetResult();
            Check(ContentControl<DataGridView>(form,"ContentList").Rows.Count==1,label+" search renders one scoped fixture");
            form.LoadDefinitionAsync("items","1000").GetAwaiter().GetResult();
            Check(ContentControl<Button>(form,"ContentSave").Enabled==(role=="owner"&&!running&&backups),label+" item save follows owner/stopped/backup state");
            Check(ContentControl<TextBox>(form,"ContentField_durability").ReadOnly!=(role=="owner"&&!running&&backups),label+" item input writeability matches save state");
            Check(ContentControl<Button>(form,"ContentExportDraft").Enabled,label+" can export a nondeployed template");
            string file=Path.Combine(output,"items-"+label+".png");ContentImage(form,file);images.Add(file);
            if(label=="owner")
            {
                var state=ContentPreviewHandler.Definition("items","1000",false,true);
                var changes=ContentFormData.Changes(state,new Dictionary<string,string>{{"maxcount","32"},{"durability","100"}});
                Check(changes.Count==1&&changes["maxcount"]=="32","draft/input validation emits only changed numeric fields");
                var draft=ContentFormData.Draft(state,changes);
                Check(draft["readyToDeploy"]!.GetValue<bool>()==false&&draft["newGameIdCreated"]!.GetValue<bool>()==false,"template export never claims a new game ID or ready patch");
                Check(draft["sourceDefinition"]!["char_obj"]!.GetValue<int>()==12,"draft preserves model reference without applying it");
                try{ContentFormData.Changes(state,new Dictionary<string,string>{{"ItemID","1001"}});throw new Exception("ID unexpectedly editable");}catch(ArgumentException){Check(true,"identity cannot be submitted through content form validation");}
                try{ContentFormData.Changes(state,new Dictionary<string,string>{{"maxcount","1.5"}});throw new Exception("fraction unexpectedly accepted");}catch(ArgumentException){Check(true,"fraction rejected for integer-only input");}
                form.LoadDefinitionAsync("npcs","3001").GetAwaiter().GetResult();
                form.LoadInitialAsync().GetAwaiter().GetResult();
                Check(form.Controls.Find("ContentField_hp",true).Length==1&&form.Controls.Find("ContentField_model_index",true).Length==0,"NPC editor shows supported HP but no editable model/ID");
                file=Path.Combine(output,"npcs-owner.png");ContentImage(form,file);images.Add(file);
                form.Size=form.MinimumSize;file=Path.Combine(output,"npcs-owner-minimum.png");ContentImage(form,file);images.Add(file);
                var fields=ContentControl<TableLayoutPanel>(form,"ContentEditableFields");var viewport=(ScrollableControl)fields.Parent!;
                viewport.ScrollControlIntoView(ContentControl<TextBox>(form,"ContentField_exp"));
                Check(viewport.AutoScrollPosition.Y<0,"minimum-size NPC view scrolls to the final editable field");
                file=Path.Combine(output,"npcs-owner-minimum-scrolled.png");ContentImage(form,file);images.Add(file);
                using(var main=new MainForm(client))
                {
                    var tabs=main.Controls.OfType<TabControl>().Single();tabs.SelectedTab=tabs.TabPages.Cast<TabPage>().Single(p=>p.Text=="ไอเท็ม / มอนสเตอร์");
                    file=Path.Combine(output,"main-content-entry.png");ContentImage(main,file);images.Add(file);
                }
                form.LoadDefinitionAsync("items","1000").GetAwaiter().GetResult();
                ContentControl<TextBox>(form,"ContentSearch").Text="เสื้อ";
                form.LoadInitialAsync().GetAwaiter().GetResult();
                Check(handler.LegacyItemSearchCalls>0&&ContentControl<DataGridView>(form,"ContentList").Rows.Count>0,"content item search preserves existing Thai-name lookup");
            }
            Check(handler.Writes==0,label+" preview and draft never send mutation requests");
        }
        ConfigStore.PathName=Path.Combine(output,"preview-GMToolConfig.json");
        using(var config=new ConfigurationForm(new ConnectionProfile{Host="127.0.0.1",Authentication="Windows",Encrypt=false}))
        {
            Check(Descendants(config).OfType<Button>().Any(b=>b.Text=="อัปเดตตารางเครื่องมือ"),"configuration exposes additive content-schema setup without replacing owner credentials");
            string file=Path.Combine(output,"configuration-schema-update.png");ContentImage(config,file);images.Add(file);
            var button=Descendants(config).OfType<Button>().Single(b=>b.Text=="อัปเดตตารางเครื่องมือ");
            var viewport=button.Parent;while(viewport!=null&&viewport is not ScrollableControl { AutoScroll:true })viewport=viewport.Parent;
            ((ScrollableControl)viewport!).ScrollControlIntoView(button);
            file=Path.Combine(output,"configuration-schema-update-scrolled.png");ContentImage(config,file);images.Add(file);
        }
        var report=new{status="PASS",total=Checks.Count-first,checks=Checks.Skip(first).ToArray(),images,productionSqlAccess=false,gameExecuted=false};
        File.WriteAllText(Path.Combine(root,".staging/gm-content-ui-qa.json"),JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true}));
        return report;
    }
    static IEnumerable<Control> Descendants(Control parent)
    {foreach(Control child in parent.Controls){yield return child;foreach(var nested in Descendants(child))yield return nested;}}
}
