using System.Net;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;

internal static partial class Program
{
    sealed class WorldPreviewHandler(string role,bool running,bool backups):HttpMessageHandler
    {
        public int Writes;
        public static JsonObject Definition(string resource,string id,bool running,bool backups)
        {
            var row=new JsonObject();var fields=new JsonArray();
            if(resource=="spawns")
            {
                row["posindex"]=int.Parse(id);row["npc_storeid"]=500;row["city"]=1;row["map"]=1;row["bd_id"]=37;row["layer"]=0;row["dir"]=0;
                row["cx"]=123.25f;row["cz"]=456.5f;row["minx"]=120f;row["minz"]=450f;row["maxx"]=130f;row["maxz"]=460f;
                for(int n=1;n<=10;n++)
                {
                    row["npc_id"+n]=n==1?10101:0;row["npc_n"+n]=n==1?4:0;
                    fields.Add(new JsonObject{["name"]="npc_n"+n,["label"]="จำนวนมอนสเตอร์ช่อง "+n,["type"]="integer",["min"]="0",["max"]="255",["nativeEvidence"]="test evidence 0041A930"});
                }
            }
            else
            {
                row["aindex"]=int.Parse(id);row["storeid"]=500;row["itemid"]=11001;row["maxstored"]=20;row["stored"]=5;
                row["sold"]=0;row["restored"]=0;row["keep"]=0;row["sold_cnt"]=17;row["sold_money"]="9007199254740993";
                fields.Add(new JsonObject{["name"]="maxstored",["label"]="สต็อกสูงสุด",["type"]="integer",["min"]="0",["max"]="32767",["nativeEvidence"]="test evidence 004292B0"});
            }
            return new(){["resource"]=resource,["id"]=int.Parse(id),["table"]=resource=="spawns"?"NpcPos":"StoreItem",["row"]=row,
                ["editToken"]=new string('B',64),["editableFields"]=fields,["gameRunning"]=running,["backupAvailable"]=backups};
        }
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken cancellationToken)
        {
            string path=request.RequestUri!.AbsolutePath;JsonNode body;
            if(path=="/api/csrf")body=new JsonObject{["token"]="world-preview-only"};
            else if(path is "/api/admin/login" or "/api/admin/logout")body=new JsonObject();
            else if(path=="/api/admin/me")body=new JsonObject{["name"]="preview",["role"]=role,["testing"]=true};
            else if(path=="/api/admin/content/items")body=new JsonArray();
            else if(path=="/api/admin/content/spawns")body=new JsonArray(new JsonObject{["id"]=70001,["name"]="จุดเกิด 70001",["map"]=1,["city"]=1,["npc_id1"]=10101,["npc_n1"]=4});
            else if(path=="/api/admin/content/shops")body=new JsonArray(new JsonObject{["id"]=70002,["name"]="สินค้าตัวอย่าง",["storeid"]=500,["itemid"]=11001,["maxstored"]=20,["stored"]=5});
            else if(path=="/api/admin/content/spawns/70001")body=Definition("spawns","70001",running,backups);
            else if(path=="/api/admin/content/shops/70002")body=Definition("shops","70002",running,backups);
            else if(path=="/api/admin/content/backups")body=new JsonArray();
            else throw new InvalidOperationException("Unexpected world UI fixture route: "+path);
            if(request.Method!=HttpMethod.Get&&path!="/api/admin/login"&&path!="/api/admin/logout")++Writes;
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK){Content=new StringContent(body.ToJsonString(),Encoding.UTF8,"application/json")});
        }
    }

    static object RunWorldUi(string root)
    {
        int first=Checks.Count;string output=Path.Combine(root,".staging/gm-world-ui");Directory.CreateDirectory(output);var images=new List<string>();
        Application.EnableVisualStyles();WindowsFormsSynchronizationContext.AutoInstall=false;SynchronizationContext.SetSynchronizationContext(null);
        foreach(var (label,role,running,backups) in new[]{("owner","owner",false,true),("viewer","viewer",false,true),("editor","editor",false,true),("running","owner",true,true),("missing-backup","owner",false,false)})
        {
            using var handler=new WorldPreviewHandler(role,running,backups);using var client=new ApiClient(handler);
            client.Login("preview","not-a-real-credential").GetAwaiter().GetResult();using var form=new ContentToolsForm(client);
            bool writable=role=="owner"&&!running&&backups;
            form.LoadDefinitionAsync("spawns","70001").GetAwaiter().GetResult();form.LoadInitialAsync().GetAwaiter().GetResult();
            Check(ContentControl<ComboBox>(form,"ContentResource").Items.Count==4,"world UI exposes four explicitly scoped resource catalogs");
            Check(ContentControl<DataGridView>(form,"ContentList").Rows[0].Cells["รหัส"].Value?.ToString()=="70001",label+" spawn catalog retains SQL identity above uint16");
            Check(ContentControl<Button>(form,"ContentSave").Enabled==writable,label+" spawn save respects owner/stopped/backup policy");
            Check(Enumerable.Range(1,10).All(n=>ContentControl<TextBox>(form,"ContentField_npc_n"+n).ReadOnly!=writable),label+" all ten spawn-count input roles follow policy");
            Check(form.Controls.Find("ContentField_cx",true).Length==0&&form.Controls.Find("ContentField_npc_id1",true).Length==0&&form.Controls.Find("ContentField_posindex",true).Length==0,
                label+" world editor keeps coordinates and native/SQL identity references read-only");
            Check(ContentControl<Button>(form,"ContentExportDraft").Enabled,label+" spawn definition can be exported only as an offline draft");
            string file=Path.Combine(output,"spawns-"+label+".png");ContentImage(form,file);images.Add(file);
            if(label=="owner")
            {
                var state=WorldPreviewHandler.Definition("spawns","70001",false,true);
                var changes=ContentFormData.Changes(state,new Dictionary<string,string>{{"npc_n1","5"},{"npc_n2","0"}});
                Check(changes.Count==1&&changes["npc_n1"]=="5","spawn draft emits only changed permitted counts");
                var draft=ContentFormData.Draft(state,changes);
                Check(!draft["readyToDeploy"]!.GetValue<bool>()&&!draft["newGameIdCreated"]!.GetValue<bool>()&&draft["needsClientValidation"]!.GetValue<bool>()&&draft["sourceDefinitionId"]!.ToString()=="70001",
                    "world draft never claims a new NPC ID, deployment or compiled map");
                Check(draft["sourceDefinition"]!["cx"]!.ToString()==state["row"]!["cx"]!.ToString(),"spawn draft preserves exact read-only coordinate scalar");
                foreach(var field in new[]{"posindex","map","cx","npc_id1"})
                {
                    try{ContentFormData.Changes(state,new Dictionary<string,string>{{field,"1"}});throw new Exception("Unexpected writable world reference");}
                    catch(ArgumentException){Check(true,"spawn draft rejects protected field "+field);}
                }
                foreach(var value in new[]{"-1","256","1.5"})
                {
                    try{ContentFormData.Changes(state,new Dictionary<string,string>{{"npc_n1",value}});throw new Exception("Unexpected invalid spawn count");}
                    catch(ArgumentException){Check(true,"spawn draft rejects unsupported byte-progress count "+value);}
                }
                form.Size=form.MinimumSize;file=Path.Combine(output,"spawns-owner-minimum.png");ContentImage(form,file);images.Add(file);
                var fields=ContentControl<TableLayoutPanel>(form,"ContentEditableFields");var viewport=(ScrollableControl)fields.Parent!;
                viewport.ScrollControlIntoView(ContentControl<TextBox>(form,"ContentField_npc_n10"));
                Check(viewport.VerticalScroll.Visible&&viewport.AutoScrollPosition.Y<0,"minimum-size spawn view scrolls to tenth count input");
                file=Path.Combine(output,"spawns-owner-minimum-scrolled.png");ContentImage(form,file);images.Add(file);
            }
            form.LoadDefinitionAsync("shops","70002").GetAwaiter().GetResult();form.LoadInitialAsync().GetAwaiter().GetResult();
            Check(ContentControl<DataGridView>(form,"ContentList").Rows[0].Cells["รหัส"].Value?.ToString()=="70002",label+" NPC shop identity is not truncated to game item ID");
            Check(ContentControl<Button>(form,"ContentSave").Enabled==writable&&ContentControl<TextBox>(form,"ContentField_maxstored").ReadOnly!=writable,
                label+" shop max-stock edit follows owner/stopped/backup policy");
            Check(form.Controls.Find("ContentField_stored",true).Length==0&&form.Controls.Find("ContentField_itemid",true).Length==0&&form.Controls.Find("ContentField_sold_money",true).Length==0,
                label+" item references, current stock and money counters remain immutable");
            string scope=ContentControl<Label>(form,"ContentScopePolicy").Text;
            string selectedKind=ContentControl<ComboBox>(form,"ContentResource").SelectedItem?.ToString()??"";
            Check(selectedKind.Contains("NPC",StringComparison.Ordinal)&&(label!="owner"||scope.Contains("ออฟไลน์",StringComparison.Ordinal)),label+" NPC shop scope does not claim offline player-stall support");
            file=Path.Combine(output,"shops-"+label+".png");ContentImage(form,file);images.Add(file);
            if(label=="owner")
            {
                var state=WorldPreviewHandler.Definition("shops","70002",false,true);
                var draft=ContentFormData.Draft(state,new Dictionary<string,string>{{"maxstored","25"}});
                Check(draft["sourceDefinition"]!["sold_money"]!.ToString()=="9007199254740993"&&draft["requiredChecks"]!.ToJsonString().Length>0,
                    "shop draft retains exact bigint sale counter without changing it");
                foreach(var field in new[]{"aindex","storeid","itemid","stored","sold_money"})
                {
                    try{ContentFormData.Changes(state,new Dictionary<string,string>{{field,"1"}});throw new Exception("Unexpected writable shop reference");}
                    catch(ArgumentException){Check(true,"shop draft rejects protected field "+field);}
                }
            }
            Check(handler.Writes==0,label+" world preview/draft sends no mutation request");
        }
        var report=new{status="PASS",total=Checks.Count-first,checks=Checks.Skip(first).ToArray(),images,productionSqlAccess=false,gameExecuted=false};
        File.WriteAllText(Path.Combine(root,".staging/gm-world-ui-qa.json"),JsonSerializer.Serialize(report,new JsonSerializerOptions{WriteIndented=true}));return report;
    }
}
