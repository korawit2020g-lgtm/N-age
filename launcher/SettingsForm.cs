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
    private readonly ComboBox _cmbResolution;
    private readonly ComboBox _cmbWindowMode;
    private readonly CheckBox _chkSound;
    private readonly CheckBox _chkMusic;
    private readonly CheckBox _chkVsync;
    private readonly Label _lblNote;

    private static readonly (int Mode, string Label)[] DisplayModes =
    [
        (GameSettings.ModeWindowed, "หน้าต่าง (Windowed)"),
        (GameSettings.ModeBorderless, "ไร้ขอบ (Borderless)"),
        (GameSettings.ModeFullscreen, "เต็มจอ (Fullscreen เต็มหน้าจอ)")
    ];

    public SettingsForm(string baseDir)
    {
        _baseDir = baseDir;

        Text = "ตั้งค่าเกม (NDSettings)";
        ClientSize = new Size(440, 370);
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

        var lblTitle = new Label
        {
            Text = "ตั้งค่าเกม  ::  NDSettings (N-Station)",
            Location = new Point(12, 8),
            Size = new Size(360, 18),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            ForeColor = TextBright,
            BackColor = Color.Transparent
        };
        lblTitle.MouseDown += DragWindow_MouseDown;
        titleBar.Controls.Add(lblTitle);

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

        // Display settings panel
        var displayPanel = new Panel
        {
            Location = new Point(14, 44),
            Size = new Size(412, 118),
            BackColor = InsetBg
        };
        displayPanel.Paint += (_, e) => PaintInsetSection(e.Graphics, displayPanel.ClientRectangle, "การแสดงผลหน้าจอ (DISPLAY)");

        var lblRes = new Label
        {
            Text = "ความละเอียดหน้าจอ:",
            Location = new Point(14, 34),
            Size = new Size(140, 20),
            ForeColor = TextCyan,
            BackColor = Color.Transparent
        };
        displayPanel.Controls.Add(lblRes);

        _cmbResolution = new ComboBox
        {
            Location = new Point(160, 31),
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
        displayPanel.Controls.Add(_cmbResolution);

        var lblMode = new Label
        {
            Text = "โหมดแสดงผล:",
            Location = new Point(14, 74),
            Size = new Size(140, 20),
            ForeColor = TextCyan,
            BackColor = Color.Transparent
        };
        displayPanel.Controls.Add(lblMode);

        _cmbWindowMode = new ComboBox
        {
            Location = new Point(160, 71),
            Size = new Size(234, 24),
            DropDownStyle = ComboBoxStyle.DropDownList,
            FlatStyle = FlatStyle.Flat,
            BackColor = Color.FromArgb(14, 30, 35),
            ForeColor = TextBright,
            Font = new Font("Tahoma", 8.75f, FontStyle.Regular)
        };
        foreach (var item in DisplayModes)
        {
            _cmbWindowMode.Items.Add(item.Label);
        }
        _cmbWindowMode.SelectedIndexChanged += (_, _) => UpdateModeUiHint();
        displayPanel.Controls.Add(_cmbWindowMode);

        Controls.Add(displayPanel);

        // Audio & graphics panel
        var audioPanel = new Panel
        {
            Location = new Point(14, 172),
            Size = new Size(412, 120),
            BackColor = InsetBg
        };
        audioPanel.Paint += (_, e) => PaintInsetSection(e.Graphics, audioPanel.ClientRectangle, "เสียงและกราฟิก (AUDIO & GRAPHICS)");

        _chkSound = CreateStyledCheckBox("เปิดเสียงเอฟเฟกต์ในเกม (Sound FX)", new Point(16, 30));
        _chkMusic = CreateStyledCheckBox("เปิดเพลงพื้นหลัง (BGM)", new Point(16, 58));
        _chkVsync = CreateStyledCheckBox("เปิด VSync (ล็อกเฟรมตามจอ — วิ่งลื่น ไม่กระตุก)", new Point(16, 86));

        audioPanel.Controls.Add(_chkSound);
        audioPanel.Controls.Add(_chkMusic);
        audioPanel.Controls.Add(_chkVsync);
        Controls.Add(audioPanel);

        _lblNote = new Label
        {
            Text = "บันทึกการตั้งค่าลงในไฟล์ nage.ini ภายในโฟลเดอร์เกม",
            Location = new Point(16, 298),
            Size = new Size(408, 18),
            ForeColor = TextMuted,
            BackColor = Color.Transparent,
            Font = new Font("Tahoma", 8f, FontStyle.Regular)
        };
        Controls.Add(_lblNote);

        // Action buttons
        var btnSave = new SettingsBevelButton
        {
            Text = "บันทึกการตั้งค่า",
            Location = new Point(14, 322),
            Size = new Size(168, 34),
            IsPrimary = true,
            Font = new Font("Tahoma", 8.75f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        btnSave.Click += (_, _) => SaveAndClose();
        Controls.Add(btnSave);

        var btnDefaults = new SettingsBevelButton
        {
            Text = "คืนค่าเริ่มต้น",
            Location = new Point(190, 322),
            Size = new Size(116, 34),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        btnDefaults.Click += (_, _) => ApplySettingsToControls(new GameSettings());
        Controls.Add(btnDefaults);

        var btnCancel = new SettingsBevelButton
        {
            Text = "ยกเลิก",
            Location = new Point(314, 322),
            Size = new Size(112, 34),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        btnCancel.Click += (_, _) =>
        {
            DialogResult = DialogResult.Cancel;
            Close();
        };
        Controls.Add(btnCancel);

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

    private void ApplySettingsToControls(GameSettings settings)
    {
        var normalized = GameSettingsIni.Normalize(settings);
        var resIdx = _cmbResolution.Items.IndexOf(normalized.Resolution);
        _cmbResolution.SelectedIndex = resIdx >= 0 ? resIdx : 1;

        var modeIdx = Array.FindIndex(DisplayModes, m => m.Mode == normalized.WindowMode);
        _cmbWindowMode.SelectedIndex = modeIdx >= 0 ? modeIdx : 0;

        _chkSound.Checked = normalized.Sound;
        _chkMusic.Checked = normalized.Music;
        _chkVsync.Checked = normalized.Vsync;
        UpdateModeUiHint();
    }

    private void UpdateModeUiHint()
    {
        var modeIdx = _cmbWindowMode.SelectedIndex;
        var mode = modeIdx >= 0 && modeIdx < DisplayModes.Length
            ? DisplayModes[modeIdx].Mode
            : GameSettings.ModeWindowed;
        bool isFullscreen = mode == GameSettings.ModeFullscreen;
        _cmbResolution.Enabled = !isFullscreen;
        _lblNote.Text = isFullscreen
            ? "โหมดเต็มจอจะขยายเต็มความละเอียดจออัตโนมัติ (รองรับ F9/F10)"
            : "บันทึกการตั้งค่าลงในไฟล์ nage.ini ภายในโฟลเดอร์เกม";
    }

    private GameSettings ReadSettingsFromControls()
    {
        var resolution = _cmbResolution.SelectedItem as string ?? GameSettings.DefaultResolution;
        var modeIdx = _cmbWindowMode.SelectedIndex;
        var windowMode = modeIdx >= 0 && modeIdx < DisplayModes.Length
            ? DisplayModes[modeIdx].Mode
            : GameSettings.ModeWindowed;

        return new GameSettings
        {
            Resolution = resolution,
            WindowMode = windowMode,
            Sound = _chkSound.Checked,
            Music = _chkMusic.Checked,
            Vsync = _chkVsync.Checked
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
