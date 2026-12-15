using System.Net;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using NageGmTool;

internal static partial class Program
{
    sealed class ItemReadHandler(Dictionary<int,string> originals):HttpMessageHandler
    {
        public readonly List<string> Requests=[];
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request,CancellationToken cancellationToken)
        {
            lock(Requests)Requests.Add(request.Method+" "+request.RequestUri!.PathAndQuery);
            await Task.Delay(2,cancellationToken);
            if(request.Method!=HttpMethod.Get)throw new Exception("Localization must never write");
            string q=Uri.UnescapeDataString(request.RequestUri!.Query[3..]);
            var rows=int.TryParse(q,out int id)?new JsonArray(new JsonObject{["ItemID"]=id,["ItemName"]=originals.GetValueOrDefault(id,"测试"),["maxcount"]=50,["durability"]=0}):new JsonArray();
            return new(HttpStatusCode.OK){Content=new StringContent(rows.ToJsonString(),Encoding.UTF8,"application/json")};
        }
    }
    static async Task<object> RunThaiDisplay(string root)
    {
        var catalog=JsonNode.Parse(File.ReadAllText(Path.Combine(root,".staging/gm-display-catalog.json")))!;
        var maps=catalog["maps"]!.AsArray();string mapsBefore=maps.ToJsonString();
        Check(maps.Count==31&&ThaiDisplay.Maps.Count==31,"all 31 map IDs have Thai display names");
        foreach(var row in maps)
        {
            string display=ThaiDisplay.Format(new(TableView.Maps),"mapname",row!["mapname"]!.ToString(),key=>row[key]!.ToString());
            Check(!ThaiDisplay.HasChinese(display)&&display.Any(c=>c is >= '\u0e00' and <= '\u0e7f'),"map "+row["mid"]+" has readable Thai display");
        }
        Check(maps.ToJsonString()==mapsBefore,"map localization does not mutate source JSON or IDs");
        using(var grid=Ui.Grid())
        {
            grid.BindingContext=new BindingContext();Ui.Bind(grid,maps,TableView.Maps);
            Check(grid.Columns["mapname"]!.HeaderText=="ชื่อแผนที่"&&grid.Columns["mid"]!.HeaderText=="รหัสแผนที่","map headers use Thai while column keys remain stable");
            Check(grid.Rows[0].Cells["mapname"].Value!.ToString()=="波本"&&grid.Rows[0].Cells["mapname"].FormattedValue!.ToString()=="เมืองบอบอน","native grid displays Thai and keeps original map name as raw value");
            var gms=new JsonArray(new JsonObject{["mpropid"]=100001,["mlogin_id"]="諸華團",["ac_1"]=0,["editToken"]="unchanged"},new JsonObject{["mpropid"]=10002,["mlogin_id"]="wonderfl",["ac_1"]=1});
            string before=gms.ToJsonString();Ui.Bind(grid,gms,TableView.Gms);
            grid.ClearSelection();grid.Rows[0].Selected=true;
            Check(grid.Rows[0].Cells["mlogin_id"].FormattedValue!.ToString()=="บัญชี GM เดิม รหัส 100001","Chinese GM login is shown as an explicit Thai display label");
            Check(Ui.Selected(grid,"mlogin_id")=="諸華團"&&gms.ToJsonString()==before,"edit and copy logic still receive the exact real GM login");
            Check(grid.Rows[1].Cells["mlogin_id"].FormattedValue!.ToString()=="wonderfl","existing Latin GM login remains unchanged");
            grid.Tag=new DisplayOptions(TableView.Gms,true);
            Check(grid.Rows[0].Cells["mlogin_id"].FormattedValue!.ToString()=="諸華團","show-original option reveals exact source identity");
        }
        var items=catalog["items"]!.AsArray();int chinese=0;var remaining=new List<string>();
        foreach(var item in items)
        {
            string before=item!["ItemName"]!.ToString(),translated=ThaiDisplay.ItemName(before);
            if(ThaiDisplay.HasChinese(before)){chinese++;if(ThaiDisplay.HasChinese(translated))remaining.Add(item["ItemID"]!.ToString());}
        }
        Check(ItemTranslations.Count==items.Count&&items.Count==18710,"all 18710 catalog item IDs are indexed for offline Thai name search");
        Check(chinese==17493&&remaining.Count==0,"all 17493 Chinese-named source items have non-Chinese display translations");
        Check(ThaiDisplay.ItemName("三明治")=="แซนวิช"&&ThaiDisplay.ItemName("青铜手套+1")=="ถุงมือสำริด+1","food and equipment names translate with upgrade suffix retained");
        Check(ThaiDisplay.ItemName("彩虹机车(红)钥匙")=="กุญแจมอเตอร์ไซค์สายรุ้งสีแดง","vehicle color and key role are retained in Thai");
        Check(ThaiDisplay.ItemName("女校服上衣(M)")=="เสื้อนักเรียนหญิง (M)","source item codes remain intact even when original gender labels conflict");
        Check(ItemTranslations.SearchIds("แซนวิช").Contains(11001),"Thai item-name search resolves the correct source item ID");
        Check(ItemTranslations.SearchIds("ไม่พบชื่อไอเทมนี้แน่นอน").Length==0,"unknown Thai search returns no invented matches");
        var originals=items.ToDictionary(x=>x!["ItemID"]!.GetValue<int>(),x=>x!["ItemName"]!.ToString());
        using(var handler=new ItemReadHandler(originals))using(var reader=new ApiClient(handler))
        {
            var found=await ItemTranslations.Search(reader,"แซนวิช");
            Check(found.Any(x=>x!["ItemID"]!.GetValue<int>()==11001)&&found.All(x=>x!["ItemName"]!.ToString()==originals[x["ItemID"]!.GetValue<int>()]),"Thai search fetches verified source IDs and retains original item names in payloads");
            Check(handler.Requests.All(x=>x.StartsWith("GET /api/admin/items?q=")&&int.TryParse(x[(x.IndexOf('=')+1)..],out _)),"Thai search sends only read-only numeric ID lookups");
            int calls=handler.Requests.Count;await ItemTranslations.Search(reader,"ไม่มีไอเทมชื่อนี้");
            Check(handler.Requests.Count==calls,"unmatched Thai search performs no SQL/API query");
        }
        Check(ThaiDisplay.SkillName(0,"1","PowerUp")=="เพิ่มพลังโจมตี"&&ThaiDisplay.Word("Martial")=="ศิลปะการต่อสู้","basic and readable special skill names are localized");
        Check(ThaiDisplay.SkillName(6,"7","???????")=="สกิลจักระ รหัส 7 (ชื่อเดิมอ่านไม่ได้)","destroyed source skill names are identified honestly instead of inventing a skill name");
        using(var client=new ApiClient("http://localhost"))using(var admin=new AdminForm(client,new JsonObject{["Id"]=1,["UserName"]="owner",["Role"]="owner",["Enabled"]=true}))
        {
            IEnumerable<Control> Descendants(Control control)=>control.Controls.Cast<Control>().SelectMany(c=>new[]{c}.Concat(Descendants(c)));
            var roles=Descendants(admin).OfType<ComboBox>().Single();
            Check(roles.SelectedItem!.ToString()=="owner"&&roles.GetItemText(roles.SelectedItem)=="เจ้าของระบบ (owner)","role picker displays Thai and retains the exact authorization value");
        }
        Check(ThaiDisplay.Headers.Keys.All(k=>!ThaiDisplay.HasChinese(ThaiDisplay.Header(k))),"all named catalog columns have non-Chinese Thai headings");
        return new{status="PASS",version="3.1.0",total=Checks.Count,checks=Checks,mapCount=31,itemCount=items.Count,chineseSourceItemCount=chinese,untranslatedChineseSourceItemCount=remaining.Count,localizationOnly=true,sqlWritesPerformed=false,accountIdsRenamed=false};
    }
}
