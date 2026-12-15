using System.Data;
using System.Text.Json.Nodes;

namespace NageGmTool;
static class Ui
{
    sealed class ReviewForm:Form
    {
        protected override bool ProcessCmdKey(ref Message msg,Keys keyData)
        {if(keyData==(Keys.Control|Keys.Enter)){DialogResult=DialogResult.OK;Close();return true;}return base.ProcessCmdKey(ref msg,keyData);}
    }
    public static readonly Color Navy = Color.FromArgb(17, 43, 58), Teal = Color.FromArgb(0, 120, 119), Canvas = Color.FromArgb(242, 246, 249), Ink = Color.FromArgb(28, 49, 62);
    public static readonly Font Font = new("Leelawadee UI", 10F);
    public static void Form(Form f, string title, Size size)
    {
        f.Text = title; f.ClientSize = size; f.MinimumSize = size; f.Font = Font; f.BackColor = Canvas; f.ForeColor = Ink;
        f.StartPosition = FormStartPosition.CenterScreen; f.AutoScaleMode = AutoScaleMode.Dpi;
    }
    public static Label Label(string text, bool title = false) => new() { Text = text, AutoSize = true, MaximumSize = new Size(1050, 0), Margin = new Padding(6, 8, 6, 5), Font = title ? new Font(Font.FontFamily, 17, FontStyle.Bold) : Font };
    public static Button Button(string text, EventHandler click, bool primary = false)
    {
        var b = new Button { Text = text, AutoSize = true, MinimumSize = new Size(95, 37), Padding = new Padding(9, 2, 9, 2), Margin = new Padding(5), FlatStyle = FlatStyle.Flat, BackColor = primary ? Teal : Color.White, ForeColor = primary ? Color.White : Ink };
        b.FlatAppearance.BorderColor = primary ? Teal : Color.FromArgb(207, 219, 225); b.Click += click; return b;
    }
    public static TextBox Input(string value = "", bool password = false) => new() { Text = value, Width = 310, Margin = new Padding(6), UseSystemPasswordChar = password };
    public static FlowLayoutPanel Flow(bool vertical = false) => new() { Dock = DockStyle.Fill, FlowDirection = vertical ? FlowDirection.TopDown : FlowDirection.LeftToRight, WrapContents = !vertical, AutoScroll = true, Padding = new Padding(12) };
    public static TableLayoutPanel Fields() => new() { AutoSize = true, Dock = DockStyle.Top, ColumnCount = 2, Padding = new Padding(12) };
    public static void Field(TableLayoutPanel panel, string label, Control control)
    {
        int r = panel.RowCount++; panel.Controls.Add(Label(label), 0, r); panel.Controls.Add(control, 1, r);
    }
    public static DataGridView Grid()
    {
        var grid=new DataGridView
    {
        AccessibleName = "ตารางข้อมูล",
        Dock = DockStyle.Fill, ReadOnly = true, MultiSelect = false, SelectionMode = DataGridViewSelectionMode.FullRowSelect,
        AllowUserToAddRows = false, AllowUserToDeleteRows = false, AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.DisplayedCells,
        BackgroundColor = Color.White, BorderStyle = BorderStyle.None, RowHeadersVisible = false, AutoGenerateColumns = true,
        ClipboardCopyMode = DataGridViewClipboardCopyMode.EnableAlwaysIncludeHeaderText,
        RowTemplate = { Height = 34 }, ColumnHeadersHeight = 36, EnableHeadersVisualStyles = false,
        ColumnHeadersDefaultCellStyle = new DataGridViewCellStyle { BackColor = Navy, ForeColor = Color.White, Padding = new Padding(6) },
        DefaultCellStyle = new DataGridViewCellStyle { ForeColor = Ink, SelectionBackColor = Color.FromArgb(211, 236, 234), SelectionForeColor = Ink, Padding = new Padding(5) }
        };
        ThaiDisplay.Attach(grid);return grid;
    }
    public static void Bind(DataGridView grid, JsonArray rows,TableView view=TableView.General)
    {
        var table = new DataTable();
        var columns = rows.OfType<JsonObject>().SelectMany(r => r.Select(x => x.Key)).Distinct().Where(k => k != "editToken").ToArray();
        foreach (var c in columns) table.Columns.Add(c, typeof(string));
        foreach (var row in rows) table.Rows.Add(columns.Select(c => (object?)row?[c]?.ToString() ?? "").ToArray());
        grid.Tag=new DisplayOptions(view);grid.DataSource = table;
        foreach(DataGridViewColumn column in grid.Columns)column.HeaderText=ThaiDisplay.Header(column.Name);
    }
    public static string Value(JsonNode row, string key) => row[key]?.ToString() ?? "";
    public static string? Selected(DataGridView grid, string key) => grid.SelectedRows.Count == 1 ? grid.SelectedRows[0].Cells[key].Value?.ToString() : null;
    public static void Error(IWin32Window? owner, Exception e)
    {
        string text = e is HttpRequestException ? "เชื่อมต่อ HTTPS ไม่สำเร็จ ตรวจ URL/พอร์ต และเลือกไฟล์ .cer ของเซิร์ฟเวอร์หากใช้ใบรับรองเซ็นเอง" : e is TaskCanceledException ? "เซิร์ฟเวอร์ไม่ตอบกลับภายในเวลาที่กำหนด" : e.Message;
        // A form closed while a request was in flight must not be used as the dialog owner.
        if (owner is Control { IsDisposed: false, Disposing: false, IsHandleCreated: true }) MessageBox.Show(owner, text, "Nage9 GMTool", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        else MessageBox.Show(text, "Nage9 GMTool", MessageBoxButtons.OK, MessageBoxIcon.Warning);
    }
    public static bool Alive(Control c) => !c.IsDisposed && !c.Disposing;
    // Server edit-token conflicts all report "...เปลี่ยนแล้ว..." (data changed); other 409s are validation/domain errors.
    public static bool StaleToken(Exception e) => e is ApiException { Status: 409 } a && a.Message.Contains("เปลี่ยนแล้ว", StringComparison.Ordinal);
    // Disposes dynamically created children before clearing; persistent controls listed in keep are only detached.
    public static void ClearControls(Control parent, params Control[] keep)
    {
        var old = parent.Controls.Cast<Control>().ToArray(); parent.Controls.Clear();
        foreach (var c in old) if (!keep.Contains(c)) c.Dispose();
    }
    public static bool Reason(IWin32Window owner, string title, out string reason)
    {
        using var form = new Form(); Form(form, title, new Size(560, 230)); form.MaximizeBox = false; form.MinimizeBox = false;
        var body = Flow(true); var input = Input(); input.Width = 490; input.MaxLength = 250;
        body.Controls.Add(Label("เหตุผลในการเปลี่ยน 5–250 ตัวอักษร")); body.Controls.Add(input);
        body.Controls.Add(Button("ดำเนินการต่อ", (_, _) => { if (input.Text.Trim().Length >= 5) { form.DialogResult = DialogResult.OK; form.Close(); } else MessageBox.Show(form, "กรุณาระบุเหตุผลอย่างน้อย 5 ตัวอักษร"); }, true));
        form.Controls.Add(body); bool ok = form.ShowDialog(owner) == DialogResult.OK; reason = input.Text.Trim(); return ok;
    }
    public static bool Review(IWin32Window owner, string title, IEnumerable<(string field, string before, string after)> changes, string reason)
    {
        using var form = new ReviewForm(); Form(form, title, new Size(710, 480)); form.MaximizeBox = false; form.MinimizeBox = false;
        var grid = Grid(); var rows = new JsonArray(); foreach (var (field, before, after) in changes) rows.Add(new JsonObject { ["ข้อมูล"] = field, ["ก่อน"] = before, ["หลัง"] = after }); Bind(grid, rows);
        var bottom = new FlowLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12) };
        var reasonBox = new TextBox { Text = "เหตุผล: " + reason, Multiline = true, ReadOnly = true, Width = 640, Height = 65, ScrollBars = ScrollBars.Vertical, BackColor = Color.White };
        bottom.Controls.Add(reasonBox); bottom.SetFlowBreak(reasonBox, true);
        var save = Button("ยืนยันบันทึก (Ctrl+Enter)", (_, _) => { form.DialogResult = DialogResult.OK; form.Close(); }, true);
        var cancel = Button("ยกเลิก", (_, _) => form.Close()); bottom.Controls.Add(save); bottom.Controls.Add(cancel);
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2 };
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 145));
        layout.Controls.Add(grid, 0, 0); layout.Controls.Add(bottom, 0, 1); form.Controls.Add(layout); form.CancelButton = cancel;
        return form.ShowDialog(owner) == DialogResult.OK;
    }
}
