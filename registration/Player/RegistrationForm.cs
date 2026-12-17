namespace NageRegister;

internal sealed class RegistrationForm : Form
{
    private readonly RegistrationClient api;
    private readonly TextBox login = new() { Name = "RegistrationLogin", MaxLength = 15, PlaceholderText = "ชื่อบัญชีเข้าเกม", Dock = DockStyle.Top };
    private readonly TextBox password = new() { Name = "RegistrationPassword", MaxLength = 15, UseSystemPasswordChar = true, Dock = DockStyle.Top };
    private readonly TextBox confirm = new() { Name = "RegistrationConfirm", MaxLength = 15, UseSystemPasswordChar = true, Dock = DockStyle.Top };
    private readonly Button submit = new() { Name = "RegistrationSubmit", Text = "สร้างบัญชีผู้เล่น", Dock = DockStyle.Fill, FlatStyle = FlatStyle.Flat, BackColor = Color.FromArgb(15, 111, 113), ForeColor = Color.White };
    private readonly Button cancel = new() { Name = "RegistrationCancel", Text = "กลับเข้าเกม", Dock = DockStyle.Fill, FlatStyle = FlatStyle.Flat };
    private readonly TextBox status = new() { Name = "RegistrationStatus", Multiline = true, ReadOnly = true, BorderStyle = BorderStyle.None, Dock = DockStyle.Fill, BackColor = Color.FromArgb(247, 249, 250), ScrollBars = ScrollBars.Vertical, TabStop = false };
    private CancellationTokenSource? pending;
    private bool succeeded;

