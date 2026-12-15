using System.Globalization;
using System.Text.Json.Nodes;

namespace NageGmTool;
sealed class CharacterForm : Form
{
    readonly ApiClient api;
    JsonNode snapshot;
    readonly ComboBox group = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 240 };
    readonly TableLayoutPanel fields = new() { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 4, Padding = new Padding(12) };
    readonly TextBox reason = Ui.Input();
    readonly Dictionary<string, TextBox> inputs = [];
    readonly Label summary = Ui.Label("");
    string active = "stats";
    bool loading, saved, working, closeAfterSave;
    internal static readonly Dictionary<string, (string label, long min, long max)> Limits = new()
    {
        ["Lv"] = ("เลเวลต่อสู้", 1, 350), ["Exp"] = ("EXP ต่อสู้", 0, long.MaxValue), ["ecLv"] = ("เลเวลธุรกิจ", 0, 255), ["ecExp"] = ("EXP ธุรกิจ", 0, int.MaxValue),
        ["HP"] = ("HP", 0, 65535), ["SP"] = ("SP", 0, 65535), ["STM"] = ("Stamina", 0, 65535),
        ["Str"] = ("STR", 0, 10000), ["Dex"] = ("DEX", 0, 10000), ["Esp"] = ("ESP", 0, 10000), ["Spt"] = ("SPT", 0, 10000), ["Int"] = ("INT", 0, 10000),
        ["lvpoint"] = ("แต้มความสามารถ", 0, 100000), ["skpoint"] = ("แต้มทักษะ", 0, 255), ["money"] = ("เงินตัวละคร", 0, int.MaxValue), ["bankmoney"] = ("เงินธนาคาร", 0, int.MaxValue)
    };
    public CharacterForm(ApiClient client, JsonNode row)
    {
        api = client; snapshot = row; Ui.Form(this, "ตัวละคร — " + row["charName"], new Size(880, 675));
        var body = Ui.Flow(true); body.Padding = new Padding(14); Controls.Add(body);
        body.Controls.Add(Ui.Label($"{row["charName"]}  /  ID {row["charPropID"]}", true)); body.Controls.Add(summary);
        group.Items.AddRange(["ค่าสถานะตัวละคร", "เงินตัวละคร / ธนาคาร"]); group.SelectedIndex = 0;
        var bar = new FlowLayoutPanel { AutoSize = true, Width = 820 }; bar.Controls.Add(group);
        bar.Controls.Add(Ui.Button("โหลดข้อมูลล่าสุด", async (_, _) =>
        {
            if (Dirty() && MessageBox.Show(this, "ทิ้งค่าที่ยังไม่บันทึกและโหลดใหม่?", "โหลดข้อมูล", MessageBoxButtons.YesNo) != DialogResult.Yes) return;
            await Work(async () => { snapshot = await api.Send("/api/admin/characters/" + snapshot["charPropID"]); Fill(); });
        })); body.Controls.Add(bar);
        fields.Width = 820; body.Controls.Add(fields);
        body.Controls.Add(Ui.Label("เหตุผลในการแก้ไข (5–250 ตัวอักษร)")); reason.Width = 790; reason.MaxLength = 250; body.Controls.Add(reason);
        var save = Ui.Button("ตรวจค่าก่อนบันทึก", async (_, _) => await Save(), true); save.Enabled = api.CanEdit; body.Controls.Add(save); AcceptButton = save;
        body.Controls.Add(Ui.Label(api.CanEdit ? "ให้ออกจากเกมอย่างน้อย 30 วินาที • บันทึกเฉพาะหมวดที่เลือกและช่องที่เปลี่ยน" : "บัญชี viewer อ่านข้อมูลได้อย่างเดียว"));
        body.Controls.Add(Ui.Label("ตำแหน่งแสดงให้อ่าน • แก้ไอเทมและคลังในแท็บไอเทม / คลัง และแก้สกิลในแท็บสกิล"));
        group.SelectedIndexChanged += (_, _) =>
        {
            if (loading) return;
            if (Dirty() && MessageBox.Show(this, "ทิ้งค่าที่ยังไม่บันทึกและเปลี่ยนหมวด?", "เปลี่ยนหมวด", MessageBoxButtons.YesNo) != DialogResult.Yes)
            { loading = true; group.SelectedIndex = active == "stats" ? 0 : 1; loading = false; return; }
            active = group.SelectedIndex == 0 ? "stats" : "money"; Fill();
        };
        FormClosing += (_, e) => { if (working) { e.Cancel = true; return; } if (!saved && Dirty() && MessageBox.Show(this, "ปิดหน้าต่างและทิ้งค่าที่ยังไม่บันทึก?", "ตัวละคร", MessageBoxButtons.YesNo) != DialogResult.Yes) e.Cancel = true; };
        Fill();
    }
    void Fill()
    {
        Ui.ClearControls(fields); fields.RowStyles.Clear(); fields.RowCount = 0; inputs.Clear();
        summary.Text = $"Lv {snapshot["Lv"]}  ·  เงิน {snapshot["money"]}  ·  ธนาคาร {snapshot["bankmoney"]}\nตำแหน่ง: เมือง {snapshot["ccity"]} / Map {snapshot["cmap"]} / X {snapshot["x"]} / Z {snapshot["z"]} / ชั้น {snapshot["layer"]}";
        int n = 0;
        foreach (var (key, limit) in Limits.Where(x => active == "money" ? x.Key is "money" or "bankmoney" : x.Key is not ("money" or "bankmoney")))
        {
            var input = Ui.Input(Ui.Value(snapshot, key)); input.Width = 195; input.MaxLength = 19; input.ReadOnly = !api.CanEdit; input.AccessibleName = key;
            var label = Ui.Label(limit.label + " (" + key + ")");
            fields.Controls.Add(label, n % 2 * 2, n / 2); fields.Controls.Add(input, n % 2 * 2 + 1, n / 2); fields.RowCount = n / 2 + 1;
            inputs[key] = input; n++;
        }
        saved = false;
    }
    bool Dirty() => inputs.Any(p => p.Value.Text != Ui.Value(snapshot, p.Key));
    async Task Work(Func<Task> action)
    {
        if (working) return;
        working = true; Enabled = false; UseWaitCursor = true;
        try { await action(); } catch (Exception e) { if (Ui.Alive(this)) Ui.Error(this, e); }
        finally { working = false; if (Ui.Alive(this)) { Enabled = true; UseWaitCursor = false; } }
        if (closeAfterSave && Ui.Alive(this)) Close();
    }
    async Task Save()
    {
        if (!api.CanEdit) return;
        await Work(async () =>
        {
            string why = reason.Text.Trim(); if (why.Length < 5) throw new ArgumentException("ระบุเหตุผลอย่างน้อย 5 ตัวอักษร");
            var values = new Dictionary<string, string>(); var changes = new List<(string, string, string)>();
            foreach (var (key, input) in inputs)
            {
                if (input.Text == Ui.Value(snapshot, key)) continue;
                var lim = Limits[key];
                if (!long.TryParse(input.Text, NumberStyles.None, CultureInfo.InvariantCulture, out long value) || value < lim.min || value > lim.max)
                    throw new ArgumentException($"{key} ต้องเป็นจำนวนเต็มระหว่าง {lim.min} ถึง {lim.max}");
                string normalized = value.ToString(CultureInfo.InvariantCulture);
                if (normalized != Ui.Value(snapshot, key)) { values[key] = normalized; changes.Add((key, Ui.Value(snapshot, key), normalized)); }
            }
            if (values.Count == 0) throw new ArgumentException("ยังไม่มีข้อมูลเปลี่ยนแปลง");
            // Temporarily reenable the owner so the modal review is accessible.
            Enabled = true;
            if (!Ui.Review(this, "ตรวจการแก้ตัวละคร " + snapshot["charName"], changes, why)) return;
            Enabled = false;
            await api.Send("/api/admin/characters/" + snapshot["charPropID"], "PATCH", new { group = active, values, editToken = Ui.Value(snapshot, "editToken"), reason = why });
            // A committed write must never be retried with the old edit token.
            saved = true; inputs.Clear();
            try { snapshot = await api.Send("/api/admin/characters/" + snapshot["charPropID"]); if (!Ui.Alive(this)) return; Fill(); reason.Clear(); MessageBox.Show(this, "บันทึกและเก็บประวัติแล้ว"); }
            catch { if (!Ui.Alive(this)) return; MessageBox.Show(this, "บันทึกสำเร็จ แต่โหลดข้อมูลใหม่ไม่สำเร็จ กรุณาเปิดตัวละครอีกครั้ง"); closeAfterSave = true; }
        });
    }
}

