using System.Data;
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace NageGmTool;

internal sealed record ContentFieldSpec(string Name, string Label, long Min, long Max);

internal static class ContentFormData
{
    static readonly HashSet<string> IdentityFields = new(StringComparer.OrdinalIgnoreCase)
    { "id", "ItemID", "itemindex", "nindex", "propid", "model_index", "table_index", "posindex", "aindex", "storeid", "npc_storeid" };

    public static List<ContentFieldSpec> Fields(JsonNode state)
    {
        var row = state["row"] as JsonObject ?? throw new InvalidOperationException("ข้อมูลรายการไม่ครบ กรุณาโหลดใหม่");
        var result = new List<ContentFieldSpec>();
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var field in (state["editableFields"] as JsonArray ?? []))
        {
            string name = field?["name"]?.ToString() ?? "";
            string label = field?["label"]?.ToString() ?? "";
            if (name.Length == 0 || label.Length == 0 || IdentityFields.Contains(name) ||
                !names.Add(name) || !row.ContainsKey(name) || field?["type"]?.ToString() != "integer" ||
                !long.TryParse(field?["min"]?.ToString(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long min) ||
                !long.TryParse(field?["max"]?.ToString(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long max) || min > max)
                throw new InvalidOperationException("ขอบเขตช่องแก้ไขไม่ครบหรือไม่รองรับ กรุณาอัปเดตระบบหลังบ้าน");
            result.Add(new(name, label, min, max));
        }
        return result;
    }

    public static bool SameInteger(string before, string after) =>
        decimal.TryParse(before, NumberStyles.Float, CultureInfo.InvariantCulture, out decimal a) &&
        decimal.TryParse(after, NumberStyles.Float, CultureInfo.InvariantCulture, out decimal b) &&
        decimal.Truncate(a) == a && decimal.Truncate(b) == b && a == b &&
        double.TryParse(before, NumberStyles.Float, CultureInfo.InvariantCulture, out double original) &&
        double.IsFinite(original) && original == Math.Truncate(original);

    public static Dictionary<string, string> Changes(JsonNode state, IReadOnlyDictionary<string, string> proposed)
    {
        var allowed = Fields(state).ToDictionary(x => x.Name, StringComparer.OrdinalIgnoreCase);
        var row = state["row"]!;
        var changes = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var (name, text) in proposed)
        {
            if (!allowed.TryGetValue(name, out var spec)) throw new ArgumentException("รายการนี้มีช่องที่อ่านได้อย่างเดียว");
            string before = row[spec.Name]?.ToString() ?? "";
            if (text.Trim() == before.Trim()) continue;
            if (!long.TryParse(text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long value) || value < spec.Min || value > spec.Max)
                throw new ArgumentException($"{spec.Label} ต้องเป็นจำนวนเต็มระหว่าง {spec.Min:N0} ถึง {spec.Max:N0}");
            string normalized = value.ToString(CultureInfo.InvariantCulture);
            if (!SameInteger(before, normalized)) changes.Add(spec.Name, normalized);
        }
        return changes;
    }

    public static JsonObject Draft(JsonNode state, IReadOnlyDictionary<string, string> proposed)
    {
        var changes = Changes(state, proposed);
        var values = new JsonObject();
        foreach (var (name, value) in changes) values[name] = value;
        return new JsonObject
        {
            ["format"] = "Nage9.ContentDraft.v1", ["kind"] = "offline-template",
            ["resource"] = state["resource"]?.ToString(), ["sourceDefinitionId"] = state["id"]?.ToString(),
            ["table"] = state["table"]?.ToString(), ["createdUtc"] = DateTime.UtcNow.ToString("O", CultureInfo.InvariantCulture),
            ["needsClientValidation"] = true, ["readyToDeploy"] = false, ["newGameIdCreated"] = false,
            ["sourceDefinition"] = state["row"]!.DeepClone(), ["proposedNumericChanges"] = values,
            ["requiredChecks"] = state["resource"]?.ToString() switch
            {
                "spawns" => new JsonArray("ตรวจแผนที่ ชั้น และขอบเขตจุดเกิด", "ตรวจชนิดมอนสเตอร์และจำนวนที่มีอยู่", "ทดสอบการเกิดใหม่และโหลดข้อมูลก่อนใช้งานจริง"),
                "shops" => new JsonArray("ตรวจรหัสร้าน NPC และไอเทมที่มีอยู่", "ตรวจจำนวนและสต็อกของร้าน", "ข้อมูลนี้ไม่ใช่ร้านผู้เล่นออฟไลน์", "ทดสอบการซื้อขายและโหลดข้อมูลก่อนใช้งานจริง"),
                _ => new JsonArray("ตรวจรหัสและชนิดข้อมูลที่เกมรองรับ", "ตรวจภาพ โมเดล และข้อมูลฝั่ง Client", "ทดสอบบนชุดทดสอบก่อนนำเข้าเกม")
            }
        };
    }
}

