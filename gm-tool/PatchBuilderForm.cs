namespace NageGmTool;

internal sealed class PatchBuilderForm : Form
{
    readonly TextBox baseline = Ui.Input(), updated = Ui.Input(), output = Ui.Input(), patchName = Ui.Input("Nage9-Client-" + DateTime.Now.ToString("yyyyMMdd-HHmmss"));
    readonly DataGridView grid = Ui.Grid();
    readonly Label summary = Ui.Label("เลือก Client ชุดเก่าและชุดแก้ไข แล้วกดเทียบไฟล์");
    readonly Button scanButton, buildButton;
    readonly TableLayoutPanel folders = new() { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 3, Padding = new Padding(8) };
    readonly FlowLayoutPanel actions = new() { Dock = DockStyle.Top, AutoSize = true, Padding = new Padding(6), WrapContents = true };
    readonly TextBox details = new() { Dock = DockStyle.Fill, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = false };
    PatchScan? scan; CancellationTokenSource? cancellation; bool busy;

    internal PatchBuilderForm()
    {
        Ui.Form(this, "Nage9 — สร้างแพตช์ Client", new Size(1080, 730));
        baseline.Name = "PatchBaseline"; updated.Name = "PatchUpdated"; output.Name = "PatchOutput"; patchName.Name = "PatchName";
        grid.Name = "PatchFiles"; summary.Name = "PatchSummary"; details.Name = "PatchDetails";
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 5, Padding = new Padding(12) };
        layout.ColumnStyles.Add(new(SizeType.Percent, 100));
        layout.RowStyles.Add(new(SizeType.AutoSize)); layout.RowStyles.Add(new(SizeType.AutoSize)); layout.RowStyles.Add(new(SizeType.AutoSize));
        layout.RowStyles.Add(new(SizeType.Percent, 100)); layout.RowStyles.Add(new(SizeType.AutoSize));
        var title = Ui.Label("จัดแพตช์ให้ผู้เล่นจากไฟล์ที่เปลี่ยน", true);
        layout.Controls.Add(title, 0, 0);
        folders.ColumnStyles.Add(new(SizeType.Absolute, 165)); folders.ColumnStyles.Add(new(SizeType.Percent, 100)); folders.ColumnStyles.Add(new(SizeType.AutoSize));
        AddFolder("Client ชุดเก่า", baseline, 0); AddFolder("Client ชุดแก้ไข", updated, 1); AddFolder("เก็บแพตช์ที่", output, 2);
        folders.Controls.Add(Ui.Label("ชื่อแพตช์"), 0, 3); patchName.Dock = DockStyle.Fill; folders.Controls.Add(patchName, 1, 3);
        layout.Controls.Add(folders, 0, 1);
        scanButton = Ui.Button("1. เทียบไฟล์", async (_, _) => await AnalyzeAsync(), true); scanButton.Name = "PatchAnalyze";
        buildButton = Ui.Button("2. สร้าง ZIP จากที่เลือก", async (_, _) => await BuildAsync(), true); buildButton.Enabled = false; buildButton.Name = "PatchBuild";
        actions.Controls.Add(scanButton); actions.Controls.Add(Ui.Button("เลือกทั้งหมด", (_, _) => SelectFiles(true)));
        actions.Controls.Add(Ui.Button("ไม่เลือกทั้งหมด", (_, _) => SelectFiles(false))); actions.Controls.Add(buildButton);
        actions.Controls.Add(Ui.Button("ยกเลิกงาน", (_, _) => cancellation?.Cancel())); layout.Controls.Add(actions, 0, 2);
        var tabs = new TabControl { Dock = DockStyle.Fill };
        var filesPage = new TabPage("ไฟล์ที่เพิ่ม / เปลี่ยน"); filesPage.Controls.Add(grid); tabs.TabPages.Add(filesPage);
        var detailsPage = new TabPage("รายการไม่รวม / ไฟล์ที่หาย"); detailsPage.Controls.Add(details); tabs.TabPages.Add(detailsPage);
        layout.Controls.Add(tabs, 0, 3);
        var footer = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, AutoSize = true };
        footer.ColumnStyles.Add(new(SizeType.Percent, 100)); summary.Dock = DockStyle.Fill; footer.Controls.Add(summary);
        var note = Ui.Label("ZIP จะมี GameRoot สำหรับวางทับ และ manifest SHA256 • ไม่ลบไฟล์เก่าให้อัตโนมัติ\nกรองชุดติดตั้ง / archive / รายงาน / ค่าประจำเครื่องที่รู้จักออก • ตรวจรายการและไฟล์ที่จะส่งก่อนส่งแพตช์");
        note.Dock = DockStyle.Fill; footer.Controls.Add(note); layout.Controls.Add(footer, 0, 4); Controls.Add(layout);
        grid.AutoGenerateColumns = false; grid.ReadOnly = false;
        grid.Columns.Add(new DataGridViewCheckBoxColumn { Name = "Include", HeaderText = "รวม", Width = 55, ReadOnly = false });
        foreach (var (name, label) in new[] { ("Path", "ไฟล์"), ("Status", "ประเภท"), ("Bytes", "ไบต์"), ("Sha256", "SHA256 ใหม่") })
            grid.Columns.Add(new DataGridViewTextBoxColumn { Name = name, HeaderText = label, ReadOnly = true });
        grid.Columns["Path"]!.AutoSizeMode = DataGridViewAutoSizeColumnMode.Fill;
        grid.CurrentCellDirtyStateChanged += (_, _) => { if (grid.IsCurrentCellDirty) grid.CommitEdit(DataGridViewDataErrorContexts.Commit); };
        foreach (var box in new[] { baseline, updated }) box.TextChanged += (_, _) => { if (!busy) { scan = null; buildButton.Enabled = false; } };
        FormClosing += (_, e) => { if (busy) { cancellation?.Cancel(); e.Cancel = true; summary.Text = "กำลังยกเลิกงาน รอสักครู่แล้วปิดหน้าต่างอีกครั้ง"; } };
    }
    void AddFolder(string title, TextBox box, int row)
    {
        folders.RowCount = row + 1; box.Dock = DockStyle.Fill;
        folders.Controls.Add(Ui.Label(title), 0, row); folders.Controls.Add(box, 1, row);
        folders.Controls.Add(Ui.Button("เลือก…", (_, _) => { using var dialog = new FolderBrowserDialog { Description = title, UseDescriptionForTitle = true, SelectedPath = box.Text }; if (dialog.ShowDialog(this) == DialogResult.OK) box.Text = dialog.SelectedPath; }), 2, row);
    }
    void SelectFiles(bool selected) { if (busy) return; foreach (DataGridViewRow row in grid.Rows) row.Cells["Include"].Value = selected; }
    void SetBusy(bool value)
    {
        busy = value; folders.Enabled = !value; grid.Enabled = !value; scanButton.Enabled = !value;
        buildButton.Enabled = !value && scan?.Changed.Count > 0; UseWaitCursor = value;
        if (value) cancellation = new CancellationTokenSource(); else { cancellation?.Dispose(); cancellation = null; }
    }
    async Task AnalyzeAsync()
    {
        if (busy) return; string oldFolder = baseline.Text, newFolder = updated.Text; SetBusy(true); scan = null; grid.Rows.Clear();
        try
        {
            var progress = new Progress<string>(message => { if (busy && !IsDisposed) summary.Text = message; });
            var result = await Task.Run(() => PatchPack.Analyze(oldFolder, newFolder, cancellation!.Token, progress));
            if (!IsDisposed) PresentScan(result);
        }
        catch (OperationCanceledException) { summary.Text = "ยกเลิกการเทียบไฟล์แล้ว"; }
        catch (Exception e) { summary.Text = "เทียบไฟล์ไม่สำเร็จ"; Ui.Error(this, e); }
        finally { SetBusy(false); }
    }
    // Presents an already-completed scan. This does not read folders, execute a
    // patch, or touch SQL; the offscreen UI harness supplies synthetic results.
    internal void PresentScan(PatchScan result)
    {
        if (IsDisposed) return;
        baseline.Text = result.BaseRoot; updated.Text = result.UpdatedRoot;
        scan = result; grid.Rows.Clear();
        foreach (var item in result.Changed)
            grid.Rows.Add(true, item.Path, item.Status == "new" ? "เพิ่มใหม่" : "เปลี่ยน", item.Bytes.ToString("N0"), item.Sha256);
        details.Text = "ไฟล์ที่หายจากชุดใหม่ (รายงานเท่านั้น ไม่สั่งลบ)\r\n" + string.Join("\r\n", result.Removed) +
            "\r\n\r\nรายการไม่รวมจากชุดใหม่\r\n" + string.Join("\r\n", result.Ignored.Select(f => f.Path + " — " + f.Reason));
        summary.Text = $"เพิ่ม/เปลี่ยน {result.Changed.Count:N0} ไฟล์ • เหมือนเดิม {result.Unchanged:N0} • หาย {result.Removed.Count:N0} • ไม่รวม {result.Ignored.Count:N0}";
        buildButton.Enabled = !busy && result.Changed.Count > 0;
    }
    async Task BuildAsync()
    {
        if (busy || scan == null) return; grid.EndEdit();
        string[] selected = grid.Rows.Cast<DataGridViewRow>().Where(r => r.Cells["Include"].Value is true).Select(r => r.Cells["Path"].Value!.ToString()!).ToArray();
        string folder = output.Text, name = patchName.Text.Trim(); var snapshot = scan; SetBusy(true); summary.Text = "กำลังสร้าง ZIP และอ่านกลับตรวจสอบทุกไฟล์…";
        try
        {
            var result = await Task.Run(() => PatchPack.Build(snapshot, selected, folder, name, cancellation!.Token));
            summary.Text = $"สร้างแล้ว {result.Files:N0} ไฟล์ • {result.Bytes:N0} ไบต์";
            MessageBox.Show(this, "สร้างและตรวจ ZIP สำเร็จ\n" + result.ZipPath + "\n\nSHA256: " + result.Sha256, "แพตช์พร้อมทดสอบ", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        catch (OperationCanceledException) { summary.Text = "ยกเลิกการสร้างแพตช์แล้ว"; }
        catch (Exception e) { summary.Text = "สร้างแพตช์ไม่สำเร็จ"; Ui.Error(this, e); }
        finally { SetBusy(false); }
    }
}