sealed class GmForm : Form
{
    readonly ApiClient api; readonly JsonNode? row;
    readonly TextBox login, password = Ui.Input(password: true), reason = Ui.Input();
    readonly ComboBox template = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 310 };
    readonly List<JsonNode> templates;
    public GmForm(ApiClient client, JsonNode? existing, JsonArray available)
    {
        api = client; row = existing; templates = available.OfType<JsonNode>().ToList();
        Ui.Form(this, existing == null ? "สร้างบัญชี GM" : "แก้ไขบัญชี GM", new Size(650, 490)); MaximizeBox = false;
        var body = Ui.Flow(true); Controls.Add(body); body.Controls.Add(Ui.Label(existing == null ? "สร้าง GM จากต้นแบบ" : "แก้ชื่อ / รีเซ็ตรหัส GM", true));
        var fields = Ui.Fields(); login = Ui.Input(existing == null ? "" : Ui.Value(existing, "mlogin_id")); login.MaxLength = 15; password.MaxLength = 15; reason.MaxLength = 250;
        if(existing!=null)body.Controls.Add(Ui.Label(ThaiDisplay.GmLabel(existing)));
        Ui.Field(fields, "ชื่อบัญชีจริง (ใช้เข้าเกม)", login); Ui.Field(fields, existing == null ? "รหัสผ่านใหม่" : "รหัสใหม่ (ว่าง = คงเดิม)", password);
        if (existing == null) { foreach (var t in templates) template.Items.Add(t["mpropid"] + " / " + ThaiDisplay.GmLabel(t)); if (template.Items.Count > 0) template.SelectedIndex = 0; Ui.Field(fields, "GM ต้นแบบ", template); }
        Ui.Field(fields, "เหตุผล", reason); body.Controls.Add(fields);
        body.Controls.Add(Ui.Label("ชื่อ 3–15 ตัว A–Z / 0–9 / _ • รหัสเกม 6–15 ตัว\nคัดสิทธิ์จาก GM ที่มีอยู่จริง • ต้องหยุดเกมก่อนเปลี่ยน"));
        var save = Ui.Button("ตรวจค่าก่อนบันทึก", async (_, _) => await Save(), true); body.Controls.Add(save); AcceptButton = save;
    }
    async Task Save()
    {
        Enabled = false;
        try
        {
            string name = login.Text.Trim(), why = reason.Text.Trim();
            if (!System.Text.RegularExpressions.Regex.IsMatch(name, "^[A-Za-z0-9_]{3,15}$")) throw new ArgumentException("ชื่อ GM ต้องเป็น A–Z, 0–9 หรือ _ จำนวน 3–15 ตัว");
            if ((row == null || password.Text != "") && !System.Text.RegularExpressions.Regex.IsMatch(password.Text, @"^[A-Za-z0-9!@#$%^&*()_+\-=.?]{6,15}$")) throw new ArgumentException("รหัสเกมต้องยาว 6–15 ตัว ใช้ตัวอังกฤษ ตัวเลข หรือ !@#$%^&*()_+-=.?");
            if (why.Length < 5) throw new ArgumentException("ระบุเหตุผลอย่างน้อย 5 ตัวอักษร");
            if (row == null && template.SelectedIndex < 0) throw new ArgumentException("เลือก GM ต้นแบบ");
            var changes = new List<(string, string, string)> { ("ชื่อ GM", row == null ? "—" : Ui.Value(row, "mlogin_id"), name) };
            if (password.Text != "") changes.Add(("รหัสผ่าน", "ไม่แสดง", "ตั้งรหัสใหม่"));
            int templateId = row == null ? int.Parse(Ui.Value(templates[template.SelectedIndex], "mpropid")) : 0;
            if (row == null) changes.Add(("ต้นแบบสิทธิ์", "—", template.Text));
            Enabled = true; if (!Ui.Review(this, "ตรวจการเปลี่ยนบัญชี GM", changes, why)) return; Enabled = false;
            await api.Send("/api/admin/gms" + (row == null ? "" : "/" + row["mpropid"]), row == null ? "POST" : "PATCH", new { login = name, password = password.Text, templateId, reason = why, editToken = row == null ? null : Ui.Value(row, "editToken") });
            if (!Ui.Alive(this)) return;
            password.Clear(); MessageBox.Show(this, "บันทึกแล้ว เปิดเซิร์ฟเวอร์เกมใหม่เพื่อโหลดบัญชี GM"); DialogResult = DialogResult.OK; Close();
        }
        catch (Exception e) { if (Ui.Alive(this)) Ui.Error(this, e); }
        finally { if (Ui.Alive(this)) Enabled = true; }
    }
}

