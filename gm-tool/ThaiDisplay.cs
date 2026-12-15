using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace NageGmTool;

enum TableView { General, Maps, Gms, Items, Inventory, BasicSkills, SpecialSkills }
sealed record DisplayOptions(TableView View, bool ShowOriginal = false, int SkillClass = 0);

static class ThaiDisplay
{
    public static readonly IReadOnlyDictionary<int,string> Maps=new Dictionary<int,string>
    {
        [1]="เมืองบอบอน",[2]="เมืองร้าง",[3]="เมืองลิเบอร์ตี้",[4]="หุบเขาหมีใหญ่",[5]="เมืองที่ถูกลืม 1",[6]="เมืองที่ถูกลืม 2",[7]="เรือนจำ",[8]="เมืองล็อตโต้",[9]="ป่าที่ถูกลืม",[10]="ถ้ำคริสตัล ชั้นใต้ดิน 1",[11]="ถ้ำคริสตัล ชั้นใต้ดิน 2",[12]="เมืองอาชญากรรม ชั้นใต้ดิน 1",[13]="เมืองอาชญากรรม ชั้นใต้ดิน 2",[14]="เมืองอาชญากรรม ชั้นใต้ดิน 3",[15]="ทะเลทรายเพลิง",[16]="ป้อมทะเลทราย ชั้นใต้ดิน 1",[17]="ป้อมทะเลทราย ชั้นใต้ดิน 2",[18]="สนามต่อสู้แบบทีม",[19]="ป้อมทะเลทราย ชั้นใต้ดิน 3",[20]="ห้องเทอร์มิเนเตอร์",[21]="ศูนย์วิจัยทะเลทราย ชั้น 1",[22]="ศูนย์วิจัยทะเลทราย ชั้น 2",[23]="แผนที่เซิร์ฟเวอร์",[24]="เกาะหมอก 1",[25]="เกาะหมอก 2",[26]="เกาะหมอก 3",[27]="เกาะหมอก 4",[28]="เกาะหมอก 5",[29]="เมืองกลาง",[30]="สวนสาธารณะเมืองกลาง",[31]="เมืองกลาง เขต 2"
    };
    public static readonly IReadOnlyDictionary<string,string> Headers=new Dictionary<string,string>(StringComparer.Ordinal)
    {
        ["mid"]="รหัสแผนที่",["mapname"]="ชื่อแผนที่",["city"]="รหัสเมือง",["px"]="พิกัด X (px)",["pz"]="พิกัด Z (pz)",["logx"]="พิกัดล็อกอิน X",["logz"]="พิกัดล็อกอิน Z",
        ["mindex"]="ลำดับ",["mpropid"]="รหัส GM",["mlogin_id"]="บัญชี GM",["ip"]="ไอพี",["port"]="พอร์ต",["ac_1"]="ค่าสิทธิ์ 1",["ac_2"]="ค่าสิทธิ์ 2",["ac_3"]="ค่าสิทธิ์ 3",["ac_4"]="ค่าสิทธิ์ 4",["ac_5"]="ค่าสิทธิ์ 5",
        ["propid"]="รหัสบัญชี",["id_loginid"]="ชื่อบัญชีผู้เล่น",["sta_num"]="รหัสสถานะ",["id_eday"]="วันหมดอายุ",["type_num"]="รหัสประเภท",["id_lev"]="ระดับบัญชี",
        ["charPropID"]="รหัสตัวละคร",["charName"]="ชื่อตัวละคร",["Lv"]="ระดับ",["used"]="รหัสการใช้งาน",["money"]="เงินติดตัว",["bankmoney"]="เงินในธนาคาร",["ccity"]="รหัสเมือง",["cmap"]="รหัสแผนที่",
        ["Id"]="รหัสรายการ",["UserName"]="ชื่อผู้ดูแล",["Role"]="สิทธิ์ผู้ดูแล",["Enabled"]="เปิดใช้งาน",["CreatedUtc"]="วันเวลาบันทึก (UTC)",["Actor"]="ผู้ดำเนินการ",["Action"]="การดำเนินการ",["Target"]="เป้าหมาย",["Reason"]="เหตุผล",["Ip"]="ต้นทาง",["BeforeJson"]="ข้อมูลก่อนแก้",["AfterJson"]="ข้อมูลหลังแก้",
        ["ItemID"]="รหัสไอเทม",["ItemName"]="ชื่อไอเทม",["item_part"]="รหัสประเภทสวมใส่",["catag"]="รหัสหมวด",["durability"]="ความทนทาน",["maxcount"]="จำนวนสูงสุดต่อกอง",["slot"]="ช่อง",["itemId"]="รหัสไอเทม",["name"]="ชื่อ",["serial"]="หมายเลขไอเทม",["count"]="จำนวน",["maxCount"]="จำนวนสูงสุดต่อกอง",["empty"]="ช่องว่าง",
        ["BackupId"]="รหัสสำรอง",["CharId"]="รหัสตัวละคร",["Scope"]="หมวดข้อมูล",["RestoredFrom"]="คืนจากรหัสสำรอง"
    };
    static readonly IReadOnlyDictionary<string,string> Words=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase)
    {
        ["owner"]="เจ้าของระบบ (owner)",["editor"]="ผู้แก้ไขตัวละคร (editor)",["viewer"]="ผู้ดูข้อมูล (viewer)",["inventory"]="กระเป๋าและคลัง",["warehouse"]="คลังส่วนตัว",["equipment"]="อุปกรณ์สวมใส่",["hand"]="ของในมือ",["skills"]="สกิล",
        ["Martial"]="ศิลปะการต่อสู้",["Dodge"]="การหลบหลีก",["Brandish"]="ทักษะอาวุธ",["Tactics"]="ยุทธวิธี",["Trade"]="การค้า",["Fortune"]="โชคลาภ",["Chakra"]="จักระ",["Prana"]="ปราณ",
        ["PowerUp"]="เพิ่มพลังโจมตี",["DefenceUp"]="เพิ่มพลังป้องกัน",["SpeedUp"]="เพิ่มความเร็ว",["DeadShot"]="โจมตีจุดตาย",["Tornado"]="พายุหมุน",["Critical"]="โจมตีคริติคอล",["Chaos"]="โกลาหล",["CrossCounter"]="สวนกลับ",["Marvel"]="มหัศจรรย์",["ShadowSpear"]="หอกเงา",["BreakDown"]="ทลายเกราะ",["ShockWave"]="คลื่นกระแทก",["Demolition"]="ทำลายล้าง",["Nanta"]="นันตะ",["Hellfire"]="เพลิงนรก",["Cyclone"]="พายุไซโคลน",
        ["character.stats"]="แก้ค่าสถานะตัวละคร",["character.money"]="แก้เงินตัวละคร",["gm.create"]="สร้างบัญชี GM",["gm.update"]="แก้บัญชี GM",["gm.delete"]="ลบบัญชี GM",["webadmin.create"]="สร้างผู้ดูแลเครื่องมือ",["webadmin.update"]="แก้ผู้ดูแลเครื่องมือ",["webadmin.bootstrap"]="ตั้งค่าผู้ดูแลครั้งแรก",["inventory.grant"]="เสกไอเทม",["inventory.edit"]="แก้ไอเทม",["inventory.move"]="ย้ายหรือสลับไอเทม",["inventory.delete"]="ลบไอเทม",["skills.update"]="แก้สกิล",["packed.restore"]="คืนข้อมูลสำรอง"
    };
    public static bool HasChinese(string text)=>Regex.IsMatch(text,@"[\u3400-\u9FFF\uF900-\uFAFF]");
    public static string Word(string value)=>Words.GetValueOrDefault(value,value);
    public static string Header(string value)=>Headers.GetValueOrDefault(value,value);
    public static string MapName(int id)=>Maps.GetValueOrDefault(id,"แผนที่รหัส "+id);
    public static string GmLabel(string id,string login)=>HasChinese(login)?"บัญชี GM เดิม รหัส "+id:login;
    public static string GmLabel(JsonNode row)=>GmLabel(Ui.Value(row,"mpropid"),Ui.Value(row,"mlogin_id"));
    public static string SkillName(int klass,string id,string original)
    {
        if(original.Contains("??",StringComparison.Ordinal)||original.Any(char.IsControl))return $"สกิล{(klass==6?"จักระ":klass==7?"ปราณ":"พิเศษ")} รหัส {id} (ชื่อเดิมอ่านไม่ได้)";
        return Word(original);
    }
    public static string ItemName(string original)=>ItemTranslations.Translate(original);
    public static string Format(DisplayOptions options,string key,string original,Func<string,string> cell)
    {
        if(options.ShowOriginal)return original;
        if(options.View==TableView.Maps&&key=="mapname"&&int.TryParse(cell("mid"),out int map))return MapName(map);
        if(options.View==TableView.Gms&&key=="mlogin_id")return GmLabel(cell("mpropid"),original);
        if(options.View==TableView.Items&&key=="ItemName"||options.View==TableView.Inventory&&key=="name")return ItemName(original);
        if(options.View==TableView.BasicSkills&&key=="name")return Word(original);
        if(options.View==TableView.SpecialSkills&&key=="name")return SkillName(options.SkillClass,cell("id"),original);
        if(key is "Role" or "Action" or "Scope")return Word(original);
        if(key is "Enabled" or "empty"&&bool.TryParse(original,out bool enabled))return enabled?"ใช่":"ไม่ใช่";
        return original;
    }
    public static void Attach(DataGridView grid)
    {
        grid.CellFormatting+=(_,e)=>
        {
            if(e.RowIndex<0||e.ColumnIndex<0||e.Value==null)return;
            string Value(string key)=>grid.Columns.Contains(key)?grid.Rows[e.RowIndex].Cells[key].Value?.ToString()??"":"";
            string before=e.Value.ToString()??"",after=Format(grid.Tag as DisplayOptions??new(TableView.General),grid.Columns[e.ColumnIndex].Name,before,Value);
            if(after!=before){e.Value=after;e.FormattingApplied=true;}
        };
        grid.CellToolTipTextNeeded+=(_,e)=>{if(e.RowIndex>=0&&e.ColumnIndex>=0)e.ToolTipText=Header(grid.Columns[e.ColumnIndex].Name)+"\nค่าต้นฉบับ: "+grid.Rows[e.RowIndex].Cells[e.ColumnIndex].Value;};
    }
}
