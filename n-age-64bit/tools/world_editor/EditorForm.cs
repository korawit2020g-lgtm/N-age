namespace NageWorldEditor;

internal sealed class EditorForm : Form
{
    readonly string file;
    readonly List<Spawn> rows;
    readonly List<Spawn> otherMaps; // kept as they are; only Borbon is drawn here
    readonly HashSet<int> models;
    readonly Stack<List<Spawn>> undo = new();
    readonly MapCanvas canvas;
    readonly ListView list = new() { Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, MultiSelect = false, HideSelection = false, HeaderStyle = ColumnHeaderStyle.Nonclickable };
    readonly TableLayoutPanel fields = new() { Dock = DockStyle.Bottom, AutoSize = true, ColumnCount = 2, Padding = new Padding(8) };
    readonly ComboBox kind = new() { DropDownStyle = ComboBoxStyle.DropDownList }, model = new() { DropDownStyle = ComboBoxStyle.DropDownList };
    readonly TextBox name = new() { MaxLength = 16 };
    readonly NumericUpDown x = Number(0, 3276, 2, .25m), z = Number(0, 3276, 2, .25m), hp = Number(1, 2_000_000_000, 0, 50), count = Number(1, 50, 0, 1),
        radius = Number(0, 50, 1, 1), speed = Number(.1m, 20, 1, .5m), dir = Number(0, 31, 0, 1);
    readonly ToolStripButton addNpc = new("+ NPC"), addMonster = new("+ มอนสเตอร์"), save = new("บันทึก (Ctrl+S)"), back = new("ย้อนกลับ (Ctrl+Z)"),
        copy = new("ทำซ้ำ"), remove = new("ลบ"), fit = new("ดูทั้งแมพ");
    readonly ToolStripStatusLabel status = new() { Spring = true, TextAlign = ContentAlignment.MiddleLeft }, position = new();
    string savedText; // what the file held when it was last read or written
    bool dirty, filling, placingMonster;
    Control? remembered; // field whose current visit already has an undo step
    readonly bool hidden;

    static NumericUpDown Number(decimal min, decimal max, int places, decimal step) =>
        new() { Minimum = min, Maximum = max, DecimalPlaces = places, Increment = step };