sealed class AdminForm : Form
{
    readonly ApiClient api; readonly JsonNode? row;
    readonly TextBox name, password = Ui.Input(password: true), reason = Ui.Input();
    readonly ComboBox role = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 310 };
    readonly CheckBox enabled = new() { Text = "เปิดใช้งาน", AutoSize = true, Checked = true, Margin = new Padding(6) };
    public AdminForm(ApiClient client, JsonNode? existing)
    {
        api = client; row = existing; Ui.Form(this, "ผู้ดูแล GMTool / เว็บ", new Size(650, 530)); MaximizeBox = false;
        var body = Ui.Flow(true); Controls.Add(body); body.Controls.Add(Ui.Label("บัญชีผู้ดูแลเครื่องมือ", true));
        name = Ui.Input(row == null ? "" : Ui.Value(row, "UserName")); name.MaxLength = 32; password.MaxLength = 128; reason.MaxLength = 250;
        role.FormattingEnabled=true;role.Format+=(_,e)=>e.Value=ThaiDisplay.Word(e.ListItem?.ToString()??"");
        role.Items.AddRange(["owner", "editor", "viewer"]); role.SelectedItem = row == null ? "viewer" : Ui.Value(row, "Role"); enabled.Checked = row == null || row["Enabled"]!.GetValue<bool>();
        var fields = Ui.Fields(); Ui.Field(fields, "ชื่อผู้ดูแล", name); Ui.Field(fields, "รหัสใหม่ (12–128 ตัว)", password); Ui.Field(fields, "สิทธิ์", role); Ui.Field(fields, "สถานะ", enabled); Ui.Field(fields, "เหตุผล", reason); body.Controls.Add(fields);
        body.Controls.Add(Ui.Label("เจ้าของระบบจัดการทั้งหมด • ผู้แก้ไขแก้ตัวละคร • ผู้ดูข้อมูลอ่านอย่างเดียว\nบัญชีผู้ดูแลเครื่องมือแยกจากบัญชี GM ที่ใช้เข้าเกม"));
        var save = Ui.Button("ตรวจค่าก่อนบันทึก", async (_, _) => await Save(), true); body.Controls.Add(save); AcceptButton = save;
    }
    async Task Save()
    {
        Enabled = false;
        try
        {
            string userName = name.Text.Trim(), why = reason.Text.Trim();
            if (!System.Text.RegularExpressions.Regex.IsMatch(userName, "^[A-Za-z0-9_]{3,32}$")) throw new ArgumentException("ชื่อผู้ดูแลใช้ A–Z, 0–9 หรือ _ จำนวน 3–32 ตัว");
            if ((row == null || password.Text != "") && password.Text.Length < 12) throw new ArgumentException("รหัสผู้ดูแลต้องยาว 12–128 ตัว");
            if (why.Length < 5) throw new ArgumentException("ระบุเหตุผลอย่างน้อย 5 ตัวอักษร");
            string roleValue=role.SelectedItem?.ToString()??throw new ArgumentException("เลือกสิทธิ์ผู้ดูแล");
            var changes = new List<(string, string, string)> { ("ชื่อ", row == null ? "—" : Ui.Value(row, "UserName"), userName), ("สิทธิ์", row == null ? "—" : ThaiDisplay.Word(Ui.Value(row, "Role")), ThaiDisplay.Word(roleValue)), ("เปิดใช้งาน", row == null ? "—" : Ui.Value(row, "Enabled"), enabled.Checked?"ใช่":"ไม่ใช่") };
            if (password.Text != "") changes.Add(("รหัสผ่าน", "ไม่แสดง", "ตั้งรหัสใหม่"));
            Enabled = true; if (!Ui.Review(this, "ตรวจบัญชีผู้ดูแล", changes, why)) return; Enabled = false;
            await api.Send("/api/admin/users" + (row == null ? "" : "/" + row["Id"]), row == null ? "POST" : "PATCH", new { userName, password = password.Text, role = roleValue, enabled = enabled.Checked, reason = why });
            if (!Ui.Alive(this)) return;
            password.Clear(); DialogResult = DialogResult.OK; Close();
        }
        catch (Exception e) { if (Ui.Alive(this)) Ui.Error(this, e); }
        finally { if (Ui.Alive(this)) Enabled = true; }
    }
}