internal sealed class ContentToolsForm : Form
{
    static readonly string[] ResourceKeys = ["items", "npcs", "spawns", "shops"];
    readonly ApiClient api;
    readonly ComboBox resource = new() { Name = "ContentResource", AccessibleName = "หมวดข้อมูล", DropDownStyle = ComboBoxStyle.DropDownList, Width = 190 };
    readonly TextBox query = Ui.Input();
    readonly DataGridView list = Ui.Grid(), details = Ui.Grid(), history = Ui.Grid();
    readonly TabControl tabs = new() { Dock = DockStyle.Fill, Name = "ContentDetailTabs" };
    readonly TableLayoutPanel fields = new() { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2, Padding = new Padding(10) };
    readonly TextBox reason = Ui.Input();
    readonly CheckBox showEditable = new() { Text = "แสดงเฉพาะช่องที่อนุญาตให้แก้", AutoSize = true, Margin = new Padding(8) };
    readonly CheckBox showOriginal = new() { Text = "แสดงชื่อข้อมูลต้นฉบับ", AutoSize = true, Margin = new Padding(8) };
    readonly Label selected = Ui.Label("เลือกรายการจากผลค้นหา", true), policy = Ui.Label(""), status = Ui.Label("พร้อมค้นหา");
    readonly Label listHint = Ui.Label("ค้นหารหัสหรือชื่อ แล้วดับเบิลคลิกเพื่อเปิด");
    readonly Dictionary<string, TextBox> inputs = new(StringComparer.Ordinal);
    readonly Panel fieldScroll = new() { Dock = DockStyle.Fill, AutoScroll = true, Name = "ContentFieldViewport", AutoScrollMargin = new Size(0, 8), Margin = Padding.Empty };
    readonly FlowLayoutPanel searchBar = new() { Dock = DockStyle.Fill, WrapContents = true, Padding = new Padding(4) };
    readonly TableLayoutPanel editActions = new() { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(8), Margin = Padding.Empty };
    readonly Button search, open, reload, save, export, loadHistory, restore;
    readonly TabPage historyPage = new("ประวัติสำรอง");
    readonly ToolTip tips = new();
    JsonNode? snapshot;
    JsonArray backupRows = [];
    string loadedResource = "", loadedId = "";
    int selectedResource;
    bool busy, changingResource, requiresReload;
    string Resource => ResourceKeys[Math.Clamp(resource.SelectedIndex, 0, ResourceKeys.Length - 1)];
    bool HasSnapshot => snapshot != null;
    bool HasOwnerRole => api.IsOwner;
    bool GameStopped => snapshot?["gameRunning"] is JsonValue value && value.TryGetValue<bool>(out bool running) && !running;
    bool CanWrite => HasSnapshot && HasOwnerRole && GameStopped && Bool(snapshot, "backupAvailable") && !requiresReload && inputs.Count != 0;

