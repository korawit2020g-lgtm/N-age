using System.Text.Json.Nodes;

namespace NageGmTool;
sealed class MainForm : Form
{
    readonly ApiClient api;
    readonly TabControl tabs = new() { Dock = DockStyle.Fill, Padding = new Point(18, 10), Multiline=true };
    readonly ToolStripStatusLabel state = new() { Spring = true, TextAlign = ContentAlignment.MiddleLeft };
    readonly Dictionary<TabPage, Func<Task>> loaders = [];
    JsonArray gms = [], users = [];
    bool busy, closing, closeAfterWork;
    readonly Button logout;
    public MainForm(ApiClient client)
    {
        api = client; Ui.Form(this, "Nage9 GMTool 3.3 — " + api.Server.Host, new Size(1170, 740));
        var header = new Panel { Dock = DockStyle.Top, Height = 78, BackColor = Ui.Navy, Padding = new Padding(18, 7, 18, 7) };
        var brand = Ui.Label("NAGE  /  GM TOOL 3.3", true); brand.ForeColor = Color.White; brand.Location = new Point(18, 8);
        var identity = Ui.Label($"{api.UserName}  ·  {ThaiDisplay.Word(api.Role)}  ·  {api.ConnectionLabel}" + (api.Testing ? "  ·  ฐานข้อมูลทดสอบ" : "")); identity.ForeColor = Color.FromArgb(146, 213, 205); identity.Location = new Point(19, 43);
        logout = Ui.Button("ออกจากระบบ", async (_, _) => { if (!busy) await Disconnect(); }); logout.Dock = DockStyle.Right; header.Controls.Add(brand); header.Controls.Add(identity); header.Controls.Add(logout);
        var status = new StatusStrip(); status.Items.Add(state); state.Text = "พร้อมใช้งาน";
        Controls.Add(tabs); Controls.Add(header); Controls.Add(status);
        BuildDashboard(); BuildSearch("บัญชีผู้เล่น", "/api/admin/accounts", "ชื่อบัญชี", null);
        BuildSearch("ตัวละคร", "/api/admin/characters", "ชื่อ หรือ charPropID", async grid =>
        {
            var id = Ui.Selected(grid, "charPropID"); if (id == null) return;
            var row = await api.Send("/api/admin/characters/" + id);
            using var editor = new CharacterForm(api, row); editor.ShowDialog(this);
        });
        BuildSearch("แผนที่", "/api/admin/maps", null, null);
        BuildContentTools();
        var patchPage=Page("จัดแพตช์ Client");var patchFlow=Ui.Flow(true);patchPage.Controls.Add(patchFlow);
        patchFlow.Controls.Add(Ui.Label("แพตช์สำหรับผู้เล่น",true));
        patchFlow.Controls.Add(Ui.Label("เทียบ Client ชุดเก่ากับชุดแก้ไข แล้วเลือกไฟล์เพื่อสร้าง ZIP พร้อม SHA256\nเครื่องมือนี้ทำงานกับไฟล์ในเครื่อง เปิดได้โดยไม่เชื่อม SQL จาก 3-Patch-Client.cmd"));
        patchFlow.Controls.Add(Ui.Button("เปิดเครื่องมือจัดแพตช์",(_,_)=>{using var form=new PatchBuilderForm();form.ShowDialog(this);},true));
        BuildSearch("ไอเทม / คลัง", "/api/admin/characters", "ชื่อ หรือ charPropID", async grid =>
        {
            var id=Ui.Selected(grid,"charPropID");if(id==null)return;await api.RequirePackedFeatures();
            using var editor=new InventoryForm(api,int.Parse(id));editor.ShowDialog(this);
        });
        BuildSearch("สกิล", "/api/admin/characters", "ชื่อ หรือ charPropID", async grid =>
        {
            var id=Ui.Selected(grid,"charPropID");if(id==null)return;await api.RequirePackedFeatures();
            using var editor=new SkillsForm(api,int.Parse(id));editor.ShowDialog(this);
        });
        if (api.IsOwner) { BuildGms(); BuildUsers(); BuildAudit(); }
        tabs.SelectedIndexChanged += async (_, _) => await RunSelected();
        Shown += async (_, _) => await RunSelected();
        FormClosing += async (_, e) =>
        {
            if (closing) return;
            e.Cancel = true;
            // Never dispose the form/API client under an in-flight request; close once it finishes.
            if (busy) { closeAfterWork = true; state.Text = "รอให้รายการปัจจุบันเสร็จก่อนปิด…"; return; }
            await Disconnect();
        };
    }
    TabPage Page(string title)
    {
        var p = new TabPage(title) { BackColor = Ui.Canvas, Padding = new Padding(12) }; tabs.TabPages.Add(p); return p;
    }
    bool Alive => !IsDisposed && !Disposing;
    async Task Run(Func<Task> action)
    {
        if (busy || closing) return; busy = true; tabs.Enabled = false; logout.Enabled = false; UseWaitCursor = true; state.Text = "กำลังอ่านหรือบันทึกข้อมูล…";
        bool expired = false;
        try { await action(); if (Alive) state.Text = "อัปเดต " + DateTime.Now.ToString("HH:mm:ss"); }
        catch (Exception e)
        {
            expired = e is ApiException { Status: 401 };
            if (Alive) { state.Text = "ทำรายการไม่สำเร็จ"; Ui.Error(this, e); }
        }
        finally { busy = false; if (Alive) { tabs.Enabled = true; logout.Enabled = true; UseWaitCursor = false; } }
        if ((expired || closeAfterWork) && Alive) { closeAfterWork = false; await Disconnect(); }
    }
    Task RunSelected() => loaders.TryGetValue(tabs.SelectedTab!, out var load) ? Run(load) : Task.CompletedTask;
    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData is (Keys.Control | Keys.Tab) or (Keys.Control | Keys.Shift | Keys.Tab))
        {
            if (!busy) tabs.SelectedIndex = (tabs.SelectedIndex + ((keyData & Keys.Shift) != 0 ? tabs.TabCount - 1 : 1)) % tabs.TabCount;
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }
    async Task Disconnect()
    {
        if (closing) return; closing = true;
        try { await api.Logout(); } catch { /* Local client is disposed even if the server is unavailable. */ }
        if (Alive) Close();
    }
    void BuildDashboard()
    {
        var page = Page("ภาพรวม"); var flow = Ui.Flow(true); page.Controls.Add(flow);
        loaders[page] = async () =>
        {
            var data = await api.Send("/api/admin/status"); if (!Alive) return; Ui.ClearControls(flow);
            flow.Controls.Add(Ui.Label("ศูนย์จัดการ N-age", true));
            flow.Controls.Add(Ui.Label(data["gameStatus"]?.ToString() ?? (data["gameRunning"]!.GetValue<bool>() ? "สถานะเกม: กำลังทำงาน" : "สถานะเกม: ไม่พบโปรแกรมเกมที่รันอยู่")));
            var cards = new FlowLayoutPanel { AutoSize = true, Width = 1080, WrapContents = true };
            foreach (var (key, text) in new[] { ("accounts", "บัญชีผู้เล่น"), ("characters", "ตัวละครใช้งาน"), ("gms", "บัญชี GM"), ("audits", "ประวัติการแก้ไข") })
            {
                var card = new Panel { Size = new Size(245, 125), BackColor = Color.White, Margin = new Padding(6) };
                var title = Ui.Label(text); title.Location = new Point(12, 12);
                var count = Ui.Label(data["counts"]![key]!.ToString(), true); count.Location = new Point(12, 48); count.ForeColor = Ui.Teal;
                card.Controls.Add(title); card.Controls.Add(count); cards.Controls.Add(card);
            }
            flow.Controls.Add(cards);
            flow.Controls.Add(Ui.Label("วิธีใช้งาน\n• ค้นหาตัวละคร แล้วดับเบิลคลิกเพื่อเปิดข้อมูล\n• ให้ตัวละครออกจากเกมอย่างน้อย 30 วินาทีก่อนแก้ไข\n• หยุดเกมก่อนสร้าง แก้ไข หรือลบบัญชี GM\n• ใช้บัญชี owner / editor / viewer ตามสิทธิ์งาน"));
            var warning = Ui.Label(data["warning"]!.ToString()); warning.ForeColor = Color.FromArgb(139, 89, 12); flow.Controls.Add(warning);
            flow.Controls.Add(Ui.Button("โหลดภาพรวมใหม่", async (_, _) => await RunSelected()));
        };
    }
    void BuildSearch(string title, string path, string? placeholder, Func<DataGridView, Task>? open)
    {
        var page = Page(title); var grid = Ui.Grid(); var bar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 55 };
        var search = Ui.Input(); search.PlaceholderText = placeholder ?? ""; search.Visible = placeholder != null;
        async Task Load() { Ui.Bind(grid, (await api.Send(path + (placeholder == null ? "" : "?q=" + Uri.EscapeDataString(search.Text))))!.AsArray(),path=="/api/admin/maps"?TableView.Maps:TableView.General); }
        bar.Controls.Add(search); bar.Controls.Add(Ui.Button(placeholder == null ? "โหลดใหม่" : "ค้นหา", async (_, _) => await Run(Load), true));
        if (open != null) { bar.Controls.Add(Ui.Button("เปิดข้อมูลตัวละคร", async (_, _) => await Run(() => open(grid)))); grid.CellDoubleClick += async (_, e) => { if (e.RowIndex >= 0) await Run(() => open(grid)); }; }
        search.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Run(Load); } };
        page.Controls.Add(grid); page.Controls.Add(bar); loaders[page] = Load;
    }
    void BuildContentTools()
    {
        var page=Page("ไอเท็ม / มอนสเตอร์");
        var flow=Ui.Flow(true);page.Controls.Add(flow);
        flow.Controls.Add(Ui.Label("ไอเท็ม มอนสเตอร์ จุดเกิด และร้าน NPC",true));
        flow.Controls.Add(Ui.Label("ปรับค่าต้นแบบ จำนวนมอนสเตอร์ในจุดเกิดเดิม และสต็อกสูงสุดของสินค้าร้าน NPC\nตรวจการเปลี่ยนแปลง สำรอง และคืนค่าได้ พร้อมส่งออกต้นแบบเป็นไฟล์ร่าง"));
        flow.Controls.Add(Ui.Button("เปิดเครื่องมือไอเท็ม / มอนสเตอร์",async(_,_)=>await Run(async()=>
        {
            var capabilities=await api.Send("/api/admin/capabilities");
            if(capabilities["contentEditor"]?.GetValue<bool>()!=true || capabilities["worldEditor"]?.GetValue<bool>()!=true)
                throw new InvalidOperationException("ต้องอัปเดตระบบหลังบ้านจากชุด GMTool 3.3 ก่อน หากใช้ SQL Direct ให้อัปเดต GMTool รุ่นล่าสุด");
            using var editor=new ContentToolsForm(api);editor.ShowDialog(this);
        }),true));
        flow.Controls.Add(Ui.Label("แก้ข้อมูลต้นแบบขณะเซิร์ฟเวอร์เกมหยุด แล้วเริ่มโปรแกรม Server ใหม่เพื่อโหลดค่า\nไฟล์ร่างยังไม่เพิ่มรหัส โมเดล หรือระบบใหม่เข้าเกมให้อัตโนมัติ"));
    }
    void BuildGms()
    {
        var page = Page("บัญชี GM"); var grid = Ui.Grid(); var bar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 96 };
        var notice = Ui.Label("ใช้ GM ต้นแบบคัดสิทธิ์ • ป้ายชื่อไทยเป็นชื่อแสดง ชื่อบัญชีที่ใช้เข้าเกมคงเดิม"); bar.Controls.Add(notice); bar.SetFlowBreak(notice, true);
        var originalNames=new CheckBox{Text="แสดงชื่อบัญชีจริง",AutoSize=true,Margin=new Padding(8,15,8,0)};
        originalNames.CheckedChanged+=(_,_)=>{grid.Tag=new DisplayOptions(TableView.Gms,originalNames.Checked);grid.Invalidate();};
        async Task Load() { gms = (await api.Send("/api/admin/gms")).AsArray(); Ui.Bind(grid, gms,TableView.Gms);grid.Tag=new DisplayOptions(TableView.Gms,originalNames.Checked); }
        JsonNode? Selected() => gms.FirstOrDefault(r => r?["mpropid"]?.ToString() == Ui.Selected(grid, "mpropid"));
        async Task Edit(JsonNode? row) { using var f = new GmForm(api, row, gms); if (f.ShowDialog(this) == DialogResult.OK) await Load(); }
        bar.Controls.Add(Ui.Button("โหลดใหม่", async (_, _) => await Run(Load)));
        bar.Controls.Add(Ui.Button("สร้าง GM", async (_, _) => await Run(() => Edit(null)), true));
        bar.Controls.Add(Ui.Button("แก้ชื่อ / รีเซ็ตรหัส", async (_, _) => await Run(async () => { var row = Selected(); if (row != null) await Edit(row); })));
        bar.Controls.Add(Ui.Button("ลบ GM", async (_, _) => await Run(async () =>
        {
            var row = Selected(); if (row == null || !Ui.Reason(this, "ลบบัญชี GM", out var reason)) return;
            if (!Ui.Review(this, "ยืนยันลบ GM", [("บัญชี GM", Ui.Value(row, "mlogin_id"), "ลบบัญชี")], reason)) return;
            await api.Send("/api/admin/gms/" + row["mpropid"], "DELETE", new { login = Ui.Value(row, "mlogin_id"), templateId = 0, editToken = Ui.Value(row, "editToken"), reason }); await Load();
        })));
        bar.Controls.Add(originalNames);page.Controls.Add(grid); page.Controls.Add(bar); loaders[page] = Load;
    }
    void BuildUsers()
    {
        var page = Page("ผู้ดูแลเครื่องมือ"); var grid = Ui.Grid(); var bar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 55 };
        async Task Load() { users = (await api.Send("/api/admin/users")).AsArray(); Ui.Bind(grid, users); }
        async Task Edit(JsonNode? row) { using var f = new AdminForm(api, row); if (f.ShowDialog(this) == DialogResult.OK) await Load(); }
        bar.Controls.Add(Ui.Button("โหลดใหม่", async (_, _) => await Run(Load)));
        bar.Controls.Add(Ui.Button("เพิ่มผู้ดูแล", async (_, _) => await Run(() => Edit(null)), true));
        bar.Controls.Add(Ui.Button("แก้สิทธิ์ / รีเซ็ตรหัส", async (_, _) => await Run(async () => { var row = users.FirstOrDefault(r => r?["Id"]?.ToString() == Ui.Selected(grid, "Id")); if (row != null) await Edit(row); })));
        page.Controls.Add(grid); page.Controls.Add(bar); loaders[page] = Load;
    }
    void BuildAudit()
    {
        var page = Page("ประวัติการแก้ไข"); var grid = Ui.Grid(); var details = new TextBox { Dock = DockStyle.Bottom, Height = 175, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = false, BackColor = Color.White };
        JsonArray rows = [];
        async Task Load() { rows = (await api.Send("/api/admin/audit")).AsArray(); Ui.Bind(grid, rows); foreach (var key in new[] { "BeforeJson", "AfterJson" }) if (grid.Columns.Contains(key)) grid.Columns[key]!.Visible = false; }
        grid.SelectionChanged += (_, _) =>
        {
            var row = rows.FirstOrDefault(r => r?["Id"]?.ToString() == Ui.Selected(grid, "Id")); if (row == null) return;
            string Pretty(string key) { try { return JsonNode.Parse(Ui.Value(row, key))?.ToJsonString(new System.Text.Json.JsonSerializerOptions { WriteIndented = true }) ?? "—"; } catch { return "—"; } }
            details.Text = "ก่อน:\r\n" + Pretty("BeforeJson") + "\r\n\r\nหลัง:\r\n" + Pretty("AfterJson");
        };
        var bar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 55 }; bar.Controls.Add(Ui.Button("โหลดประวัติ 100 รายการล่าสุด", async (_, _) => await Run(Load)));
        page.Controls.Add(grid); page.Controls.Add(details); page.Controls.Add(bar); loaders[page] = Load;
    }
}
