using System.Drawing.Drawing2D;
using System.Drawing.Text;
using System.Runtime.InteropServices;

namespace Nage9Launcher;

internal sealed class SettingsForm : Form
{
    private static readonly Color ChassisDark = Color.FromArgb(14, 30, 34);
    private static readonly Color InsetBg = Color.FromArgb(8, 18, 21);
    private static readonly Color ChromeLight = Color.FromArgb(142, 206, 214);
    private static readonly Color ChromeMid = Color.FromArgb(58, 114, 124);
    private static readonly Color ChromeDark = Color.FromArgb(10, 22, 25);
    private static readonly Color TextBright = Color.FromArgb(236, 248, 250);
    private static readonly Color TextCyan = Color.FromArgb(156, 224, 232);
    private static readonly Color TextMuted = Color.FromArgb(132, 174, 182);

    private const int WmNclButtonDown = 0xA1;
    private const int HtCaption = 0x2;

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

    private readonly string _baseDir;
    private readonly Label _lblTitle;
    private readonly Panel _displayPanel;
    private readonly Label _lblLang;
    private readonly ComboBox _cmbLanguage;
    private readonly Label _lblRes;
    private readonly ComboBox _cmbResolution;
    private readonly Label _lblMode;
    private readonly ComboBox _cmbWindowMode;
    private readonly Panel _audioPanel;
    private readonly CheckBox _chkSound;
    private readonly CheckBox _chkMusic;
    private readonly CheckBox _chkVsync;
    private readonly Label _lblNote;
    private readonly SettingsBevelButton _btnSave;
    private readonly SettingsBevelButton _btnDefaults;
    private readonly SettingsBevelButton _btnCancel;
    private bool _loadingSettings;

    private static readonly (string Code, string Label)[] LanguageOptions =
    [
        ("th", "ไทย (Thai)"),
        ("en", "English"),
        ("zh", "简体中文 (Chinese)")
    ];

    private static readonly int[] DisplayModeValues =
    [
        GameSettings.ModeWindowed,
        GameSettings.ModeBorderless,
        GameSettings.ModeFullscreen
    ];

    public SettingsForm(string baseDir)
    {
        _baseDir = baseDir;

        Text = "ตั้งค่าเกม (NDSettings)";
        ClientSize = new Size(440, 408);
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterParent;
        ShowInTaskbar = false;
        BackColor = ChassisDark;
        ForeColor = TextBright;
        Font = new Font("Tahoma", 8.5f, FontStyle.Regular);
        DoubleBuffered = true;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint, true);

        // Title bar
        var titleBar = new Panel
        {
            Location = new Point(2, 2),
            Size = new Size(436, 32),
            BackColor = Color.Transparent
        };
        titleBar.Paint += PaintTitleBar;
        titleBar.MouseDown += DragWindow_MouseDown;

        _lblTitle = new Label
        {
            Text = "ตั้งค่าเกม  ::  NDSettings (N-Station)",
            Location = new Point(12, 8),
            Size = new Size(360, 18),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            ForeColor = TextBright,
            BackColor = Color.Transparent
        };
        _lblTitle.MouseDown += DragWindow_MouseDown;
        titleBar.Controls.Add(_lblTitle);