    public EditorForm(string file, string client, bool hidden = false)
    {
        (this.file, this.hidden) = (file, hidden);
        savedText = File.Exists(file) ? File.ReadAllText(file) : "";
        rows = savedText.Length > 0 ? SpawnTable.Parse(savedText) : [];
        otherMaps = rows.FindAll(s => s.Map != 1);
        rows.RemoveAll(s => s.Map != 1);
        List<Model> available = ClientData.LoadModels(client);
        models = available.Select(m => m.Id).ToHashSet();
        canvas = new MapCanvas(ClientData.RenderMap(client), rows) { Dock = DockStyle.Fill };

        AutoScaleDimensions = new SizeF(96, 96);
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = new Font("Leelawadee UI", 10);
        ClientSize = new Size(1240, 780);
        MinimumSize = new Size(900, 640);
        StartPosition = FormStartPosition.CenterScreen;
        KeyPreview = true;

        kind.Items.AddRange(["NPC", "มอนสเตอร์"]);
        model.Items.AddRange([.. available]);
        list.Columns.Add("ชื่อ", 190);
        list.Columns.Add("พิกัด", 125);
        Field("ชนิด", kind); Field("ชื่อ (ไม่เกิน 16 ตัว)", name); Field("โมเดล", model); Field("X", x); Field("Z", z); Field("HP", hp);
        Field("จำนวนตัว", count); Field("รัศมีเดิน (0 = ยืนนิ่ง)", radius); Field("ความเร็วเดิน", speed); Field("ทิศ (0-31)", dir);
        fields.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 46));
        fields.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 54));
        var side = new Panel { Dock = DockStyle.Right, Width = 350 };
        side.Controls.Add(list);
        side.Controls.Add(fields);
        var tools = new ToolStrip { GripStyle = ToolStripGripStyle.Hidden, Padding = new Padding(8, 4, 8, 4), Font = Font };
        foreach (ToolStripButton b in new[] { addNpc, addMonster, copy, remove, back, fit, save })
        {
            b.DisplayStyle = ToolStripItemDisplayStyle.Text;
            b.Padding = new Padding(6, 2, 6, 2);
            if (b == copy || b == back || b == save) tools.Items.Add(new ToolStripSeparator());
            tools.Items.Add(b);
        }
        var bar = new StatusStrip { Font = Font };
        bar.Items.AddRange([status, position]);
        Controls.Add(canvas);
        Controls.Add(side);
        Controls.Add(tools);
        Controls.Add(bar);

        addNpc.Click += (_, _) => Place(false);
        addMonster.Click += (_, _) => Place(true);
        copy.Click += (_, _) => Duplicate();
        remove.Click += (_, _) => Delete();
        back.Click += (_, _) => Undo();
        save.Click += (_, _) => SaveFile();
        fit.Click += (_, _) => canvas.Fit();
        canvas.Picked += i => Pick(i);
        canvas.Placed += Add;
        canvas.DragStarted += Remember;
        canvas.RowMoved += () => { Fill(); Changed(); };
        canvas.DragEnded += RefreshList;
        canvas.Hover += p => position.Text = $"X {p.X:0.0}  Z {p.Y:0.0}";
        list.SelectedIndexChanged += (_, _) => { if (!filling && list.SelectedIndices.Count == 1) { Pick(list.SelectedIndices[0]); canvas.CenterOn(rows[canvas.Selected]); } };
        // One undo step per visit to a field, not one per keystroke.
        foreach (Control c in new Control[] { kind, name, model, x, z, hp, count, radius, speed, dir })
        {
            c.Enter += (_, _) => remembered = null;
            EventHandler edit = (_, _) =>
            {
                if (filling || canvas.Selected < 0) return;
                if (remembered != c) { Remember(); remembered = c; }
                Apply();
            };
            if (c is NumericUpDown n) n.ValueChanged += edit;
            else if (c is ComboBox b) b.SelectedIndexChanged += edit;
            else c.TextChanged += edit;
        }
        RefreshList();
        Pick(-1);
        Say($"โหลดแล้ว {rows.Count} แถว · ลากจุดเพื่อย้าย ลากพื้นเพื่อเลื่อน ล้อเมาส์เพื่อซูม");
        UpdateTitle();
    }

    protected override bool ShowWithoutActivation => hidden;

    void Field(string label, Control c)
    {
        fields.Controls.Add(new Label { Text = label, AutoSize = true, Anchor = AnchorStyles.Left });
        c.Dock = DockStyle.Fill;
        c.AccessibleName = label;
        fields.Controls.Add(c);
    }

    void Say(string text, bool bad = false) => (status.Text, status.ForeColor) = (text, bad ? Color.Firebrick : SystemColors.ControlText);
    void UpdateTitle() => Text = $"{(dirty ? "* " : "")}N-Age World Editor · Borbon · {file}";

    void Changed()
    {
        dirty = true;
        UpdateTitle();
        back.Enabled = undo.Count > 0;
        Say("มีการแก้ไขที่ยังไม่บันทึก");
        canvas.Invalidate();
    }

    void Remember() => undo.Push(rows.ConvertAll(s => s.Clone()));

    internal MapCanvas Canvas => canvas;
    internal IReadOnlyList<Spawn> Rows => rows;
    protected override void OnShown(EventArgs e) { base.OnShown(e); canvas.Fit(); }

    internal void Undo()
    {
        if (undo.Count == 0) return;
        List<Spawn> old = undo.Pop();
        rows.Clear();
        rows.AddRange(old);
        canvas.Selected = -1;
        RefreshList();
        Pick(-1);
        Changed();
    }

    void Place(bool monster)
    {
        bool on = !(canvas.Placing && placingMonster == monster);
        (canvas.Placing, placingMonster) = (on, monster);
        (addNpc.Checked, addMonster.Checked) = (on && !monster, on && monster);
        canvas.Cursor = on ? Cursors.Cross : Cursors.Default;
        if (on) Say("คลิกบนแผนที่ตรงจุดที่ต้องการวาง (Esc = ยกเลิก)");
    }

    internal void Add(PointF p)
    {
        bool m = placingMonster;
        if (canvas.Placing) Place(m);
        Remember();
        rows.Add(m
            ? new Spawn { Monster = true, Model = 11, Name = "มอนสเตอร์", Hp = 300, Count = 3, Radius = 8, X = p.X, Z = p.Y }
            : new Spawn { Model = 13, Name = "NPC ใหม่", X = p.X, Z = p.Y });
        RefreshList();
        Pick(rows.Count - 1);
        Changed();
    }

    internal void Duplicate()
    {
        if (canvas.Selected < 0) return;
        Remember();
        Spawn s = rows[canvas.Selected].Clone();
        s.X = Math.Min(3276, s.X + 3);
        rows.Add(s);
        RefreshList();
        Pick(rows.Count - 1);
        Changed();
    }

    internal void Delete()
    {
        if (canvas.Selected < 0) return;
        Remember();
        rows.RemoveAt(canvas.Selected);
        canvas.Selected = -1;
        RefreshList();
        Pick(-1);
        Changed();
    }

    internal void Pick(int i)
    {
        remembered = null;
        canvas.Selected = i;
        fields.Enabled = copy.Enabled = remove.Enabled = i >= 0;
        back.Enabled = undo.Count > 0;
        Fill();
        filling = true;
        list.SelectedIndices.Clear();
        if (i >= 0) { list.SelectedIndices.Add(i); list.EnsureVisible(i); }
        filling = false;
        canvas.Invalidate();
    }

    void Fill()
    {
        if (canvas.Selected < 0) return;
        filling = true;
        Spawn s = rows[canvas.Selected];
        kind.SelectedIndex = s.Monster ? 1 : 0;
        name.Text = s.Name;
        model.SelectedIndex = model.Items.Cast<Model>().ToList().FindIndex(m => m.Id == s.Model);
        Set(x, s.X); Set(z, s.Z); Set(hp, s.Hp); Set(count, s.Count); Set(radius, s.Radius); Set(speed, s.Speed); Set(dir, s.Dir);
        filling = false;
        static void Set(NumericUpDown n, double v) => n.Value = Math.Clamp((decimal)v, n.Minimum, n.Maximum);
    }

    void Apply()
    {
        Spawn s = rows[canvas.Selected];
        s.Monster = kind.SelectedIndex == 1;
        s.Name = name.Text;
        if (model.SelectedItem is Model m) s.Model = m.Id;
        (s.X, s.Z, s.Hp, s.Count) = ((double)x.Value, (double)z.Value, (int)hp.Value, (int)count.Value);
        (s.Radius, s.Speed, s.Dir) = ((double)radius.Value, (double)speed.Value, (int)dir.Value);
        ShowRow(list.Items[canvas.Selected], s);
        Changed();
        if (SpawnTable.NameError(s.Name) is { } e) Say(e, true);
    }

    static void ShowRow(ListViewItem item, Spawn s)
    {
        item.Text = (s.Monster ? "● " : "○ ") + MapCanvas.Title(s);
        item.SubItems[1].Text = $"{s.X:0.##}, {s.Z:0.##}";
    }

    void RefreshList()
    {
        filling = true;
        list.BeginUpdate();
        list.Items.Clear();
        foreach (Spawn s in rows)
        {
            var item = new ListViewItem(["", ""]);
            ShowRow(item, s);
            list.Items.Add(item);
        }
        if (canvas.Selected >= 0 && canvas.Selected < rows.Count) list.SelectedIndices.Add(canvas.Selected);
        list.EndUpdate();
        filling = false;
    }

    internal bool SaveFile()
    {
        if (ActiveControl is NumericUpDown) ValidateChildren(); // commits a number that is still being typed
        if (SpawnTable.Check(rows, models) is { } bad)
        {
            if (bad.Row >= 0) Pick(bad.Row);
            Say("ยังไม่บันทึก: " + bad.Error, true);
            return false;
        }
        try
        {
            if ((File.Exists(file) ? File.ReadAllText(file) : "") != savedText &&
                (hidden || MessageBox.Show(this, "ไฟล์ถูกแก้จากโปรแกรมอื่นหลังเปิดขึ้นมา\nบันทึกทับเลยไหม (ของเดิมจะถูกสำรองไว้)", "N-Age World Editor",
                    MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)) return false;
            string text = SpawnTable.Format(rows.Concat(otherMaps));
            SpawnTable.Save(file, text);
            savedText = text;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Say("ยังไม่บันทึก: " + e.Message, true);
            return false;
        }
        dirty = false;
        UpdateTitle();
        Say($"บันทึกแล้ว {rows.Count} แถว รวม {rows.Sum(s => s.Count)} ตัว · เซิร์ฟเวอร์ที่เปิดอยู่จะโหลดเองใน 1-2 วินาที");
        return true;
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys key)
    {
        switch (key)
        {
            case Keys.Control | Keys.S: SaveFile(); return true;
            case Keys.Control | Keys.Z when ActiveControl != name: Undo(); return true;
            case Keys.Escape when canvas.Placing: Place(placingMonster); return true;
            case Keys.Delete when canvas.Focused || list.Focused: Delete(); return true;
        }
        return base.ProcessCmdKey(ref msg, key);
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        if (dirty && !hidden)
        {
            DialogResult answer = MessageBox.Show(this, "บันทึกการแก้ไขก่อนปิดไหม", "N-Age World Editor", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            e.Cancel = answer == DialogResult.Cancel || (answer == DialogResult.Yes && !SaveFile());
        }
        base.OnFormClosing(e);
    }
}