    public ContentToolsForm(ApiClient client)
    {
        api = client;
        Ui.Form(this, "ข้อมูลเกม • ไอเทม มอนสเตอร์ จุดเกิด และร้าน NPC", new Size(1190, 780));
        MinimumSize = new Size(1040, 690);
        query.Name = "ContentSearch";query.AccessibleName = "ค้นหารหัสหรือชื่อ";query.Width = 250;query.MaxLength = 60;
        reason.Name = "ContentReason";reason.AccessibleName = "เหตุผลแก้ข้อมูลกลาง";reason.Width = 520;reason.MaxLength = 250;
        list.Name = "ContentList";details.Name = "ContentReadOnlyDetails";history.Name = "ContentBackupList";fields.Name = "ContentEditableFields";
        resource.Items.AddRange(["ฐานข้อมูลไอเทม", "มอนสเตอร์ / NPC", "จุดเกิดมอนสเตอร์", "สินค้าร้าน NPC"]);resource.SelectedIndex = 0;
        search = Ui.Button("ค้นหา", async (_, _) => await Work(Search, "กำลังค้นหารายการ…"), true);
        open = Ui.Button("เปิดรายการ", async (_, _) => await OpenSelected());
        reload = Ui.Button("โหลดค่าล่าสุด", async (_, _) => await Reload());
        save = Ui.Button("ตรวจค่าก่อนบันทึก", async (_, _) => await Save(), true);save.Name = "ContentSave";
        export = Ui.Button("ส่งออกต้นแบบ JSON…", async (_, _) => await ExportDraft());export.Name = "ContentExportDraft";
        loadHistory = Ui.Button("โหลดประวัติ", async (_, _) => await Work(LoadHistory, "กำลังอ่านประวัติสำรอง…"));
        restore = Ui.Button("ตรวจข้อมูลก่อนคืนค่า…", async (_, _) => await Restore(), true);restore.Name = "ContentRestore";

        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(10) };
        layout.ColumnStyles.Add(new(SizeType.Percent, 100));
        layout.RowStyles.Add(new(SizeType.Absolute, 60));layout.RowStyles.Add(new(SizeType.Percent, 100));layout.RowStyles.Add(new(SizeType.Absolute, 40));
        searchBar.Controls.Add(resource);searchBar.Controls.Add(query);searchBar.Controls.Add(search);searchBar.Controls.Add(open);
        layout.Controls.Add(searchBar, 0, 0);
        var split = new SplitContainer { Dock = DockStyle.Fill, Size = new Size(1160, 650), SplitterDistance = 360, Panel1MinSize = 300, Panel2MinSize = 570 };
        var listPanel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2 };
        listPanel.ColumnStyles.Add(new(SizeType.Percent, 100));
        listPanel.RowStyles.Add(new(SizeType.Absolute, 42));listPanel.RowStyles.Add(new(SizeType.Percent, 100));
        listHint.AutoSize = false;listHint.Dock = DockStyle.Fill;listHint.TextAlign = ContentAlignment.MiddleLeft;
        listPanel.Controls.Add(listHint, 0, 0);listPanel.Controls.Add(list, 0, 1);split.Panel1.Controls.Add(listPanel);
        var detailPanel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(8, 0, 0, 0) };
        detailPanel.ColumnStyles.Add(new(SizeType.Percent, 100));
        detailPanel.RowStyles.Add(new(SizeType.Absolute, 48));detailPanel.RowStyles.Add(new(SizeType.Absolute, 76));detailPanel.RowStyles.Add(new(SizeType.Percent, 100));
        selected.MaximumSize = Size.Empty;policy.MaximumSize = Size.Empty;
        policy.Name = "ContentScopePolicy";policy.AccessibleName = "ขอบเขตและสถานะการแก้ข้อมูล";
        selected.AutoSize = false;selected.Dock = DockStyle.Fill;selected.TextAlign = ContentAlignment.MiddleLeft;
        policy.AutoSize = false;policy.Dock = DockStyle.Fill;policy.TextAlign = ContentAlignment.MiddleLeft;
        detailPanel.Controls.Add(selected, 0, 0);detailPanel.Controls.Add(policy, 0, 1);detailPanel.Controls.Add(tabs, 0, 2);
        split.Panel2.Controls.Add(detailPanel);layout.Controls.Add(split, 0, 1);layout.Controls.Add(status, 0, 2);Controls.Add(layout);

        var editPage = new TabPage("ปรับค่าที่อนุญาต") { BackColor = Ui.Canvas };
        var editLayout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2, Margin = Padding.Empty, Padding = Padding.Empty };
        editLayout.ColumnStyles.Add(new(SizeType.Percent, 100));
        editLayout.RowStyles.Add(new(SizeType.Percent, 100));editLayout.RowStyles.Add(new(SizeType.Absolute, 130));
        fieldScroll.Controls.Add(fields);
        fields.ColumnStyles.Add(new(SizeType.Percent, 48));fields.ColumnStyles.Add(new(SizeType.Percent, 52));
        fields.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        editActions.ColumnStyles.Add(new(SizeType.Percent, 100));
        editActions.RowStyles.Add(new(SizeType.Absolute, 24));editActions.RowStyles.Add(new(SizeType.Absolute, 34));editActions.RowStyles.Add(new(SizeType.Percent, 100));
        var reasonLabel = Ui.Label("เหตุผล 5–250 ตัวอักษร");reasonLabel.AutoSize = false;reasonLabel.Dock = DockStyle.Fill;reasonLabel.Margin = Padding.Empty;
        reason.Dock = DockStyle.Fill;reason.Margin = new Padding(0, 2, 0, 4);
        var editorButtons = new FlowLayoutPanel { Dock = DockStyle.Fill, Margin = Padding.Empty, Padding = Padding.Empty, WrapContents = true };
        editorButtons.Controls.Add(save);editorButtons.Controls.Add(reload);editorButtons.Controls.Add(export);
        editActions.Controls.Add(reasonLabel, 0, 0);editActions.Controls.Add(reason, 0, 1);editActions.Controls.Add(editorButtons, 0, 2);
        editLayout.Controls.Add(fieldScroll, 0, 0);editLayout.Controls.Add(editActions, 0, 1);editPage.Controls.Add(editLayout);tabs.TabPages.Add(editPage);
        fieldScroll.SizeChanged += (_, _) => UpdateFieldScroll();fields.SizeChanged += (_, _) => UpdateFieldScroll();
        var fullPage = new TabPage("ข้อมูลทั้งหมด (อ่าน)") { BackColor = Ui.Canvas };
        var filters = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 42 };filters.Controls.Add(showEditable);filters.Controls.Add(showOriginal);
        fullPage.Controls.Add(details);fullPage.Controls.Add(filters);tabs.TabPages.Add(fullPage);
        historyPage.BackColor = Ui.Canvas;
        var historyActions = new FlowLayoutPanel { Dock = DockStyle.Bottom, Height = 110, Padding = new Padding(8) };
        var historyNote = Ui.Label("ประวัติสำรองและการคืนค่าใช้ได้เฉพาะเจ้าของระบบ");historyNote.MaximumSize = new Size(650, 36);
        historyActions.Controls.Add(historyNote);historyActions.SetFlowBreak(historyNote, true);historyActions.Controls.Add(loadHistory);historyActions.Controls.Add(restore);
        historyPage.Controls.Add(history);historyPage.Controls.Add(historyActions);tabs.TabPages.Add(historyPage);

        showEditable.CheckedChanged += (_, _) => FillDetails();showOriginal.CheckedChanged += (_, _) => FillDetails();
        resource.SelectedIndexChanged += async (_, _) => await ChangeResource();
        query.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true;await Work(Search, "กำลังค้นหารายการ…"); } };
        list.CellDoubleClick += async (_, e) => { if (e.RowIndex >= 0) await OpenSelected(); };
        list.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true;await OpenSelected(); } };
        list.SelectionChanged += (_, _) => UpdatePolicy();history.SelectionChanged += (_, _) => UpdatePolicy();
        tabs.Selected += async (_, e) => { if (e.TabPage == historyPage && HasSnapshot && HasOwnerRole) await Work(LoadHistory, "กำลังอ่านประวัติสำรอง…"); };
        FormClosing += (_, e) => { if (busy) { e.Cancel = true;status.Text = "รอให้รายการปัจจุบันเสร็จก่อนปิดหน้าต่าง…";return; } if (Dirty() && !ConfirmDiscard()) e.Cancel = true; };
        Shown += async (_, _) => await Work(Search, "กำลังค้นหารายการ…");
        UpdatePolicy();
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == (Keys.Control | Keys.S)) { if (!busy && CanWrite) _ = Save();return true; }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    // Read-only entry points let the native preview harness await completed GETs.
    internal Task LoadInitialAsync() => Work(Search, "กำลังค้นหารายการ…");
    internal Task LoadDefinitionAsync(string kind, string id)
    {
        int index = Array.IndexOf(ResourceKeys, kind);
        if (index < 0) throw new ArgumentException("หมวดข้อมูลไม่ถูกต้อง");
        changingResource = true;resource.SelectedIndex = index;selectedResource = resource.SelectedIndex;changingResource = false;
        return Work(async () => await ReadDefinition(kind, id), "กำลังอ่านรายละเอียด…");
    }

    async Task Work(Func<Task> action, string progress)
    {
        if (busy || IsDisposed) return;
        busy = true;status.Text = progress;UseWaitCursor = true;UpdatePolicy();
        try { await action(); }
        catch (Exception e)
        {
            if (IsDisposed || Disposing) return;
            // Only an edit-token conflict requires a reload; validation/domain 409s keep the fields editable.
            if (Ui.StaleToken(e)) { requiresReload = true;policy.Text = "ข้อมูลเปลี่ยนแล้ว กรุณาโหลดค่าล่าสุดก่อนบันทึกอีกครั้ง • ค่าที่ยังไม่บันทึกยังส่งออกเป็นต้นแบบได้"; }
            status.Text = "ทำรายการไม่สำเร็จ";Ui.Error(this, e);
            if (e is ApiException { Status: 401 }) Close();
        }
        finally { if (!IsDisposed && !Disposing) { busy = false;UseWaitCursor = false;UpdatePolicy(); } }
    }

    async Task Search()
    {
        JsonNode response;
        string term = query.Text.Trim(), kind = Resource;
        try
        {
            if (kind == "items" && term.Any(c => c is >= '\u0E00' and <= '\u0E7F'))
            {
                // Reuse the existing translated-name resolver and its bounded
                // lookup behavior; do not issue another request per result.
                var translated = await ItemTranslations.Search(api, term);
                var normalized = new JsonArray();
                foreach (var row in translated) normalized.Add(new JsonObject
                {
                    ["id"] = GetText(row, "ItemID"), ["name"] = GetText(row, "ItemName"),
                    ["catag"] = GetText(row, "catag"), ["item_part"] = GetText(row, "item_part")
                });
                response = normalized;
            }
            else response = await api.Send($"/api/admin/content/{kind}?q={Uri.EscapeDataString(term)}");
        }
        catch (ApiException e) when (e.Status == 404) { throw new InvalidOperationException("ระบบหลังบ้านยังไม่รองรับข้อมูลหมวดนี้ กรุณาอัปเดต Server-Setup ให้ตรงกับ GMTool", e); }
        if (IsDisposed || Resource != kind) return;
        var rows = response as JsonArray ?? throw new InvalidOperationException("ข้อมูลผลค้นหาไม่ครบ กรุณาโหลดใหม่");
        var compact = new JsonArray();
        foreach (var row in rows)
        {
            string id = GetText(row, "id"), name = DisplayName(kind, id, GetText(row, "name"));
            string summary = kind switch
            {
                "npcs" => JoinSummary(row, [("level", "ระดับ"), ("hp", "HP")]),
                "spawns" => JoinSummary(row, [("city", "เมือง"), ("map", "แผนที่"), ("layer", "ชั้น")]),
                "shops" => JoinSummary(row, [("storeid", "ร้าน"), ("itemid", "ไอเทม"), ("maxstored", "สต็อกสูงสุด"), ("stored", "คงเหลือ")]),
                _ => JoinSummary(row, [("durability", "ความทนทาน"), ("maxcount", "ต่อกอง"), ("catag", "หมวด"), ("item_part", "ส่วนสวมใส่")])
            };
            compact.Add(new JsonObject { ["รหัส"] = id, ["ชื่อ"] = name, ["รายละเอียด"] = summary });
        }
        Ui.Bind(list, compact);FillGridWidths(list, ("รหัส", 65), ("ชื่อ", 170), ("รายละเอียด", 125));
        status.Text = $"แสดง {rows.Count:N0} รายการ • " + SearchHint(kind);
    }

    async Task ChangeResource()
    {
        if (changingResource) return;
        if (Dirty() && !ConfirmDiscard()) { changingResource = true;resource.SelectedIndex = selectedResource;changingResource = false;return; }
        selectedResource = resource.SelectedIndex;query.Clear();ClearSelection();
        await Work(Search, "กำลังค้นหารายการ…");
    }

    async Task OpenSelected()
    {
        string? id = Ui.Selected(list, "รหัส");
        if (id == null || busy || Dirty() && !ConfirmDiscard()) return;
        await Work(async () => await ReadDefinition(Resource, id), "กำลังอ่านรายละเอียด…");
    }

    async Task Reload()
    {
        if (loadedId.Length == 0 || busy || Dirty() && !ConfirmDiscard()) return;
        await Work(async () => await ReadDefinition(loadedResource, loadedId), "กำลังโหลดค่าล่าสุด…");
    }

    async Task ReadDefinition(string kind, string id, bool clearHistory = true)
    {
        var data = await api.Send($"/api/admin/content/{kind}/{Uri.EscapeDataString(id)}");
        if (IsDisposed || Disposing) return;
        if (GetText(data, "resource") != kind || GetText(data, "id") != id || data["row"] is not JsonObject || GetText(data, "editToken").Length == 0)
            throw new InvalidOperationException("ข้อมูลรายการไม่ตรงกับที่เลือก กรุณาโหลดใหม่");
        _ = ContentFormData.Fields(data);
        snapshot = data;loadedResource = kind;loadedId = id;requiresReload = false;reason.Clear();
        if (clearHistory) { backupRows = [];Ui.Bind(history, []); }
        FillFields();FillDetails();
        string rawName = kind switch
        {
            "items" => GetText(data["row"], "ItemName"),
            "npcs" => GetText(data["row"], "e_name"),
            "spawns" => "จุดเกิดแผนที่ " + GetText(data["row"], "map") + " • ชั้น " + GetText(data["row"], "layer"),
            "shops" => "ร้าน NPC " + GetText(data["row"], "storeid") + " • ไอเทม " + GetText(data["row"], "itemid"),
            _ => GetText(data, "name")
        };
        if (rawName.Length == 0 && kind == "npcs") rawName = GetText(data["row"], "k_name");
        selected.Text = DisplayName(kind, id, rawName) + "  /  รหัส " + id;
        UpdatePolicy();status.Text = "โหลดรายละเอียดล่าสุดแล้ว";
    }

    void FillFields()
    {
        fields.SuspendLayout();
        foreach (Control control in fields.Controls.Cast<Control>().ToArray()) control.Dispose();
        fields.Controls.Clear();fields.RowStyles.Clear();fields.RowCount = 0;inputs.Clear();
        if (snapshot != null)
        {
            foreach (var spec in ContentFormData.Fields(snapshot))
            {
                var input = Ui.Input(GetText(snapshot["row"], spec.Name));input.Width = 215;input.MaxLength = 22;
                input.Name = "ContentField_" + spec.Name;input.AccessibleName = spec.Label;
                input.Enter += (_, _) => fieldScroll.ScrollControlIntoView(input);
                tips.SetToolTip(input, $"จำนวนเต็ม {spec.Min:N0} ถึง {spec.Max:N0}");
                var label = Ui.Label($"{spec.Label}\n{spec.Min:N0} – {spec.Max:N0}");
                int row = fields.RowCount++;fields.Controls.Add(label, 0, row);fields.Controls.Add(input, 1, row);inputs.Add(spec.Name, input);
            }
        }
        if (inputs.Count == 0) { fields.RowCount = 1;fields.Controls.Add(Ui.Label(snapshot == null ? "เปิดรายการเพื่อดูข้อมูล" : "รายการนี้ยังไม่มีช่องที่อนุญาตให้แก้"), 0, 0); }
        fields.ResumeLayout();
        UpdateFieldScroll();
    }

    void UpdateFieldScroll()
    {
        if (IsDisposed || fieldScroll.IsDisposed || fields.IsDisposed) return;
        var needed = new Size(0, fields.PreferredSize.Height + 8);
        if (fieldScroll.AutoScrollMinSize != needed) fieldScroll.AutoScrollMinSize = needed;
    }

    void FillDetails()
    {
        if (snapshot?["row"] is not JsonObject row) { Ui.Bind(details, []);return; }
        var editable = ContentFormData.Fields(snapshot).ToDictionary(x => x.Name, StringComparer.OrdinalIgnoreCase);
        var rows = new JsonArray();int number = 0;
        foreach (var field in row)
        {
            number++;
            bool allowed = editable.TryGetValue(field.Key, out var spec);
            if (showEditable.Checked && !allowed) continue;
            string label = spec?.Label ?? FieldLabel(field.Key, number);
            if (showOriginal.Checked) label += " (" + field.Key + ")";
            rows.Add(new JsonObject { ["ข้อมูล"] = label, ["ค่า"] = field.Value?.ToString() ?? "ว่าง", ["การแก้ไข"] = allowed ? "เจ้าของระบบเท่านั้น" : "อ่านอย่างเดียว" });
        }
        Ui.Bind(details, rows);FillGridWidths(details, ("ข้อมูล", 220), ("ค่า", 310), ("การแก้ไข", 145));
    }

    Dictionary<string, string> Proposed() => inputs.ToDictionary(x => x.Key, x => x.Value.Text, StringComparer.Ordinal);
    bool Dirty() => snapshot != null && inputs.Any(pair => pair.Value.Text.Trim() != GetText(snapshot["row"], pair.Key).Trim() &&
                                                         !ContentFormData.SameInteger(GetText(snapshot["row"], pair.Key), pair.Value.Text.Trim()));
    bool ConfirmDiscard() => MessageBox.Show(this, "ทิ้งค่าที่ยังไม่บันทึกและดำเนินการต่อ?", "ข้อมูลยังไม่บันทึก", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes;

    async Task Save() => await Work(async () =>
    {
        if (!CanWrite || snapshot == null) throw new InvalidOperationException("แก้ไขได้เฉพาะเจ้าของระบบ และต้องหยุดโปรแกรมเกมก่อนบันทึก");
        string why = reason.Text.Trim();
        if (why.Length < 5 || why.Length > 250) throw new ArgumentException("ระบุเหตุผล 5–250 ตัวอักษร");
        var changes = ContentFormData.Changes(snapshot, Proposed());
        if (changes.Count == 0) throw new ArgumentException("ยังไม่มีค่าเปลี่ยนแปลง");
        var labels = ContentFormData.Fields(snapshot).ToDictionary(x => x.Name, x => x.Label);
        if (!Ui.Review(this, "ตรวจการแก้ข้อมูลกลาง รหัส " + loadedId,
            changes.Select(pair => (labels[pair.Key], GetText(snapshot["row"], pair.Key), pair.Value)), why)) return;
        await api.Send($"/api/admin/content/{loadedResource}/{Uri.EscapeDataString(loadedId)}", "PATCH",
            new { editToken = GetText(snapshot, "editToken"), values = changes, reason = why });
        await RefreshAfterWrite("บันทึกค่าและเก็บข้อมูลสำรองก่อนแก้แล้ว");
    }, "กำลังตรวจและบันทึกค่า…");

    async Task RefreshAfterWrite(string message)
    {
        requiresReload = true;reason.Clear();UpdatePolicy();
        try { await ReadDefinition(loadedResource, loadedId);if (!IsDisposed) MessageBox.Show(this, message, "บันทึกสำเร็จ", MessageBoxButtons.OK, MessageBoxIcon.Information); }
        catch (Exception e)
        {
            requiresReload = true;
            if (!IsDisposed) { policy.Text = "บันทึกสำเร็จแล้ว แต่ยังโหลดค่าล่าสุดไม่ได้ กรุณากดโหลดค่าล่าสุดก่อนแก้อีกครั้ง";status.Text = "บันทึกแล้ว • รอโหลดข้อมูลล่าสุด";MessageBox.Show(this, policy.Text + "\n\n" + e.Message, "บันทึกสำเร็จ", MessageBoxButtons.OK, MessageBoxIcon.Information); }
        }
    }

    async Task ExportDraft() => await Work(async () =>
    {
        if (snapshot == null) return;
        var draft = ContentFormData.Draft(snapshot, Proposed());
        using var dialog = new SaveFileDialog { Title = "ส่งออกต้นแบบสำหรับตรวจต่อ", Filter = "ไฟล์ต้นแบบ JSON (*.json)|*.json", DefaultExt = "json", AddExtension = true,
            FileName = $"{loadedResource}-{loadedId}-draft.json", OverwritePrompt = true, RestoreDirectory = true };
        if (dialog.ShowDialog(this) != DialogResult.OK) return;
        await File.WriteAllTextAsync(dialog.FileName, draft.ToJsonString(new JsonSerializerOptions { WriteIndented = true }), new UTF8Encoding(false));
        if (!IsDisposed)
        {
            status.Text = "ส่งออกต้นแบบแล้ว • ยังไม่มีการเพิ่มรหัสหรือข้อมูลลงเกม";
            string note = loadedResource switch
            {
                "spawns" => "ต้องตรวจแผนที่ ชั้น ขอบเขต และจำนวนเกิดบนชุดทดสอบก่อนนำไปใช้\nไฟล์นี้ยังไม่ได้เปลี่ยนจุดเกิดในเกม",
                "shops" => "ต้องตรวจรหัสร้าน NPC ไอเทม และสต็อกบนชุดทดสอบก่อนนำไปใช้\nไฟล์นี้ไม่ใช่ระบบร้านผู้เล่นออฟไลน์ และยังไม่ได้เปลี่ยนร้านในเกม",
                _ => "ต้องตรวจรหัส ภาพ โมเดล และข้อมูล Client ก่อนนำไปใช้\nยังไม่ได้เพิ่มไอเทมหรือมอนสเตอร์ใหม่ในเกม"
            };
            MessageBox.Show(this, "ส่งออกต้นแบบแล้ว " + note, "ส่งออกต้นแบบ", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
    }, "กำลังเตรียมต้นแบบออฟไลน์…");

    async Task LoadHistory()
    {
        if (!HasOwnerRole || snapshot == null || !Bool(snapshot, "backupAvailable")) return;
        var response = await api.Send($"/api/admin/content/backups?resource={loadedResource}&id={Uri.EscapeDataString(loadedId)}");
        if (IsDisposed) return;
        backupRows = response as JsonArray ?? throw new InvalidOperationException("ข้อมูลประวัติไม่ครบ กรุณาโหลดใหม่");
        var compact = new JsonArray();
        foreach (var row in backupRows) compact.Add(new JsonObject { ["รหัสสำรอง"] = GetText(row, "BackupId"), ["เวลา (UTC)"] = GetText(row, "CreatedUtc"), ["ผู้ดำเนินการ"] = GetText(row, "Actor"), ["เหตุผล"] = GetText(row, "Reason") });
        Ui.Bind(history, compact);FillGridWidths(history, ("รหัสสำรอง", 200), ("เวลา (UTC)", 160), ("ผู้ดำเนินการ", 120), ("เหตุผล", 240));
        status.Text = $"ประวัติสำรอง {backupRows.Count:N0} รายการ";
    }

    async Task Restore()
    {
        string? backupId = Ui.Selected(history, "รหัสสำรอง");
        if (busy || !HasOwnerRole || snapshot == null || backupId == null || Dirty() && !ConfirmDiscard()) return;
        await Work(async () =>
        {
            // Refresh the definition and token but keep the history grid, so cancelling the
            // confirmation leaves the selected backup list intact.
            await ReadDefinition(loadedResource, loadedId, clearHistory: false);
            if (IsDisposed || Disposing) return;
            if (!GameStopped || !HasOwnerRole || snapshot == null || !Bool(snapshot, "backupAvailable"))
                throw new InvalidOperationException("ยังไม่พร้อมคืนค่า ต้องเป็นเจ้าของระบบ หยุดเกม และมีระบบสำรองพร้อมใช้งาน");
            var backup = await api.Send("/api/admin/content/backups/" + Uri.EscapeDataString(backupId));
            if (GetText(backup, "resource") != loadedResource || GetText(backup, "id") != loadedId || backup["rowBefore"] is not JsonObject target)
                throw new InvalidOperationException("ข้อมูลสำรองไม่ตรงกับรายการนี้ กรุณาโหลดประวัติใหม่");
            if (backup["changedFields"] is not JsonArray changedFields || changedFields.Count == 0)
                throw new InvalidOperationException("ข้อมูลสำรองยังไม่มีรายการช่องที่จะคืนค่า กรุณาอัปเดตระบบหลังบ้าน");
            var changedNames = changedFields.Select(x => x?.ToString() ?? "").ToHashSet(StringComparer.OrdinalIgnoreCase);
            var changes = new List<(string field, string before, string after)>();
            var allowed = ContentFormData.Fields(snapshot);
            if (changedNames.Any(name => !allowed.Any(spec => spec.Name.Equals(name, StringComparison.OrdinalIgnoreCase))))
                throw new InvalidOperationException("ข้อมูลสำรองมีช่องที่ไม่อนุญาตให้คืนค่าในรุ่นนี้");
            foreach (var spec in allowed.Where(spec => changedNames.Contains(spec.Name)))
            {
                if (!target.ContainsKey(spec.Name)) throw new InvalidOperationException("ข้อมูลสำรองไม่ครบ จึงยังคืนค่ารายการนี้ไม่ได้");
                string before = GetText(snapshot["row"], spec.Name), after = GetText(target, spec.Name);
                // Restore can recover legacy fractional/out-of-range values exactly.
                // Show raw snapshot scalars; new-edit integer limits do not apply.
                if (before != after) changes.Add((spec.Label, before, after));
            }
            if (changes.Count == 0) throw new InvalidOperationException("ค่าปัจจุบันตรงกับข้อมูลก่อนรายการสำรองนี้แล้ว");
            if (!Ui.Reason(this, "เหตุผลคืนค่า รหัส " + loadedId, out string why) ||
                !Ui.Review(this, "ตรวจค่าก่อนคืนข้อมูลกลาง รหัส " + loadedId, changes, why)) return;
            await api.Send("/api/admin/content/restore", "POST", new { backupId, editToken = GetText(snapshot, "editToken"), reason = why });
            await RefreshAfterWrite("คืนค่าและสำรองข้อมูลก่อนคืนแล้ว");
        }, "กำลังตรวจข้อมูลก่อนคืนค่า…");
    }

    void ClearSelection()
    {
        snapshot = null;loadedId = loadedResource = "";requiresReload = false;reason.Clear();backupRows = [];
        selected.Text = "เลือกรายการจากผลค้นหา";Ui.Bind(history, []);FillFields();FillDetails();UpdatePolicy();
    }

    void UpdatePolicy()
    {
        if (IsDisposed) return;
        listHint.Text = Resource switch
        {
            "spawns" => "เลือกจุดเกิดที่มีอยู่ แล้วดับเบิลคลิกเพื่อเปิด",
            "shops" => "สินค้าร้าน NPC ที่มีอยู่ • ไม่ใช่ร้านผู้เล่นออฟไลน์",
            _ => "ค้นหารหัสหรือชื่อ แล้วดับเบิลคลิกเพื่อเปิด"
        };
        query.PlaceholderText = Resource switch
        {
            "spawns" => "รหัสจุดเกิดที่มีอยู่",
            "shops" => "รหัสรายการหรือรหัสร้าน NPC",
            "npcs" => "ชื่อหรือรหัสมอนสเตอร์ / NPC",
            _ => "ชื่อไทยหรือรหัสไอเทม"
        };
        searchBar.Enabled = !busy;list.Enabled = !busy;tabs.Enabled = !busy;
        open.Enabled = !busy && list.SelectedRows.Count == 1;reload.Enabled = !busy && loadedId.Length != 0;
        save.Enabled = !busy && CanWrite;reason.ReadOnly = !CanWrite;
        export.Enabled = !busy && HasSnapshot;loadHistory.Enabled = !busy && HasSnapshot && HasOwnerRole && Bool(snapshot, "backupAvailable");
        restore.Enabled = !busy && HasSnapshot && HasOwnerRole && GameStopped && !requiresReload && history.SelectedRows.Count == 1 && Bool(snapshot, "backupAvailable");
        foreach (var input in inputs.Values) input.ReadOnly = !CanWrite;
        if (!HasSnapshot) policy.Text = ResourcePurpose(Resource);
        else if (requiresReload) policy.Text = "ต้องโหลดค่าล่าสุดก่อนบันทึกอีกครั้ง • ค่าที่ยังไม่บันทึกส่งออกเป็นต้นแบบได้";
        else if (!HasOwnerRole) policy.Text = "บัญชีนี้อ่านข้อมูลและส่งออกต้นแบบได้ • การบันทึกและคืนค่าใช้ได้เฉพาะเจ้าของระบบ";
        else if (!Bool(snapshot, "backupAvailable")) policy.Text = "ระบบสำรองยังไม่พร้อม จึงอ่านได้อย่างเดียว • อัปเดตตารางเครื่องมือใน GMToolConfig และสิทธิ์ SQL ตามคู่มือ";
        else if (!GameStopped) policy.Text = "Server กำลังทำงานหรือยังตรวจสถานะไม่ได้ จึงอ่านได้อย่างเดียว • หยุดโปรแกรม Server แล้วกดโหลดค่าล่าสุด";
        else policy.Text = ResourcePurpose(loadedResource) + " • บันทึกพร้อมสำรองและเก็บประวัติ แล้วเปิดโปรแกรม Server ใหม่เพื่อโหลดค่า";
    }

    static string GetText(JsonNode? node, string name)
    {
        if (node is not JsonObject obj) return "";
        return obj.FirstOrDefault(pair => pair.Key.Equals(name, StringComparison.OrdinalIgnoreCase)).Value?.ToString() ?? "";
    }
    static bool Bool(JsonNode? node, string name) => bool.TryParse(GetText(node, name), out bool result) && result;
    static string DisplayName(string kind, string id, string raw)
    {
        string name = kind is "items" or "shops" ? ThaiDisplay.ItemName(raw) : raw;
        string fallback = kind switch
        {
            "items" => "ไอเทมรหัส ", "npcs" => "มอนสเตอร์ / NPC รหัส ",
            "spawns" => "จุดเกิดรหัส ", "shops" => "สินค้าร้าน NPC รายการ ", _ => "รายการ "
        };
        return name.Length == 0 || name.Any(char.IsControl) || ThaiDisplay.HasChinese(name) ? fallback + id : name;
    }
    static string SearchHint(string kind) => kind switch
    {
        "spawns" => "ค้นหารหัสจุดเกิดที่มีอยู่ แล้วเปิดเพื่อตรวจแผนที่และจำนวน",
        "shops" => "ระบุรหัสรายการหรือรหัสร้าน NPC ให้เจาะจง",
        _ => "ระบุรหัสหรือชื่อให้เจาะจงเพื่อค้นหา"
    };
    static string ResourcePurpose(string kind) => kind switch
    {
        "spawns" => "ปรับจำนวนมอนสเตอร์ตามจุดเกิดที่มีอยู่ • แผนที่ ตำแหน่ง และรหัสมอนสเตอร์อ่านได้อย่างเดียว",
        "shops" => "ปรับสต็อกสูงสุดของสินค้าร้าน NPC ที่มีอยู่ • ไม่ใช่แผงขายของผู้เล่นออฟไลน์",
        _ => "ดูรายละเอียดและปรับค่าที่อนุญาตของต้นแบบที่มีอยู่ หรือส่งออกต้นแบบสำหรับตรวจต่อ"
    };
    static string JoinSummary(JsonNode? row, IEnumerable<(string key, string label)> keys) =>
        string.Join(" • ", keys.Where(pair => GetText(row, pair.key).Length != 0).Select(pair => pair.label + " " + GetText(row, pair.key)));
    static void FillGridWidths(DataGridView grid, params (string name, int weight)[] columns)
    {
        grid.AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.Fill;
        foreach (var (name, weight) in columns) if (grid.Columns[name] is { } column) { column.FillWeight = weight;column.MinimumWidth = name == "รหัส" ? 60 : 80; }
    }
    static string FieldLabel(string name, int ordinal)
    {
        string translated = ThaiDisplay.Header(name);
        if (translated != name) return translated;
        if (name.StartsWith("npc_id", StringComparison.OrdinalIgnoreCase) && int.TryParse(name[6..], out int npcSlot)) return "รหัสมอนสเตอร์ช่อง " + npcSlot;
        if (name.StartsWith("npc_n", StringComparison.OrdinalIgnoreCase) && int.TryParse(name[5..], out int countSlot)) return "จำนวนมอนสเตอร์ช่อง " + countSlot;
        return name.ToLowerInvariant() switch
        {
            "nindex" => "รหัสรายการมอนสเตอร์", "propid" => "รหัสชนิดมอนสเตอร์", "k_name" => "ชื่อเดิม", "e_name" => "ชื่อภาษาอังกฤษ",
            "new_file_name" => "ชื่อไฟล์ภาพ / โมเดล", "put_on" => "การสวมใส่", "item_sheet" => "ชุดภาพไอเทม", "inven_x" => "ช่องภาพแนวนอน", "inven_y" => "ช่องภาพแนวตั้ง",
            "level" => "ระดับ", "ap" => "พลังโจมตี", "dp" => "พลังป้องกัน", "hp" => "HP", "exp" => "EXP", "str" => "ความแข็งแรง", "dex" => "ความคล่องตัว",
            "esp" => "พลังจิต", "spt" => "จิตวิญญาณ", "int" => "ความฉลาด", "attribute" => "คุณลักษณะ", "npc_skill" => "ชุดสกิลมอนสเตอร์",
            "model_index" => "รหัสโมเดล", "table_index" => "รหัสตารางโมเดล", "char_obj" => "รหัสรูปร่างเมื่อสวมใส่", "char_tex" => "รหัสลายเมื่อสวมใส่",
            "maxcount" => "จำนวนสูงสุดต่อกอง", "itemindex" => "รหัสรายการไอเทม", "buy_price" => "ราคาซื้อ", "sell_price" => "ราคาขาย", "defence" => "พลังป้องกัน",
            "posindex" => "รหัสจุดเกิด", "aindex" => "รหัสรายการสินค้าร้าน", "storeid" => "รหัสร้าน NPC", "npc_storeid" => "รหัสร้านของจุดเกิด",
            "city" => "เมือง", "map" => "แผนที่", "bd_id" => "รหัสอาคาร", "layer" => "ชั้น", "dir" => "ทิศหัน",
            "cx" => "ตำแหน่งกึ่งกลาง X", "cz" => "ตำแหน่งกึ่งกลาง Z", "minx" => "ขอบเขต X ต่ำสุด", "minz" => "ขอบเขต Z ต่ำสุด", "maxx" => "ขอบเขต X สูงสุด", "maxz" => "ขอบเขต Z สูงสุด",
            "maxstored" => "สต็อกสูงสุด", "stored" => "สต็อกคงเหลือ", "sold" => "จำนวนขายแล้ว", "restored" => "จำนวนเติมกลับ", "keep" => "สต็อกสำรอง",
            "sold_cnt" => "จำนวนขายสะสม", "sold_money" => "ยอดเงินขายสะสม", "ownerid" => "รหัสเจ้าของร้าน",
            _ => "ข้อมูลเพิ่มเติม ลำดับ " + ordinal
        };
    }
    protected override void Dispose(bool disposing) { if (disposing) tips.Dispose();base.Dispose(disposing); }
}
