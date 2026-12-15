using System.Data.SqlClient;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

namespace NageGmTool;

public sealed class ConfigurationForm : Form
{
    ConnectionProfile original;
    readonly ComboBox mode = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 480 }, authentication = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 390 };
    readonly TextBox host = Ui.Input(), sqlUser = Ui.Input(), sqlPassword = Ui.Input(password: true), game = Ui.Input(), member = Ui.Input(), admin = Ui.Input(), gameHost = Ui.Input(), windowsUser = Ui.Input(), windowsPassword = Ui.Input(password: true), web = Ui.Input(), certificate = Ui.Input();
    readonly NumericUpDown port = new() { Minimum = 1, Maximum = 65535, Width = 120 };
    readonly CheckBox encrypt = new() { Text = "Encrypt SQL (TLS)", AutoSize = true }, trust = new() { Text = "เชื่อถือใบรับรอง SQL ที่เซ็นเอง (ข้ามการตรวจชื่อ/ผู้ออกใบรับรอง SQL)", AutoSize = true }, rememberSql = new() { Text = "จำรหัส SQL ด้วย Windows DPAPI เฉพาะผู้ใช้ Windows นี้", AutoSize = true }, rememberWindows = new() { Text = "จำรหัส Windows ด้วย DPAPI เฉพาะผู้ใช้ Windows นี้", AutoSize = true };
    readonly Label status = Ui.Label("ยังไม่ได้ทดสอบการเชื่อมต่อ SQL");
    readonly TabPage sqlTab = new("SQL Direct"), processTab = new("ตรวจสถานะเครื่องเกม"), webTab = new("HTTPS เดิม");
    string certificateSha256 = "";
    public ConnectionProfile? Result { get; private set; }
    // True once a first-time setup saved the profile, even if this dialog is later closed with Cancel.
    public bool ProfileChanged { get; private set; }
    bool working;
    internal string SqlPassword => sqlPassword.Text;
    internal string WindowsPassword => windowsPassword.Text;
    public ConfigurationForm(ConnectionProfile? profile = null)
    {
        original = profile ?? ConfigStore.Load();
        Ui.Form(this, "GMToolConfig — IP / Port / Database", new Size(870, 690));
        var top = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown, WrapContents = false, Padding = new Padding(18, 8, 12, 0) };
        top.Controls.Add(Ui.Label("GMToolConfig", true)); mode.Items.AddRange(["SQL โดยตรงแบบ RAN", "HTTPS ผ่านระบบเว็บเดิม"]); top.Controls.Add(mode);
        var tabs = new TabControl { Dock = DockStyle.Fill }; tabs.TabPages.AddRange([sqlTab, processTab, webTab]);
        BuildSql(); BuildProcess(); BuildWeb();
        var footer = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown, WrapContents = false, Padding = new Padding(12, 0, 12, 4) };
        status.MaximumSize = new Size(800, 70); status.Size = new Size(800,70); status.AutoSize = false; footer.Controls.Add(status);
        var buttons = new FlowLayoutPanel { AutoSize = true };
        var save = Ui.Button("บันทึก GMToolConfig", (_, _) => Save(), true); var cancel = Ui.Button("ปิด / ยกเลิก", (_, _) => Close()); buttons.Controls.Add(save); buttons.Controls.Add(cancel); footer.Controls.Add(buttons);
        var path = new TextBox { Text = ConfigStore.PathName, ReadOnly = true, BorderStyle = BorderStyle.None, Width = 800, BackColor = Ui.Canvas, AccessibleName = "ตำแหน่งไฟล์ GMToolConfig" }; footer.Controls.Add(path);
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3 };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 105)); layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 175));
        layout.Controls.Add(top, 0, 0); layout.Controls.Add(tabs, 0, 1); layout.Controls.Add(footer, 0, 2); Controls.Add(layout); CancelButton = cancel;
        LoadProfile();
        mode.SelectedIndexChanged += (_, _) => { UpdateEnabled(); tabs.SelectedTab = mode.SelectedIndex == 0 ? sqlTab : webTab; };
        authentication.SelectedIndexChanged += (_, _) => { sqlPassword.Clear(); UpdateEnabled(); };
        foreach (var input in new[] { host, sqlUser, game, member, admin }) input.TextChanged += (_, _) => sqlPassword.Clear();
        port.ValueChanged += (_, _) => sqlPassword.Clear();
        foreach (var input in new[] { gameHost, windowsUser }) input.TextChanged += (_, _) => windowsPassword.Clear();
        UpdateEnabled(); tabs.SelectedTab = mode.SelectedIndex == 0 ? sqlTab : webTab;
    }
    static void Named(Control control, string name) => control.AccessibleName = name;
    void BuildSql()
    {
        var flow = Ui.Flow(true); sqlTab.Controls.Add(flow); var fields = Ui.Fields();
        foreach (var input in new[] { host, sqlUser, sqlPassword, game, member, admin }) input.Width = 390;
        authentication.Items.AddRange(["SQL Login + Password", "Windows Authentication (ผู้ใช้ Windows ปัจจุบัน)"]);
        Named(host, "SQL IP / Host"); Named(port, "SQL TCP Port"); Named(sqlUser, "SQL Login"); Named(sqlPassword, "SQL Password"); Named(game, "Game Database"); Named(member, "Member Database"); Named(admin, "GMTool Database");
        Ui.Field(fields, "SQL IP / Host", host); Ui.Field(fields, "SQL TCP Port", port); Ui.Field(fields, "Authentication", authentication); Ui.Field(fields, "SQL Login", sqlUser); Ui.Field(fields, "SQL Password", sqlPassword);
        Ui.Field(fields, "Game Database", game); Ui.Field(fields, "Member Database", member); Ui.Field(fields, "GMTool Database", admin); flow.Controls.Add(fields);
        flow.Controls.Add(encrypt); flow.Controls.Add(trust); flow.Controls.Add(rememberSql);
        flow.Controls.Add(Ui.Label("ค่าเริ่มต้น NAGE: SQL TCP Port 1290 ตามที่ผู้ดูแลระบุ\nใช้ ‘ทดสอบ SQL / ฐานข้อมูล’ ตรวจการเชื่อมต่อ • รหัสผ่านไม่อยู่ใน GMToolConfig.json"));
        var buttons = new FlowLayoutPanel { AutoSize = true };
        buttons.Controls.Add(Ui.Button("ทดสอบ SQL / ฐานข้อมูล (&T)", async (_, _) => await TestSql(), true));
        buttons.Controls.Add(Ui.Button("ตั้งค่าฐาน GMTool ครั้งแรก (&S)", async (_, _) => await Initialize()));
        buttons.Controls.Add(Ui.Button("อัปเดตตารางเครื่องมือ", async (_, _) => await Work(async () =>
        {
            var p=Read();
            await SqlConnectionService.PrepareSchema(p,sqlPassword.Text);
            status.Text="อัปเดตตารางสำรองของเครื่องมือแล้ว บัญชีผู้ดูแลและข้อมูลเกมคงเดิม";
        })));
        flow.Controls.Add(buttons);
    }
    void BuildProcess()
    {
        var flow = Ui.Flow(true); processTab.Controls.Add(flow);
        flow.Controls.Add(Ui.Label("ตรวจโปรเซสบนเครื่องเกมก่อนบันทึก", true));
        flow.Controls.Add(Ui.Label("ชุดนี้วาง SQL และเกมบนเครื่องเดียวกัน เครื่องมือจะเทียบชื่อเครื่องกับ SQL จริง\nถ้าเปิด GMTool บนเครื่องเซิร์ฟเวอร์เอง จะตรวจโปรเซสในเครื่องได้โดยตรง\nถ้าเปิดจากอีกเครื่อง จะใช้ Windows WMI เพื่อตรวจโปรเซสของเครื่องเซิร์ฟเวอร์"));
        var fields = Ui.Fields(); foreach (var input in new[] { gameHost, windowsUser, windowsPassword }) input.Width = 390;
        Named(gameHost, "Game Windows Host"); Named(windowsUser, "Game Windows User"); Named(windowsPassword, "Game Windows Password");
        Ui.Field(fields, "เครื่องเกม / Windows Host", gameHost); Ui.Field(fields, "บัญชี Windows (ถ้าจำเป็น)", windowsUser); Ui.Field(fields, "รหัสผ่าน Windows", windowsPassword); flow.Controls.Add(fields); flow.Controls.Add(rememberWindows);
        flow.Controls.Add(Ui.Label("Host ว่าง = ใช้ SQL IP • บัญชีว่าง = ใช้ผู้ใช้ Windows ปัจจุบัน\nบัญชีนี้เป็นบัญชี Windows ของเซิร์ฟเวอร์ ไม่ใช่ sa และไม่ใช่บัญชี GM\nหากตรวจสถานะไม่ได้ ยังอ่านข้อมูลได้ แต่จะไม่ให้แก้ GM / ไอเทม / คลัง / สกิล\nโปรแกรมไม่เปิด WMI ไม่เปลี่ยน Firewall และไม่ปิดเซิร์ฟเวอร์ให้อัตโนมัติ"));
        flow.Controls.Add(Ui.Button("ทดสอบสถานะเครื่องเกม", async (_, _) => await TestProcesses()));
    }
    void BuildWeb()
    {
        var flow = Ui.Flow(true); webTab.Controls.Add(flow); var fields = Ui.Fields(); web.Width = certificate.Width = 470; certificate.ReadOnly = true;
        Ui.Field(fields, "HTTPS URL", web); Ui.Field(fields, "ใบรับรอง .cer", certificate); flow.Controls.Add(fields);
        flow.Controls.Add(Ui.Button("เลือกใบรับรองเซิร์ฟเวอร์", (_, _) => PickCertificate()));
        flow.Controls.Add(Ui.Button("ใช้ใบรับรองที่ Windows เชื่อถือ", (_, _) => { certificate.Clear(); certificateSha256 = ""; }));
        flow.Controls.Add(Ui.Label("เก็บโหมด HTTPS เดิมไว้ให้เลือกได้ SQL Direct ไม่ต้องเปิดเว็บหรือ Windows Service ของเว็บ"));
    }
    void LoadProfile()
    {
        var p = original; mode.SelectedIndex = p.Mode == "Https" ? 1 : 0; host.Text = p.Host; port.Value = Math.Clamp(p.Port, 1, 65535); authentication.SelectedIndex = p.Authentication == "Windows" ? 1 : 0;
        sqlUser.Text = p.SqlUser; game.Text = p.GameDatabase; member.Text = p.MemberDatabase; admin.Text = p.AdminDatabase; encrypt.Checked = p.Encrypt; trust.Checked = p.TrustServerCertificate; rememberSql.Checked = p.RememberSqlPassword;
        gameHost.Text = p.GameHost; windowsUser.Text = p.WindowsUser; rememberWindows.Checked = p.RememberWindowsPassword; web.Text = p.WebServer; certificate.Text = p.CertificateFile; certificateSha256 = p.CertificateSha256;
        try { var secrets = ConfigStore.Secrets(p); sqlPassword.Text = secrets.SqlPassword; windowsPassword.Text = secrets.WindowsPassword; } catch (Exception e) { status.Text = "อ่านรหัสที่จำไว้ไม่ได้: " + e.Message; }
    }
    void UpdateEnabled()
    {
        bool direct = mode.SelectedIndex == 0; sqlTab.Enabled = processTab.Enabled = direct; webTab.Enabled = !direct;
        sqlUser.Enabled = sqlPassword.Enabled = rememberSql.Enabled = direct && authentication.SelectedIndex == 0;
    }
    ConnectionProfile Read()
    {
        var p = original with { Mode = mode.SelectedIndex == 0 ? "DirectSql" : "Https", Host = host.Text.Trim(), Port = (int)port.Value, Authentication = authentication.SelectedIndex == 0 ? "SqlPassword" : "Windows", SqlUser = sqlUser.Text.Trim(), GameDatabase = game.Text.Trim(), MemberDatabase = member.Text.Trim(), AdminDatabase = admin.Text.Trim(), Encrypt = encrypt.Checked, TrustServerCertificate = trust.Checked, GameHost = gameHost.Text.Trim(), WindowsUser = windowsUser.Text.Trim(), RememberSqlPassword = rememberSql.Checked && authentication.SelectedIndex == 0, RememberWindowsPassword = rememberWindows.Checked, WebServer = web.Text.Trim(), CertificateFile = certificate.Text, CertificateSha256 = certificateSha256 };
        p.Validate(); return p;
    }
    async Task Work(Func<Task> action)
    {
        if (working) return;
        working = true; Enabled = false; UseWaitCursor = true; status.Text = "กำลังตรวจการเชื่อมต่อ…";
        try { await action(); }
        catch (Exception e) { if (Ui.Alive(this)) { status.Text = e is SqlException sql ? SqlConnectionService.Error(sql) : e.Message; Ui.Error(this, new InvalidOperationException(status.Text)); } }
        finally { working = false; if (Ui.Alive(this)) { Enabled = true; UseWaitCursor = false; } }
    }
    Task TestSql() => Work(async () =>
    {
        var p = Read(); var probe = await SqlConnectionService.Probe(p, sqlPassword.Text);
        status.Text = $"SQL สำเร็จ: {probe.Machine}\\{probe.Instance} · {probe.Version}\n{probe.GameDatabase} / {probe.MemberDatabase} อ่านได้ · " + (probe.AdminReady ? "ฐาน GMTool รุ่น 2 พร้อม" : "ยังต้องตั้งค่าฐาน GMTool ครั้งแรก");
    });
    Task TestProcesses() => Work(async () =>
    {
        var p = Read(); var probe = await SqlConnectionService.Probe(p, sqlPassword.Text);
        var check = new GameProcessGuard(probe.Machine, p.EffectiveGameHost, p.WindowsUser, windowsPassword.Text);
        status.Text = (await Task.Run(check.Check)).Message;
    });
    async Task Initialize()
    {
        ConnectionProfile p;
        try { p = Read(); } catch (Exception e) { Ui.Error(this, e); return; }
        using var form = new Form(); Ui.Form(form, "ตั้งค่าผู้ดูแล GMTool ครั้งแรก", new Size(650, 460)); form.MaximizeBox = false;
        var flow = Ui.Flow(true); var fields = Ui.Fields(); var name = Ui.Input(p.AdminName == "" ? "owner" : p.AdminName); var password = Ui.Input(password: true); var confirm = Ui.Input(password: true);
        bool setupRunning = false;
        form.FormClosing += (_, e) => { if (setupRunning) e.Cancel = true; };
        flow.Controls.Add(Ui.Label($"SQL {p.Host}:{p.Port}\nสร้าง/อัปเดตเฉพาะฐานประวัติ {p.AdminDatabase}\nใช้ฐานเกม {p.GameDatabase} และสมาชิก {p.MemberDatabase} เดิม"));
        Ui.Field(fields, "ชื่อผู้ดูแล GMTool", name); Ui.Field(fields, "รหัส 12–128 ตัว", password); Ui.Field(fields, "ยืนยันรหัส", confirm); flow.Controls.Add(fields);
        flow.Controls.Add(Ui.Button("สร้างฐาน / ผู้ดูแล", async (_, _) =>
        {
            if (password.Text != confirm.Text) { MessageBox.Show(form, "รหัสผ่านยืนยันไม่ตรงกัน"); return; }
            form.Enabled = false; form.UseWaitCursor = true; setupRunning = true;
            try { bool created = await SqlConnectionService.Initialize(p, sqlPassword.Text, name.Text.Trim(), password.Text); if (created) original.AdminName = name.Text.Trim(); if (Ui.Alive(this)) status.Text = created ? "ตั้งค่าฐาน GMTool และผู้ดูแลสำเร็จ" : "ฐาน GMTool พร้อมแล้ว ใช้บัญชี owner เดิม (ไม่ได้เปลี่ยนบัญชีหรือรหัสเดิม)"; setupRunning = false; if (Ui.Alive(form)) { form.DialogResult = DialogResult.OK; form.Close(); } }
            catch (Exception e) { setupRunning = false; Ui.Error(form, e is SqlException sql ? new InvalidOperationException(SqlConnectionService.Error(sql)) : e); }
            finally { setupRunning = false; password.Clear(); confirm.Clear(); if (Ui.Alive(form)) { form.Enabled = true; form.UseWaitCursor = false; } }
        }, true)); form.Controls.Add(flow);
        if(form.ShowDialog(this)==DialogResult.OK)
        {
            try
            {
                var saved=Read();ConfigStore.SaveSecrets(saved,sqlPassword.Text,windowsPassword.Text);ConfigStore.Save(saved);Result=saved;ProfileChanged=true;
            }
            catch (Exception e) { status.Text = "ตั้งค่าฐานสำเร็จ แต่บันทึก GMToolConfig ไม่สำเร็จ: " + e.Message; Ui.Error(this, e); }
        }
    }
    void Save()
    {
        try { var p = Read(); ConfigStore.SaveSecrets(p, sqlPassword.Text, windowsPassword.Text); ConfigStore.Save(p); Result = p; DialogResult = DialogResult.OK; Close(); }
        catch (Exception e) { Ui.Error(this, e); }
    }
    void PickCertificate()
    {
        using var picker = new OpenFileDialog { Title = "เลือกใบรับรองสาธารณะของ Nage9 Web Admin", Filter = "Public certificate (*.cer;*.crt)|*.cer;*.crt", CheckFileExists = true };
        if (picker.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            using var cert = X509CertificateLoader.LoadCertificateFromFile(picker.FileName); string hash = Convert.ToHexString(SHA256.HashData(cert.RawData));
            string details = $"เชื่อถือใบรับรองนี้เฉพาะ HTTPS ใน GMTool?\n\n{cert.Subject}\nหมดอายุ: {cert.NotAfter:g}\nSHA-256:\n{hash[..32]}\n{hash[32..]}\n\nตรวจลายนิ้วมือกับไฟล์บนเซิร์ฟเวอร์ก่อนยืนยัน\nไม่มีการเพิ่ม Trusted Root ของ Windows";
            if (MessageBox.Show(this, details, "ตรวจใบรับรองเซิร์ฟเวอร์", MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes) { certificate.Text = picker.FileName; certificateSha256 = hash; }
        }
        catch (Exception e) { Ui.Error(this, e); }
    }
}