    public RegistrationForm(RegistrationClient api)
    {
        this.api = api;
        Text = "สมัครสมาชิก N-AGE";
        Name = "NageRegistrationForm";
        Font = new Font("Leelawadee UI", 10F);
        BackColor = Color.FromArgb(247, 249, 250);
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(510, 690);
        MinimumSize = new Size(470, 690);
        MaximumSize = new Size(760, 1000);
        StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.Sizable;
        MaximizeBox = false;
        Icon = SystemIcons.Application;

        var root = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Margin = Padding.Empty };
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 116));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        root.RowStyles.Add(new RowStyle(SizeType.Absolute, 62));
        var header = new Panel { Dock = DockStyle.Fill, BackColor = Color.FromArgb(19, 40, 59), Padding = new Padding(26, 15, 20, 10) };
        header.Controls.Add(new Label { Text = "สร้างไอดี แล้วกลับเข้าเกมได้ทันที", Dock = DockStyle.Bottom, Height = 28, ForeColor = Color.FromArgb(191, 217, 223) });
        header.Controls.Add(new Label { Text = "N-AGE  /  สมัครสมาชิก", Dock = DockStyle.Top, Height = 45, Font = new Font(Font.FontFamily, 19F, FontStyle.Bold), ForeColor = Color.White });
        root.Controls.Add(header, 0, 0);

        var body = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 11, Padding = new Padding(28, 15, 28, 8), Margin = Padding.Empty };
        foreach (int height in new[] { 28, 32, 31, 30, 32, 44, 30, 32, 15, 46 })
            body.RowStyles.Add(new RowStyle(SizeType.Absolute, height));
        body.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        body.Controls.Add(new Label { Text = "ชื่อบัญชี", Dock = DockStyle.Fill }, 0, 0);
        body.Controls.Add(login, 0, 1);
        body.Controls.Add(Hint("A–Z, a–z, 0–9 หรือ _ จำนวน 3–15 ตัว"), 0, 2);
        body.Controls.Add(new Label { Text = "รหัสผ่าน", Dock = DockStyle.Fill }, 0, 3);
        body.Controls.Add(password, 0, 4);
        body.Controls.Add(Hint("6–15 ตัว: อังกฤษ ตัวเลข หรือ\n!@#$%^&*()_+-=.?"), 0, 5);
        body.Controls.Add(new Label { Text = "ยืนยันรหัสผ่าน", Dock = DockStyle.Fill }, 0, 6);
        body.Controls.Add(confirm, 0, 7);
        body.Controls.Add(submit, 0, 9);
        var statusPanel = new Panel { Dock = DockStyle.Fill, Padding = new Padding(0, 12, 0, 0) };
        statusPanel.Controls.Add(status);
        body.Controls.Add(statusPanel, 0, 10);
        root.Controls.Add(body, 0, 1);
        var footer = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, Padding = new Padding(28, 6, 28, 12), Margin = Padding.Empty };
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 120));
        footer.Controls.Add(new Label { Text = "เชื่อมต่อ: " + api.Server, Name = "RegistrationServer", Dock = DockStyle.Fill, Font = new Font(Font.FontFamily, 8.5F), ForeColor = Color.DimGray, AutoEllipsis = true, TextAlign = ContentAlignment.MiddleLeft }, 0, 0);
        footer.Controls.Add(cancel, 1, 0);
        root.Controls.Add(footer, 0, 2);
        Controls.Add(root);
        AcceptButton = submit;
        CancelButton = cancel;
        // Assigning CancelButton gives the button DialogResult.Cancel, which closes a modal
        // (ShowDialog) form on every click. Clear it so an in-flight request is only cancelled;
        // the form closes only when the cancel/return button is pressed while idle.
        cancel.DialogResult = DialogResult.None;
        submit.Click += async (_, _) => await SubmitAsync();
        cancel.Click += (_, _) => CancelOrClose();
        FormClosing += (_, _) => { pending?.Cancel(); password.Clear(); confirm.Clear(); };
        FormClosed += (_, _) => { password.Clear(); confirm.Clear(); };
        status.Text = "ใช้บัญชีผู้เล่นใหม่ ไม่ต้องระบุรหัส SQL หรือบัญชีผู้ดูแล";
    }

    private Label Hint(string text) => new() { Text = text, Dock = DockStyle.Fill, Font = new Font(Font.FontFamily, 8.8F), ForeColor = Color.DimGray };

    internal bool Busy => pending is not null;

    internal void CancelOrClose()
    {
        if (pending is not null) { try { pending.Cancel(); } catch (ObjectDisposedException) { } return; }
        Close();
    }

    internal async Task SubmitAsync()
    {
        if (pending is not null) return;
        if (succeeded) { Close(); return; }
        string? invalid = RegistrationRules.Validate(login.Text, password.Text, confirm.Text);
        if (invalid is not null) { PresentMessage(invalid, false); return; }
        pending = new CancellationTokenSource();
        SetBusy(true);
        PresentMessage("กำลังสร้างบัญชี กรุณารอสักครู่…", null);
        try
        {
            string message = await api.RegisterAsync(login.Text, password.Text, confirm.Text, pending.Token);
            if (IsDisposed || Disposing) return;
            succeeded = true;
            password.Clear(); confirm.Clear();
            PresentMessage(message, true);
            submit.Text = "สมัครสำเร็จ • กลับเข้าเกม";
        }
        catch (OperationCanceledException)
        { if (!IsDisposed && !Disposing) PresentMessage("ยกเลิกการส่งคำขอแล้ว", null); }
        catch (RegistrationException e)
        {
            if (!IsDisposed && !Disposing)
            {
                confirm.Clear();
                PresentMessage(e.Message, false);
            }
        }
        catch (Exception)
        {
            if (!IsDisposed && !Disposing)
            {
                confirm.Clear();
                PresentMessage("สมัครสมาชิกไม่สำเร็จ กรุณาปิดแล้วลองใหม่ หรือติดต่อผู้ดูแล", false);
            }
        }
        finally
        {
            pending.Dispose(); pending = null;
            if (!IsDisposed && !Disposing) SetBusy(false);
        }
    }

    private void SetBusy(bool busy)
    {
        login.Enabled = password.Enabled = confirm.Enabled = !busy && !succeeded;
        submit.Enabled = !busy;
        submit.Text = busy ? "กำลังสมัคร…" : succeeded ? "สมัครสำเร็จ • กลับเข้าเกม" : "สร้างบัญชีผู้เล่น";
        cancel.Text = busy ? "ยกเลิก" : "กลับเข้าเกม";
        UseWaitCursor = busy;
    }

    internal void PresentMessage(string message, bool? success)
    {
        status.Text = message;
        status.ForeColor = success == true ? Color.FromArgb(13, 104, 76) : success == false ? Color.FromArgb(169, 39, 45) : Color.FromArgb(58, 75, 86);
    }
}