        var btnCloseX = new SettingsBevelButton
        {
            Text = "X",
            Location = new Point(404, 5),
            Size = new Size(24, 21),
            IsDanger = true,
            Font = new Font("Tahoma", 8f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        btnCloseX.Click += (_, _) =>
        {
            DialogResult = DialogResult.Cancel;
            Close();
        };
        titleBar.Controls.Add(btnCloseX);
        Controls.Add(titleBar);

        // Display & language settings panel
        _displayPanel = new Panel
        {
            Location = new Point(14, 44),
            Size = new Size(412, 152),
            BackColor = InsetBg
        };
        _displayPanel.Paint += (_, e) => PaintInsetSection(
            e.Graphics,
            _displayPanel.ClientRectangle,
            LauncherI18n.Tr(SelectedLanguageCode(), "การแสดงผลและภาษา (DISPLAY & LANGUAGE)", "DISPLAY & LANGUAGE", "显示与语言 (DISPLAY & LANGUAGE)"));

        _lblLang = new Label
        {
            Text = "ภาษา (Language):",
            Location = new Point(14, 34),
            Size = new Size(140, 20),
            ForeColor = TextCyan,
            BackColor = Color.Transparent
        };
        _displayPanel.Controls.Add(_lblLang);

        _cmbLanguage = new ComboBox
        {
            Location = new Point(160, 31),
            Size = new Size(234, 24),
            DropDownStyle = ComboBoxStyle.DropDownList,
            FlatStyle = FlatStyle.Flat,
            BackColor = Color.FromArgb(14, 30, 35),
            ForeColor = TextBright,
            Font = new Font("Tahoma", 8.75f, FontStyle.Regular)
        };
        foreach (var item in LanguageOptions)
        {
            _cmbLanguage.Items.Add(item.Label);
        }
        _cmbLanguage.SelectedIndexChanged += (_, _) =>
        {
            if (!_loadingSettings) ApplyLanguageStrings();
        };
        _displayPanel.Controls.Add(_cmbLanguage);

        _lblRes = new Label
        {
            Text = "ความละเอียดหน้าจอ:",
            Location = new Point(14, 72),
            Size = new Size(140, 20),
            ForeColor = TextCyan,
            BackColor = Color.Transparent
        };
        _displayPanel.Controls.Add(_lblRes);

        _cmbResolution = new ComboBox
        {
            Location = new Point(160, 69),
            Size = new Size(234, 24),
            DropDownStyle = ComboBoxStyle.DropDownList,
            FlatStyle = FlatStyle.Flat,
            BackColor = Color.FromArgb(14, 30, 35),
            ForeColor = TextBright,
            Font = new Font("Tahoma", 8.75f, FontStyle.Regular)
        };
        foreach (var res in GameSettingsIni.AllowedResolutions)
        {
            _cmbResolution.Items.Add(res);
        }
        _displayPanel.Controls.Add(_cmbResolution);

        _lblMode = new Label
        {
            Text = "โหมดแสดงผล:",
            Location = new Point(14, 110),
            Size = new Size(140, 20),
            ForeColor = TextCyan,
            BackColor = Color.Transparent
        };
        _displayPanel.Controls.Add(_lblMode);

        _cmbWindowMode = new ComboBox
        {
            Location = new Point(160, 107),
            Size = new Size(234, 24),
            DropDownStyle = ComboBoxStyle.DropDownList,
            FlatStyle = FlatStyle.Flat,
            BackColor = Color.FromArgb(14, 30, 35),
            ForeColor = TextBright,
            Font = new Font("Tahoma", 8.75f, FontStyle.Regular)
        };
        foreach (var modeVal in DisplayModeValues)
        {
            _cmbWindowMode.Items.Add(LauncherI18n.DisplayModeLabel("th", modeVal));
        }
        _cmbWindowMode.SelectedIndexChanged += (_, _) => UpdateModeUiHint();
        _displayPanel.Controls.Add(_cmbWindowMode);

        Controls.Add(_displayPanel);

        // Audio & graphics panel
        _audioPanel = new Panel
        {
            Location = new Point(14, 206),
            Size = new Size(412, 120),
            BackColor = InsetBg
        };
        _audioPanel.Paint += (_, e) => PaintInsetSection(
            e.Graphics,
            _audioPanel.ClientRectangle,
            LauncherI18n.Tr(SelectedLanguageCode(), "เสียงและกราฟิก (AUDIO & GRAPHICS)", "AUDIO & GRAPHICS", "音频与图像 (AUDIO & GRAPHICS)"));

        _chkSound = CreateStyledCheckBox("เปิดเสียงเอฟเฟกต์ในเกม (Sound FX)", new Point(16, 30));
        _chkMusic = CreateStyledCheckBox("เปิดเพลงพื้นหลัง (BGM)", new Point(16, 58));
        _chkVsync = CreateStyledCheckBox("เปิด VSync (ล็อกเฟรมตามจอ — วิ่งลื่น ไม่กระตุก)", new Point(16, 86));

        _audioPanel.Controls.Add(_chkSound);
        _audioPanel.Controls.Add(_chkMusic);
        _audioPanel.Controls.Add(_chkVsync);
        Controls.Add(_audioPanel);

        _lblNote = new Label
        {
            Text = "บันทึกการตั้งค่าลงในไฟล์ nage.ini ภายในโฟลเดอร์เกม",
            Location = new Point(16, 332),
            Size = new Size(408, 18),
            ForeColor = TextMuted,
            BackColor = Color.Transparent,
            Font = new Font("Tahoma", 8f, FontStyle.Regular)
        };
        Controls.Add(_lblNote);

        // Action buttons
        _btnSave = new SettingsBevelButton
        {
            Text = "บันทึกการตั้งค่า",
            Location = new Point(14, 358),
            Size = new Size(168, 34),
            IsPrimary = true,
            Font = new Font("Tahoma", 8.75f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        _btnSave.Click += (_, _) => SaveAndClose();
        Controls.Add(_btnSave);

        _btnDefaults = new SettingsBevelButton
        {
            Text = "คืนค่าเริ่มต้น",
            Location = new Point(190, 358),
            Size = new Size(116, 34),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        _btnDefaults.Click += (_, _) => ApplySettingsToControls(new GameSettings());
        Controls.Add(_btnDefaults);

        _btnCancel = new SettingsBevelButton
        {
            Text = "ยกเลิก",
            Location = new Point(314, 358),
            Size = new Size(112, 34),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        _btnCancel.Click += (_, _) =>
        {
            DialogResult = DialogResult.Cancel;
            Close();
        };
        Controls.Add(_btnCancel);

        // Hidden/invisible standard button hookup for Esc cancel
        KeyPreview = true;
        KeyDown += (_, e) =>
        {
            if (e.KeyCode == Keys.Escape)
            {
                DialogResult = DialogResult.Cancel;
                Close();
            }
            else if (e.KeyCode == Keys.Enter)
            {
                SaveAndClose();
            }
        };

        LoadCurrentSettings();
    }

    private void LoadCurrentSettings()
    {
        try
        {
            var settings = GameSettingsIni.Load(_baseDir);
            ApplySettingsToControls(settings);
        }
        catch (Exception ex)
        {
            ApplySettingsToControls(new GameSettings());
            MessageBox.Show(
                this,
                $"ไม่สามารถอ่านไฟล์ตั้งค่าเกมได้:\n{ex.Message}",
                "ตั้งค่าเกม",
                MessageBoxButtons.OK,
                MessageBoxIcon.Warning);
        }
    }

    private string SelectedLanguageCode()
    {
        var idx = _cmbLanguage.SelectedIndex;
        return idx >= 0 && idx < LanguageOptions.Length ? LanguageOptions[idx].Code : GameSettings.DefaultLanguage;
    }

    private void ApplyLanguageStrings()
    {
        var lang = SelectedLanguageCode();
        Text = LauncherI18n.Tr(lang, "ตั้งค่าเกม (NDSettings)", "Game Settings (NDSettings)", "游戏设置 (NDSettings)");
        _lblTitle.Text = LauncherI18n.Tr(lang, "ตั้งค่าเกม  ::  NDSettings (N-Station)", "GAME SETTINGS  ::  NDSettings (N-Station)", "游戏设置  ::  NDSettings (N-Station)");
        _lblLang.Text = LauncherI18n.Tr(lang, "ภาษา (Language):", "Language:", "游戏语言 (Language):");
        _lblRes.Text = LauncherI18n.Tr(lang, "ความละเอียดหน้าจอ:", "Resolution:", "分辨率:");
        _lblMode.Text = LauncherI18n.Tr(lang, "โหมดแสดงผล:", "Display Mode:", "显示模式:");
        _chkSound.Text = LauncherI18n.Tr(lang, "เปิดเสียงเอฟเฟกต์ในเกม (Sound FX)", "Enable Sound FX", "开启游戏音效 (Sound FX)");
        _chkMusic.Text = LauncherI18n.Tr(lang, "เปิดเพลงพื้นหลัง (BGM)", "Enable Music (BGM)", "开启背景音乐 (BGM)");
        _chkVsync.Text = LauncherI18n.Tr(lang, "เปิด VSync (ล็อกเฟรมตามจอ — วิ่งลื่น ไม่กระตุก)", "Enable VSync (Smooth frame pacing)", "开启 VSync 垂直同步 (流畅防卡顿)");
        _btnSave.Text = LauncherI18n.Tr(lang, "บันทึกการตั้งค่า", "Save Settings", "保存设置");
        _btnDefaults.Text = LauncherI18n.Tr(lang, "คืนค่าเริ่มต้น", "Defaults", "恢复默认");
        _btnCancel.Text = LauncherI18n.Tr(lang, "ยกเลิก", "Cancel", "取消");

        int curModeIdx = _cmbWindowMode.SelectedIndex;
        _cmbWindowMode.BeginUpdate();
        _cmbWindowMode.Items.Clear();
        foreach (var modeVal in DisplayModeValues)
        {
            _cmbWindowMode.Items.Add(LauncherI18n.DisplayModeLabel(lang, modeVal));
        }
        _cmbWindowMode.SelectedIndex = curModeIdx >= 0 && curModeIdx < DisplayModeValues.Length ? curModeIdx : 0;
        _cmbWindowMode.EndUpdate();

        _displayPanel.Invalidate();
        _audioPanel.Invalidate();
        UpdateModeUiHint();
    }

    private void ApplySettingsToControls(GameSettings settings)
    {
        _loadingSettings = true;
        try
        {
            var normalized = GameSettingsIni.Normalize(settings);
            var langIdx = Array.FindIndex(LanguageOptions, l => l.Code == normalized.Language);
            _cmbLanguage.SelectedIndex = langIdx >= 0 ? langIdx : 0;

            var resIdx = _cmbResolution.Items.IndexOf(normalized.Resolution);
            _cmbResolution.SelectedIndex = resIdx >= 0 ? resIdx : 1;

            var modeIdx = Array.IndexOf(DisplayModeValues, normalized.WindowMode);
            _cmbWindowMode.SelectedIndex = modeIdx >= 0 ? modeIdx : 0;

            _chkSound.Checked = normalized.Sound;
            _chkMusic.Checked = normalized.Music;
            _chkVsync.Checked = normalized.Vsync;
        }
        finally
        {
            _loadingSettings = false;
        }
        ApplyLanguageStrings();
    }

    private void UpdateModeUiHint()
    {
        var lang = SelectedLanguageCode();
        var modeIdx = _cmbWindowMode.SelectedIndex;
        var mode = modeIdx >= 0 && modeIdx < DisplayModeValues.Length
            ? DisplayModeValues[modeIdx]
            : GameSettings.ModeWindowed;
        bool isFullscreen = mode == GameSettings.ModeFullscreen;
        _cmbResolution.Enabled = !isFullscreen;
        _lblNote.Text = isFullscreen
            ? LauncherI18n.Tr(lang, "โหมดเต็มจอจะขยายเต็มความละเอียดจออัตโนมัติ (เปลี่ยนภาษามีผลเมื่อเปิดเกมใหม่)", "Fullscreen stretches to monitor size (language applies on next launch)", "全屏自动适配显示器分辨率（切换语言将在下次启动生效）")
            : LauncherI18n.Tr(lang, "บันทึกลง nage.ini (การเปลี่ยนภาษาในเกมมีผลเมื่อเปิดเกมรอบถัดไป)", "Saved to nage.ini (in-game language applies on next launch)", "保存至 nage.ini（游戏内语言将在下次启动时生效）");
    }

    private GameSettings ReadSettingsFromControls()
    {
        var resolution = _cmbResolution.SelectedItem as string ?? GameSettings.DefaultResolution;
        var modeIdx = _cmbWindowMode.SelectedIndex;
        var windowMode = modeIdx >= 0 && modeIdx < DisplayModeValues.Length
            ? DisplayModeValues[modeIdx]
            : GameSettings.ModeWindowed;

        return new GameSettings
        {
            Resolution = resolution,
            WindowMode = windowMode,
            Sound = _chkSound.Checked,
            Music = _chkMusic.Checked,
            Vsync = _chkVsync.Checked,
            Language = SelectedLanguageCode()
        };
    }

    private void SaveAndClose()
    {
        try
        {
            var settings = ReadSettingsFromControls();
            GameSettingsIni.Save(_baseDir, settings);
            DialogResult = DialogResult.OK;
            Close();
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                this,
                $"ไม่สามารถบันทึกไฟล์ nage.ini ได้:\n{ex.Message}",
                "ตั้งค่าเกม",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
        }
    }

    private static CheckBox CreateStyledCheckBox(string text, Point location) => new SettingsCheckBox
    {
        Text = text,
        Location = location,
        Size = new Size(380, 22),
        ForeColor = TextBright,
        BackColor = InsetBg,
        Font = new Font("Tahoma", 8.5f, FontStyle.Regular),
        Cursor = Cursors.Hand
    };

    private void DragWindow_MouseDown(object? sender, MouseEventArgs e)
    {
        if (e.Button != MouseButtons.Left) return;
        ReleaseCapture();
        SendMessage(Handle, WmNclButtonDown, (IntPtr)HtCaption, IntPtr.Zero);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        var rect = ClientRectangle;
        using (var bgBrush = new LinearGradientBrush(rect, Color.FromArgb(17, 37, 42), Color.FromArgb(10, 21, 25), LinearGradientMode.Vertical))
            g.FillRectangle(bgBrush, rect);

        using var outerDark = new Pen(Color.FromArgb(6, 12, 14));
        using var topHighlight = new Pen(ChromeLight);
        using var botShadow = new Pen(Color.FromArgb(28, 60, 68));
        g.DrawRectangle(outerDark, 0, 0, rect.Width - 1, rect.Height - 1);
        g.DrawLine(topHighlight, 1, 1, rect.Width - 2, 1);
        g.DrawLine(topHighlight, 1, 1, 1, rect.Height - 2);
        g.DrawLine(botShadow, 1, rect.Height - 2, rect.Width - 2, rect.Height - 2);
        g.DrawLine(botShadow, rect.Width - 2, 1, rect.Width - 2, rect.Height - 2);
    }

    private static void PaintTitleBar(object? sender, PaintEventArgs e)
    {
        var g = e.Graphics;
        var r = ((Control)sender!).ClientRectangle;
        using (var bg = new LinearGradientBrush(r, Color.FromArgb(46, 98, 108), Color.FromArgb(14, 34, 40), LinearGradientMode.Vertical))
            g.FillRectangle(bg, r);
        using var cyanPen = new Pen(Color.FromArgb(135, 216, 226));
        using var darkPen = new Pen(ChromeDark);
        g.DrawLine(cyanPen, 0, r.Height - 2, r.Width, r.Height - 2);
        g.DrawLine(darkPen, 0, r.Height - 1, r.Width, r.Height - 1);
    }

    private static void PaintInsetSection(Graphics g, Rectangle r, string headerTitle)
    {
        using (var bg = new LinearGradientBrush(r, Color.FromArgb(10, 22, 26), Color.FromArgb(6, 14, 17), LinearGradientMode.Vertical))
            g.FillRectangle(bg, r);

        var hdr = new Rectangle(1, 1, r.Width - 2, 20);
        using (var hdrBrush = new LinearGradientBrush(hdr, Color.FromArgb(42, 90, 100), Color.FromArgb(20, 48, 56), LinearGradientMode.Vertical))
            g.FillRectangle(hdrBrush, hdr);

        using (var sep = new Pen(ChromeMid))
            g.DrawLine(sep, 1, 21, r.Width - 2, 21);

        using (var f = new Font("Tahoma", 8f, FontStyle.Bold))
        using (var b = new SolidBrush(Color.FromArgb(220, 246, 250)))
            g.DrawString(headerTitle, f, b, 9, 4);

        using var darkPen = new Pen(ChromeDark);
        using var midPen = new Pen(ChromeMid);
        using var hiPen = new Pen(Color.FromArgb(130, ChromeLight));
        g.DrawRectangle(midPen, 0, 0, r.Width - 1, r.Height - 1);
        g.DrawLine(hiPen, 1, 1, r.Width - 2, 1);
        g.DrawRectangle(darkPen, 1, 21, r.Width - 3, r.Height - 23);
    }

    private sealed class SettingsCheckBox : CheckBox
    {
        private bool _hovered;

        public SettingsCheckBox()
        {
            SetStyle(
                ControlStyles.UserPaint |
                ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer |
                ControlStyles.SupportsTransparentBackColor,
                true);
        }

        protected override void OnMouseEnter(EventArgs e)
        {
            _hovered = true;
            Invalidate();
            base.OnMouseEnter(e);
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            _hovered = false;
            Invalidate();
            base.OnMouseLeave(e);
        }

        protected override void OnCheckedChanged(EventArgs e)
        {
            Invalidate();
            base.OnCheckedChanged(e);
        }

        protected override void OnGotFocus(EventArgs e)
        {
            Invalidate();
            base.OnGotFocus(e);
        }

        protected override void OnLostFocus(EventArgs e)
        {
            Invalidate();
            base.OnLostFocus(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.Clear(InsetBg);

            const int boxSize = 15;
            int boxY = (Height - boxSize) / 2;
            var boxRect = new Rectangle(0, boxY, boxSize, boxSize);

            var fillColor = Checked
                ? Color.FromArgb(24, 98, 88)
                : Color.FromArgb(14, 30, 35);
            var borderColor = (Checked || _hovered)
                ? Color.FromArgb(92, 224, 196)
                : Color.FromArgb(58, 114, 120);

            using (var fill = new SolidBrush(fillColor))
                g.FillRectangle(fill, boxRect);
            using (var border = new Pen(borderColor, 1f))
                g.DrawRectangle(border, boxRect);

            if (Checked)
            {
                using var checkPen = new Pen(Color.White, 2f)
                {
                    StartCap = LineCap.Round,
                    EndCap = LineCap.Round,
                    LineJoin = LineJoin.Round
                };
                g.DrawLines(checkPen,
                [
                    new PointF(boxRect.X + 3.2f, boxRect.Y + 7.8f),
                    new PointF(boxRect.X + 6.4f, boxRect.Y + 11.2f),
                    new PointF(boxRect.X + 12.0f, boxRect.Y + 4.2f)
                ]);
            }

            var textRect = new Rectangle(boxSize + 7, 0, Math.Max(0, Width - boxSize - 7), Height);
            var textColor = _hovered ? Color.FromArgb(238, 250, 248) : ForeColor;
            TextRenderer.DrawText(
                g,
                Text,
                Font,
                textRect,
                textColor,
                TextFormatFlags.VerticalCenter | TextFormatFlags.Left | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            if (Focused && ShowFocusCues)
            {
                var focusRect = new Rectangle(boxSize + 5, 1, Math.Max(0, Width - boxSize - 6), Math.Max(0, Height - 2));
                ControlPaint.DrawFocusRectangle(g, focusRect, textColor, InsetBg);
            }
        }
    }

    private sealed class SettingsBevelButton : Control
    {
        private bool _hover;
        private bool _pressed;

        [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
        public bool IsPrimary { get; set; }
        [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
        public bool IsDanger { get; set; }

        public SettingsBevelButton()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e) { if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); } base.OnMouseDown(e); }
        protected override void OnMouseUp(MouseEventArgs e) { _pressed = false; Invalidate(); base.OnMouseUp(e); }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            var r = ClientRectangle;
            if (r.Width < 4 || r.Height < 4) return;

            var (top, bot, rim, glossAlpha) = IsDanger
                ? (_hover
                    ? (Color.FromArgb(218, 66, 58), Color.FromArgb(136, 26, 22), Color.FromArgb(255, 174, 168), 80)
                    : (Color.FromArgb(152, 48, 44), Color.FromArgb(92, 22, 20), Color.FromArgb(212, 126, 122), 55))
                : IsPrimary
                    ? (_hover
                        ? (Color.FromArgb(52, 138, 158), Color.FromArgb(24, 72, 86), Color.FromArgb(168, 238, 246), 88)
                        : (Color.FromArgb(36, 104, 122), Color.FromArgb(18, 52, 64), Color.FromArgb(116, 194, 206), 68))
                    : (_hover
                        ? (Color.FromArgb(46, 78, 86), Color.FromArgb(22, 42, 48), Color.FromArgb(140, 202, 210), 68)
                        : (Color.FromArgb(32, 58, 66), Color.FromArgb(16, 32, 37), Color.FromArgb(88, 140, 150), 50));

            var fillRect = new Rectangle(1, 1, r.Width - 2, r.Height - 2);
            using (var grad = new LinearGradientBrush(fillRect, _pressed ? bot : top, _pressed ? top : bot, LinearGradientMode.Vertical))
                g.FillRectangle(grad, fillRect);

            var glossRect = new Rectangle(2, 2, r.Width - 4, Math.Max(4, (r.Height - 4) / 2));
            using (var gloss = new LinearGradientBrush(glossRect, Color.FromArgb(glossAlpha, 255, 255, 255), Color.FromArgb(8, 255, 255, 255), LinearGradientMode.Vertical))
                g.FillRectangle(gloss, glossRect);

            using (var outerPen = new Pen(ChromeDark))
            using (var hiPen = new Pen(Color.FromArgb(200, rim)))
            using (var loPen = new Pen(Color.FromArgb(170, 6, 14, 16)))
            {
                g.DrawRectangle(outerPen, 0, 0, r.Width - 1, r.Height - 1);
                g.DrawLine(_pressed ? loPen : hiPen, 1, 1, r.Width - 2, 1);
                g.DrawLine(_pressed ? loPen : hiPen, 1, 1, 1, r.Height - 2);
                g.DrawLine(_pressed ? hiPen : loPen, 1, r.Height - 2, r.Width - 2, r.Height - 2);
                g.DrawLine(_pressed ? hiPen : loPen, r.Width - 2, 1, r.Width - 2, r.Height - 2);
            }

            int shift = _pressed ? 1 : 0;
            using var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center };
            var textRect = new RectangleF(shift, shift, r.Width, r.Height);
            using var sh = new SolidBrush(Color.FromArgb(190, 0, 0, 0));
            using var fg = new SolidBrush(TextBright);
            g.DrawString(Text, Font, sh, new RectangleF(textRect.X + 1, textRect.Y + 1, textRect.Width, textRect.Height), sf);
            g.DrawString(Text, Font, fg, textRect, sf);
        }
    }
}
