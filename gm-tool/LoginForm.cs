using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

namespace NageGmTool;

sealed class LoginForm : Form
{
    ConnectionProfile profile;
    readonly TextBox connection = Ui.Input(), user = Ui.Input(), password = Ui.Input(password: true), sqlPassword = Ui.Input(password: true), windowsPassword = Ui.Input(password: true);
    readonly TableLayoutPanel fields = Ui.Fields();
    readonly Button login;
    public LoginForm()
    {
        profile = ConfigStore.Load(); Ui.Form(this, "Nage9 GMTool 3 — เข้าสู่ระบบ", new Size(790, 615)); MaximizeBox = false;
        var body = Ui.Flow(true); body.Padding = new Padding(22);
        body.Controls.Add(Ui.Label("NAGE  /  GM TOOL 3", true));
        body.Controls.Add(Ui.Label("SQL Direct แบบ RAN • ตั้ง IP / TCP Port / ฐานข้อมูลด้วย GMToolConfig"));
        connection.ReadOnly = true; foreach (var input in new[] { connection, user, password, sqlPassword, windowsPassword }) input.Width = 485;
        connection.AccessibleName = "การเชื่อมต่อปัจจุบัน"; user.AccessibleName = "ชื่อผู้ดูแล GMTool"; password.AccessibleName = "รหัสผ่าน GMTool"; sqlPassword.AccessibleName = "รหัสผ่าน SQL"; windowsPassword.AccessibleName = "รหัสผ่าน Windows เครื่องเกม";
        user.MaxLength = 32; password.MaxLength = 128; body.Controls.Add(fields);
        body.Controls.Add(Ui.Button("GMToolConfig — ตั้งค่าการเชื่อมต่อ", (_, _) => Configure()));
        body.Controls.Add(Ui.Label("ชื่อผู้ดูแล / รหัส GMTool ใช้บัญชี owner, editor หรือ viewer เดิม\nถ้ายังไม่มี กด ‘ตั้งค่าฐาน GMTool ครั้งแรก’ ใน GMToolConfig\nจำรหัส SQL ได้เฉพาะเมื่อเลือก DPAPI ใน Config • ไม่บันทึกรหัส GMTool"));
        login = Ui.Button("เชื่อมต่อและเข้าสู่ GMTool", async (_, _) => await Connect(), true); body.Controls.Add(login); AcceptButton = login;
        Controls.Add(body); RefreshProfile();
    }
    void RefreshProfile()
    {
        // Labels are recreated on every refresh; the input boxes are persistent and only detached.
        Ui.ClearControls(fields, connection, user, password, sqlPassword, windowsPassword); fields.RowStyles.Clear(); fields.RowCount = 0;
        connection.Text = profile.Mode == "DirectSql" ? $"SQL {profile.Host}:{profile.Port} · {profile.GameDatabase} / {profile.MemberDatabase}" : profile.WebServer;
        Ui.Field(fields, "เซิร์ฟเวอร์", connection);
        bool direct = profile.Mode == "DirectSql";
        bool showSql = direct && profile.Authentication == "SqlPassword", showWindows = direct && profile.WindowsUser != "";
        sqlPassword.Visible = showSql; windowsPassword.Visible = showWindows;
        if (showSql) Ui.Field(fields, "รหัส SQL: " + profile.SqlUser, sqlPassword);
        if (showWindows) Ui.Field(fields, "รหัส Windows เครื่องเกม", windowsPassword);
        Ui.Field(fields, "ชื่อผู้ดูแล GMTool", user); Ui.Field(fields, "รหัสผ่าน GMTool", password);
        user.Text = profile.AdminName;
        var secrets = ConfigStore.Secrets(profile); sqlPassword.Text = secrets.SqlPassword; windowsPassword.Text = secrets.WindowsPassword;
    }
    void Configure()
    {
        try
        {
            using var config = new ConfigurationForm(ConfigStore.Load());
            // A completed first-time setup persists the profile even if the dialog is then cancelled.
            bool accepted = config.ShowDialog(this) == DialogResult.OK;
            if ((!accepted && !config.ProfileChanged) || config.Result == null) return;
            profile = config.Result; RefreshProfile(); sqlPassword.Text = config.SqlPassword; windowsPassword.Text = config.WindowsPassword;
        }
        catch (Exception e) { Ui.Error(this, e); }
    }
    async Task Connect()
    {
        if (string.IsNullOrWhiteSpace(user.Text) || password.Text == "") { MessageBox.Show(this, "กรอกชื่อผู้ดูแลและรหัสผ่าน GMTool"); return; }
        Enabled = false; UseWaitCursor = true; ApiClient? api = null;
        try
        {
            profile.Validate();
            if (profile.Mode == "DirectSql") api = new ApiClient(profile, sqlPassword.Text, windowsPassword.Text);
            else
            {
                if (profile.CertificateFile != "")
                {
                    using var cert = X509CertificateLoader.LoadCertificateFromFile(profile.CertificateFile);
                    if (Convert.ToHexString(SHA256.HashData(cert.RawData)) != profile.CertificateSha256) throw new ArgumentException("ไฟล์ใบรับรองเปลี่ยนไป กรุณาเลือกและตรวจลายนิ้วมือใหม่ใน GMToolConfig");
                }
                api = new ApiClient(profile.WebServer, profile.CertificateFile);
            }
            await api.Login(user.Text.Trim(), password.Text);
            password.Clear(); sqlPassword.Clear(); windowsPassword.Clear(); profile.AdminName = api.UserName;
            try { ConfigStore.Save(profile); } catch { /* A read-only portable folder does not invalidate an authenticated session. */ }
            Hide(); using var main = new MainForm(api); main.ShowDialog(this);
        }
        catch (Exception e) { Ui.Error(this, e); }
        finally
        {
            password.Clear(); sqlPassword.Clear(); windowsPassword.Clear(); api?.Dispose(); Show(); Enabled = true; UseWaitCursor = false;
            try { var secrets = ConfigStore.Secrets(profile); sqlPassword.Text = secrets.SqlPassword; windowsPassword.Text = secrets.WindowsPassword; } catch { }
            password.Focus();
        }
    }
}
