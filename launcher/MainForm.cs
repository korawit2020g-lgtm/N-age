using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.Drawing.Text;
using System.Reflection;
using System.Runtime.InteropServices;

namespace Nage9Launcher;

internal sealed class MainForm : Form
{
    // Authentic 2004 N-Age Online Cyber-Teal / Brushed Gunmetal Palette (sampled from interface/charsel & charcreate)
    private static readonly Color ChassisDark = Color.FromArgb(14, 30, 34);
    private static readonly Color ChassisScan = Color.FromArgb(19, 39, 44);
    private static readonly Color InsetBg = Color.FromArgb(8, 18, 21);
    private static readonly Color ChromeLight = Color.FromArgb(142, 206, 214);
    private static readonly Color ChromeMid = Color.FromArgb(58, 114, 124);
    private static readonly Color ChromeDark = Color.FromArgb(10, 22, 25);
    private static readonly Color TextBright = Color.FromArgb(236, 248, 250);
    private static readonly Color TextCyan = Color.FromArgb(156, 224, 232);
    private static readonly Color TextMuted = Color.FromArgb(132, 174, 182);

    private static readonly Color LedOnline = Color.FromArgb(56, 230, 120);
    private static readonly Color LedOffline = Color.FromArgb(232, 68, 58);
    private static readonly Color LedChecking = Color.FromArgb(245, 186, 48);

    private const int WmNclButtonDown = 0xA1;
    private const int HtCaption = 0x2;

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

    private readonly string _baseDir;
    private readonly LauncherConfig _config;
    private readonly Image? _logoImage;
    private readonly Image? _bannerImage;

    private readonly LedIndicator _ledGame;
    private readonly LedIndicator _ledWeb;
    private readonly LedIndicator _ledShop;
    private readonly Label _lblFooterStatus;
    private readonly Label _lblNoticeBody;
    private readonly Panel _noticePanel;
    private readonly Panel _infoPlate;
    private readonly SegmentedProgressBar _progressBar;
    private readonly NageBevelButton _btnOfflineShop;
    private readonly NageBevelButton _btnRegister;
    private readonly NageBevelButton _btnGuide;
    private readonly NageBevelButton _btnSettings;
    private readonly NageBevelButton _btnRefresh;
    private readonly NageBevelButton _btnVerify;
    private readonly NageBevelButton? _btnPatch;
    private readonly NageBevelButton _btnPlayNormal;
    private readonly NageBevelButton _btnLangTh;
    private readonly NageBevelButton _btnLangEn;
    private readonly NageBevelButton _btnLangZh;
    private string _language = GameSettings.DefaultLanguage;
    private bool _isPatching;
    private bool _lastPatchFailed;
    private IReadOnlyDictionary<string, string>? _verifiedManifestHashes;
    private CancellationTokenSource? _probeCts;

    public MainForm(string baseDir, LauncherConfig config)
    {
        _baseDir = baseDir;
        _config = config;
        _logoImage = LoadEmbeddedImage("Nage9Launcher.Assets.Logo.png");
        _bannerImage = LoadEmbeddedImage("Nage9Launcher.Assets.Banner.png");

        Text = $"{_config.ServerName} — Launcher";
        ClientSize = new Size(748, 488);
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterScreen;
        BackColor = ChassisDark;
        ForeColor = TextBright;
        Font = new Font("Tahoma", 8.5f, FontStyle.Regular);
        DoubleBuffered = true;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint, true);

        var appIcon = LoadEmbeddedIcon("Nage9Launcher.Assets.App.ico");
        if (appIcon is not null) Icon = appIcon;

        // 1. Custom 2004 Metallic Title Bar (Draggable)
        var titleBar = new Panel
        {
            Location = new Point(2, 2),
            Size = new Size(744, 34),
            BackColor = Color.Transparent
        };
        titleBar.Paint += PaintTitleBar;
        titleBar.MouseDown += DragWindow_MouseDown;

        var picMiniIcon = new PictureBox
        {
            Location = new Point(10, 6),
            Size = new Size(22, 22),
            BackColor = Color.Transparent,
            SizeMode = PictureBoxSizeMode.Zoom,
            Image = _logoImage
        };
        picMiniIcon.MouseDown += DragWindow_MouseDown;
        titleBar.Controls.Add(picMiniIcon);

        var lblWinTitle = new Label
        {
            Text = $"N-AGE ONLINE  ::  {_config.ServerName.ToUpperInvariant()}",
            Location = new Point(36, 9),
            Size = new Size(385, 18),
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            ForeColor = TextBright,
            BackColor = Color.Transparent
        };
        lblWinTitle.MouseDown += DragWindow_MouseDown;
        titleBar.Controls.Add(lblWinTitle);

        // Compact 2004 Hardware Glass LEDs in Title Bar (GAME / WEB / SHOP)
        _ledGame = new LedIndicator("GAME") { Location = new Point(456, 8), Size = new Size(64, 18) };
        _ledWeb = new LedIndicator("WEB") { Location = new Point(524, 8), Size = new Size(56, 18) };
        _ledShop = new LedIndicator("SHOP") { Location = new Point(584, 8), Size = new Size(64, 18) };
        titleBar.Controls.Add(_ledGame);
        titleBar.Controls.Add(_ledWeb);
        titleBar.Controls.Add(_ledShop);

        var btnMin = CreateWindowControlButton("_", new Point(686, 6), false);
        btnMin.Click += (_, _) => WindowState = FormWindowState.Minimized;
        titleBar.Controls.Add(btnMin);

        var btnClose = CreateWindowControlButton("X", new Point(714, 6), true);
        btnClose.Click += (_, _) => Close();
        titleBar.Controls.Add(btnClose);

        Controls.Add(titleBar);

        // 2. Left Main Hero Key-Art Monitor Frame (Authentic 2004 N-Age artwork!)
        var heroPanel = new Panel
        {
            Location = new Point(14, 46),
            Size = new Size(494, 272),
            BackColor = InsetBg
        };
        heroPanel.Paint += PaintHeroBanner;
        Controls.Add(heroPanel);

        // 3. Classic Inset Notice / Patch News Console (below Hero Art)
        _noticePanel = new Panel
        {
            Location = new Point(14, 326),
            Size = new Size(494, 96),
            BackColor = InsetBg
        };
        _noticePanel.Paint += (_, e) => PaintTechInsetFrame(
            e.Graphics,
            _noticePanel.ClientRectangle,
            LauncherI18n.Tr(_language, "ประกาศเซิร์ฟเวอร์ / SERVER NOTICE", "SERVER NOTICE", "服务器公告 / NOTICE"));

        _btnLangTh = CreateLangButton("TH", new Point(372, 2));
        _btnLangTh.Click += (_, _) => SwitchLanguage("th");
        _btnLangEn = CreateLangButton("EN", new Point(410, 2));
        _btnLangEn.Click += (_, _) => SwitchLanguage("en");
        _btnLangZh = CreateLangButton("中文", new Point(448, 2));
        _btnLangZh.Size = new Size(42, 18);
        _btnLangZh.Click += (_, _) => SwitchLanguage("zh");
        _noticePanel.Controls.Add(_btnLangTh);
        _noticePanel.Controls.Add(_btnLangEn);
        _noticePanel.Controls.Add(_btnLangZh);

        _lblNoticeBody = new Label
        {
            Text = BuildClassicNoticeText(_config.Announcement, _language),
            Location = new Point(12, 27),
            Size = new Size(470, 62),
            Font = new Font("Tahoma", 8.25f, FontStyle.Regular),
            ForeColor = Color.FromArgb(212, 236, 240),
            BackColor = Color.Transparent
        };
        _noticePanel.Controls.Add(_lblNoticeBody);
        Controls.Add(_noticePanel);

        // 4. Right Brushed-Steel Command Column (Server Info Plate + Bevel Buttons + Hero START)
        _infoPlate = new Panel
        {
            Location = new Point(520, 46),
            Size = new Size(214, 64),
            BackColor = InsetBg
        };
        _infoPlate.Paint += PaintInfoPlate;
        Controls.Add(_infoPlate);

        int btnX = 520;
        int btnW = 214;
        int btnH = 38;
        int gap = 8;
        int curY = 118;

        _btnOfflineShop = CreateClassicButton("เปิดร้านค้าออฟไลน์  (ฝากร้านปิดจอ)", new Point(btnX, curY), new Size(btnW, btnH), ButtonTheme.SteelCyan);
        _btnOfflineShop.Name = "btnOfflineShop";
        _btnOfflineShop.Click += (_, _) => LaunchOfflineShop();
        Controls.Add(_btnOfflineShop);
        curY += btnH + gap;

        _btnRegister = CreateClassicButton("สมัครสมาชิกใหม่", new Point(btnX, curY), new Size(btnW, btnH), ButtonTheme.SteelTeal);
        _btnRegister.Name = "btnRegister";
        _btnRegister.Click += (_, _) => LaunchRegister();
        Controls.Add(_btnRegister);
        curY += btnH + gap;

        _btnVerify = CreateClassicButton("ตรวจสอบไฟล์เกม", new Point(btnX, curY), new Size(btnW, btnH), ButtonTheme.SteelDark);
        _btnVerify.Click += async (_, _) => await RunIntegrityCheckAsync();
        Controls.Add(_btnVerify);
        curY += btnH + gap;

        if (!string.IsNullOrWhiteSpace(_config.PatchManifestUrl))
        {
            var halfW = (btnW - 6) / 2;
            _btnPatch = CreateClassicButton("อัปเดตแพตช์", new Point(btnX, curY), new Size(halfW, 36), ButtonTheme.SteelDark);
            _btnPatch.Click += async (_, _) => await RunPatchUpdateAsync();
            Controls.Add(_btnPatch);

            _btnGuide = CreateClassicButton("คู่มือเข้าเล่น", new Point(btnX + halfW + 6, curY), new Size(btnW - halfW - 6, 36), ButtonTheme.SteelDark);
            _btnGuide.Click += (_, _) => OpenGuideFile();
            Controls.Add(_btnGuide);
        }
        else
        {
            _btnGuide = CreateClassicButton("คู่มือ & วิธีเข้าเล่น", new Point(btnX, curY), new Size(btnW, 36), ButtonTheme.SteelDark);
            _btnGuide.Click += (_, _) => OpenGuideFile();
            Controls.Add(_btnGuide);
        }
        curY += 36 + gap;

        _btnSettings = CreateClassicButton("ตั้งค่าเกม", new Point(btnX, curY), new Size(btnW, btnH), ButtonTheme.SteelDark);
        _btnSettings.Name = "btnSettings";
        _btnSettings.Click += (_, _) => OpenSettingsDialog();
        Controls.Add(_btnSettings);

        // Classic 2004 MMO Glossy Amber-Gold GAME START Hero Button (tight balanced alignment with left column)
        _btnPlayNormal = new NageBevelButton
        {
            Name = "btnPlayNormal",
            Text = "GAME START",
            SubText = "เข้าเกม (โหมดปกติ • เปิดหลายจอได้)",
            Location = new Point(520, 348),
            Size = new Size(214, 124),
            Theme = ButtonTheme.AmberStart,
            Font = new Font("Tahoma", 16f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
        _btnPlayNormal.Click += (_, _) => LaunchNormalGame();
        Controls.Add(_btnPlayNormal);

        // 5. Bottom Retro Segmented Patcher Status Bar
        _lblFooterStatus = new Label
        {
            Text = "กำลังตรวจสอบสถานะเซิร์ฟเวอร์...",
            Location = new Point(16, 430),
            Size = new Size(412, 16),
            Font = new Font("Tahoma", 8f, FontStyle.Regular),
            ForeColor = TextCyan,
            BackColor = Color.Transparent,
            AutoEllipsis = true
        };
        Controls.Add(_lblFooterStatus);

        _progressBar = new SegmentedProgressBar
        {
            Location = new Point(14, 450),
            Size = new Size(416, 22),
            Value = 20
        };
        Controls.Add(_progressBar);

        _btnRefresh = CreateClassicButton("รีเฟรช", new Point(436, 446), new Size(72, 26), ButtonTheme.SteelDark);
        _btnRefresh.Font = new Font("Tahoma", 8f, FontStyle.Bold);
        _btnRefresh.Click += async (_, _) => await RefreshServerStatusAsync();
        Controls.Add(_btnRefresh);

        try
        {
            _language = GameSettingsIni.Load(_baseDir).Language;
        }
        catch
        {
            _language = GameSettings.DefaultLanguage;
        }
        ApplyLanguageUi();

        Shown += async (_, _) =>
        {
            ClientIntegrity.CleanupOldLauncherBackup(_baseDir);
            await RefreshServerStatusAsync(autoPatchOnStartup: true);
        };
        FormClosing += (_, _) => _probeCts?.Cancel();
    }

    private static NageBevelButton CreateLangButton(string text, Point location) => new()
    {
        Text = text,
        Location = location,
        Size = new Size(34, 18),
        Theme = ButtonTheme.SteelDark,
        Font = new Font("Tahoma", 7.25f, FontStyle.Bold),
        Cursor = Cursors.Hand
    };

    private void SwitchLanguage(string lang)
    {
        var norm = GameSettingsIni.NormalizeLanguage(lang);
        _language = norm;
        try
        {
            var cur = GameSettingsIni.Load(_baseDir);
            cur.Language = norm;
            GameSettingsIni.Save(_baseDir, cur);
        }
        catch (Exception ex)
        {
            ShowError(LauncherI18n.Tr(norm, $"ไม่สามารถบันทึกไฟล์ nage.ini ได้:\n{ex.Message}", $"Failed to save nage.ini:\n{ex.Message}", $"无法保存 nage.ini:\n{ex.Message}"));
        }
        ApplyLanguageUi();
        _lblFooterStatus.ForeColor = TextCyan;
        _lblFooterStatus.Text = LauncherI18n.Tr(norm,
            "เปลี่ยนภาษาเป็นไทยแล้ว (มีผลในเกมเมื่อเปิดเกมใหม่)",
            "Language set to English (applies in-game on next launch)",
            "已切换为简体中文（游戏内将在下次启动时生效）");
    }

    private void ApplyLanguageUi()
    {
        _btnLangTh.Theme = _language == "th" ? ButtonTheme.SteelCyan : ButtonTheme.SteelDark;
        _btnLangEn.Theme = _language == "en" ? ButtonTheme.SteelCyan : ButtonTheme.SteelDark;
        _btnLangZh.Theme = _language == "zh" ? ButtonTheme.SteelCyan : ButtonTheme.SteelDark;
        _btnLangTh.Invalidate();
        _btnLangEn.Invalidate();
        _btnLangZh.Invalidate();

        _lblNoticeBody.Text = BuildClassicNoticeText(_config.Announcement, _language);
        _btnOfflineShop.Text = LauncherI18n.Tr(_language, "เปิดร้านค้าออฟไลน์  (ฝากร้านปิดจอ)", "Offline Shop (Auto Stall)", "离线摆摊 (关闭窗口挂摊)");
        _btnRegister.Text = LauncherI18n.Tr(_language, "สมัครสมาชิกใหม่", "Register Account", "注册新账号");
        _btnVerify.Text = LauncherI18n.Tr(_language, "ตรวจสอบไฟล์เกม", "Verify Game Files", "检查游戏文件");
        if (_btnPatch is not null)
        {
            _btnPatch.Text = LauncherI18n.Tr(_language, "อัปเดตแพตช์", "Update Patch", "更新补丁");
            _btnGuide.Text = LauncherI18n.Tr(_language, "คู่มือเข้าเล่น", "Guide", "游戏指南");
        }
        else
        {
            _btnGuide.Text = LauncherI18n.Tr(_language, "คู่มือ & วิธีเข้าเล่น", "Guide & How to Play", "游戏指南与说明");
        }
        _btnSettings.Text = LauncherI18n.Tr(_language, "ตั้งค่าเกม", "Game Settings", "游戏设置");
        _btnPlayNormal.SubText = LauncherI18n.Tr(_language, "เข้าเกม (โหมดปกติ • เปิดหลายจอได้)", "Play (Normal • Multi-Client)", "进入游戏 (正常模式 • 支持多开)");
        _btnRefresh.Text = LauncherI18n.Tr(_language, "รีเฟรช", "Refresh", "刷新");
        _btnPlayNormal.Invalidate();
        _noticePanel.Invalidate();
        _infoPlate.Invalidate();
    }

    private static string BuildClassicNoticeText(string raw, string lang)
    {
        if (string.IsNullOrWhiteSpace(raw) || lang != "th")
            return LauncherI18n.NoticeDefault(lang);
        var parts = raw.Split('|', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        return parts.Length > 1
            ? string.Join(Environment.NewLine, parts.Select(p => "• " + p))
            : "• " + raw.Trim();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.None;
        var rect = ClientRectangle;

        // 1. Authentic N-Age Dark Teal-Gunmetal Horizontal Scanline Background
        using (var bgBrush = new LinearGradientBrush(rect, Color.FromArgb(17, 37, 42), Color.FromArgb(10, 21, 25), LinearGradientMode.Vertical))
            g.FillRectangle(bgBrush, rect);

        using (var scanPen = new Pen(Color.FromArgb(24, 0, 0, 0)))
        {
            for (int y = 36; y < rect.Height - 2; y += 2)
                g.DrawLine(scanPen, 2, y, rect.Width - 3, y);
        }

        // Subtle cyan side ambient glow like charsel/charcreate.ntb
        using (var leftGlow = new LinearGradientBrush(new Rectangle(2, 36, 26, rect.Height - 38), Color.FromArgb(32, 74, 180, 194), Color.Transparent, LinearGradientMode.Horizontal))
            g.FillRectangle(leftGlow, 2, 36, 26, rect.Height - 38);

        // Vertical brushed metallic divider between Left Viewport and Right Command Column
        using (var divDark = new Pen(ChromeDark))
        using (var divLight = new Pen(Color.FromArgb(95, ChromeMid)))
        {
            g.DrawLine(divDark, 513, 44, 513, rect.Height - 10);
            g.DrawLine(divLight, 514, 44, 514, rect.Height - 10);
        }

        // Outer 2px 3D Metallic Bevel Chassis Frame
        using (var outerDark = new Pen(Color.FromArgb(6, 12, 14)))
        using (var topHighlight = new Pen(ChromeLight))
        using (var botShadow = new Pen(Color.FromArgb(28, 60, 68)))
        {
            g.DrawRectangle(outerDark, 0, 0, rect.Width - 1, rect.Height - 1);
            g.DrawLine(topHighlight, 1, 1, rect.Width - 2, 1);
            g.DrawLine(topHighlight, 1, 1, 1, rect.Height - 2);
            g.DrawLine(botShadow, 1, rect.Height - 2, rect.Width - 2, rect.Height - 2);
            g.DrawLine(botShadow, rect.Width - 2, 1, rect.Width - 2, rect.Height - 2);
        }

        // 4 Classic Metallic Corner Rivets
        DrawRivet(g, 6, rect.Height - 10);
        DrawRivet(g, rect.Width - 10, rect.Height - 10);
    }

    private void PaintTitleBar(object? sender, PaintEventArgs e)
    {
        var g = e.Graphics;
        var r = ((Control)sender!).ClientRectangle;

        using (var bg = new LinearGradientBrush(r, Color.FromArgb(46, 98, 108), Color.FromArgb(14, 34, 40), LinearGradientMode.Vertical))
            g.FillRectangle(bg, r);

        // Top glossy metallic sheen (classic 2004 Windows XP / MMO titlebar gloss)
        using (var sheen = new LinearGradientBrush(new Rectangle(0, 0, r.Width, r.Height / 2), Color.FromArgb(72, 210, 245, 250), Color.FromArgb(10, 140, 210, 220), LinearGradientMode.Vertical))
            g.FillRectangle(sheen, 0, 0, r.Width, r.Height / 2);

        // 45-degree N-Age angled tech accent line along bottom of title bar
        using var cyanPen = new Pen(Color.FromArgb(135, 216, 226));
        using var darkPen = new Pen(ChromeDark);
        g.DrawLine(cyanPen, 0, r.Height - 2, r.Width, r.Height - 2);
        g.DrawLine(darkPen, 0, r.Height - 1, r.Width, r.Height - 1);

        // Angled bracket separating title & LEDs
        using var techPen = new Pen(Color.FromArgb(110, 190, 200));
        g.DrawLine(techPen, 434, 6, 444, r.Height - 7);
        g.DrawLine(techPen, 658, 6, 668, r.Height - 7);
    }

    private void PaintHeroBanner(object? sender, PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

        var r = ((Control)sender!).ClientRectangle;
        var inner = new Rectangle(3, 3, r.Width - 6, r.Height - 6);

        if (_bannerImage is not null)
        {
            g.DrawImage(_bannerImage, inner);
        }
        else
        {
            using var fallback = new LinearGradientBrush(inner, Color.FromArgb(20, 56, 70), Color.FromArgb(8, 22, 28), LinearGradientMode.Vertical);
            g.FillRectangle(fallback, inner);
        }

        // Subtle bottom cinematic dark vignette for crisp caption legibility
        var vigRect = new Rectangle(inner.Left, inner.Bottom - 54, inner.Width, 54);
        using (var vig = new LinearGradientBrush(vigRect, Color.FromArgb(0, 6, 16, 20), Color.FromArgb(215, 6, 16, 20), LinearGradientMode.Vertical))
            g.FillRectangle(vig, vigRect);

        // Draw authentic N-Station Logo badge in top-right sky corner (with soft glow shadow)
        if (_logoImage is not null)
        {
            var logoRect = new Rectangle(inner.Right - 104, inner.Top + 6, 94, 94);
            using var shadowBg = new SolidBrush(Color.FromArgb(45, 6, 18, 24));
            g.FillEllipse(shadowBg, logoRect.X + 4, logoRect.Y + 6, logoRect.Width - 8, logoRect.Height - 8);
            g.DrawImage(_logoImage, logoRect);
        }

        // Bottom-left classic 2004 metallic subtitle strip (player-facing only, no IP/host exposed)
        using (var titleFont = new Font("Tahoma", 11.5f, FontStyle.Bold))
        using (var subFont = new Font("Tahoma", 8f, FontStyle.Regular))
        {
            DrawShadowText(g, _config.ServerName, titleFont, TextBright, new PointF(14, inner.Bottom - 40));
            DrawShadowText(g, _config.ServerSubtitle, subFont, TextCyan, new PointF(15, inner.Bottom - 20));
        }

        // Authentic 2004 N-Age Recessed Metallic Monitor Border + 4 Corner Tech Brackets
        using var outerPen = new Pen(ChromeDark);
        using var midPen = new Pen(ChromeMid);
        using var hiPen = new Pen(ChromeLight);
        g.DrawRectangle(outerPen, 0, 0, r.Width - 1, r.Height - 1);
        g.DrawRectangle(midPen, 1, 1, r.Width - 3, r.Height - 3);
        g.DrawRectangle(outerPen, 2, 2, r.Width - 5, r.Height - 5);

        // Crisp silver corner brackets (L-shapes)
        int b = 14;
        g.DrawLines(hiPen, new[] { new Point(1, b), new Point(1, 1), new Point(b, 1) });
        g.DrawLines(hiPen, new[] { new Point(r.Width - 1 - b, 1), new Point(r.Width - 2, 1), new Point(r.Width - 2, b) });
        g.DrawLines(hiPen, new[] { new Point(1, r.Height - 1 - b), new Point(1, r.Height - 2), new Point(b, r.Height - 2) });
        g.DrawLines(hiPen, new[] { new Point(r.Width - 1 - b, r.Height - 2), new Point(r.Width - 2, r.Height - 2), new Point(r.Width - 2, r.Height - 1 - b) });
    }

    private void PaintInfoPlate(object? sender, PaintEventArgs e)
    {
        var g = e.Graphics;
        g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
        var r = ((Control)sender!).ClientRectangle;

        PaintTechInsetFrame(g, r, LauncherI18n.Tr(_language, "ข้อมูลเกม / GAME INFO", "GAME INFO", "游戏信息 / INFO"));

        using var fKey = new Font("Tahoma", 8f, FontStyle.Regular);
        using var fVal = new Font("Tahoma", 8f, FontStyle.Bold);
        using var bMuted = new SolidBrush(TextMuted);
        using var bBright = new SolidBrush(TextBright);
        using var bCyan = new SolidBrush(TextCyan);

        g.DrawString(LauncherI18n.Tr(_language, "เซิร์ฟเวอร์:", "Server:", "服务器:"), fKey, bMuted, 10, 26);
        g.DrawString(LauncherI18n.Tr(_language, "N-Station • โซน 1", "N-Station • Zone 1", "N-Station • 1区"), fVal, bBright, 68, 26);

        g.DrawString(LauncherI18n.Tr(_language, "เวอร์ชัน:", "Version:", "版本:"), fKey, bMuted, 10, 43);
        g.DrawString("N-Age 9.0 v3.0.0", fVal, bCyan, 68, 43);
    }

    private static void PaintTechInsetFrame(Graphics g, Rectangle r, string headerTitle)
    {
        // Recessed dark glass interior
        using (var bg = new LinearGradientBrush(r, Color.FromArgb(10, 22, 26), Color.FromArgb(6, 14, 17), LinearGradientMode.Vertical))
            g.FillRectangle(bg, r);

        // Classic 2004 metallic header bar (20px)
        var hdr = new Rectangle(1, 1, r.Width - 2, 20);
        using (var hdrBrush = new LinearGradientBrush(hdr, Color.FromArgb(42, 90, 100), Color.FromArgb(20, 48, 56), LinearGradientMode.Vertical))
            g.FillRectangle(hdrBrush, hdr);

        using (var sep = new Pen(ChromeMid))
            g.DrawLine(sep, 1, 21, r.Width - 2, 21);

        using (var f = new Font("Tahoma", 8f, FontStyle.Bold))
        using (var b = new SolidBrush(Color.FromArgb(220, 246, 250)))
            g.DrawString(headerTitle, f, b, 9, 4);

        // Beveled metallic border
        using var darkPen = new Pen(ChromeDark);
        using var midPen = new Pen(ChromeMid);
        using var hiPen = new Pen(Color.FromArgb(130, ChromeLight));
        g.DrawRectangle(midPen, 0, 0, r.Width - 1, r.Height - 1);
        g.DrawLine(hiPen, 1, 1, r.Width - 2, 1);
        g.DrawRectangle(darkPen, 1, 21, r.Width - 3, r.Height - 23);
    }

    private static void DrawRivet(Graphics g, int x, int y)
    {
        using var dark = new SolidBrush(Color.FromArgb(8, 18, 20));
        using var light = new SolidBrush(Color.FromArgb(120, 184, 194));
        g.FillEllipse(dark, x, y, 5, 5);
        g.FillEllipse(light, x, y, 3, 3);
    }

    private static void DrawShadowText(Graphics g, string text, Font font, Color color, PointF pt)
    {
        using var shadow = new SolidBrush(Color.FromArgb(210, 0, 0, 0));
        using var fg = new SolidBrush(color);
        g.DrawString(text, font, shadow, pt.X + 1, pt.Y + 1);
        g.DrawString(text, font, fg, pt.X, pt.Y);
    }

    private void DragWindow_MouseDown(object? sender, MouseEventArgs e)
    {
        if (e.Button != MouseButtons.Left) return;
        ReleaseCapture();
        SendMessage(Handle, WmNclButtonDown, (IntPtr)HtCaption, IntPtr.Zero);
    }

    private static NageBevelButton CreateClassicButton(string text, Point location, Size size, ButtonTheme theme)
    {
        return new NageBevelButton
        {
            Text = text,
            Location = location,
            Size = size,
            Theme = theme,
            Font = new Font("Tahoma", 8.5f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
    }

    private static NageBevelButton CreateWindowControlButton(string symbol, Point location, bool isClose)
    {
        return new NageBevelButton
        {
            Text = symbol,
            Location = location,
            Size = new Size(24, 21),
            Theme = isClose ? ButtonTheme.CloseRed : ButtonTheme.SteelDark,
            Font = new Font("Tahoma", 8f, FontStyle.Bold),
            Cursor = Cursors.Hand
        };
    }

    private async Task RefreshServerStatusAsync(bool autoPatchOnStartup = false)
    {
        _probeCts?.Cancel();
        _probeCts = new CancellationTokenSource();
        var token = _probeCts.Token;

        _btnRefresh.Enabled = false;
        _ledGame.SetState(LedChecking, "กำลังตรวจสถานะเซิร์ฟเวอร์เกม...");
        _ledWeb.SetState(LedChecking, "กำลังตรวจสถานะเว็บสมาชิก...");
        _ledShop.SetState(LedChecking, "กำลังตรวจสถานะร้านค้าออฟไลน์...");
        _progressBar.Value = 35;
        _lblFooterStatus.ForeColor = TextCyan;
        _lblFooterStatus.Text = "กำลังเชื่อมต่อเซิร์ฟเวอร์...";

        var webOnline = false;
        try
        {
            var snap = await ServerProbe.CheckAsync(_config, token);
            if (IsDisposed || token.IsCancellationRequested) return;

            webOnline = snap.WebOnline;
            _ledGame.SetState(snap.GameOnline ? LedOnline : LedOffline, snap.GameOnline ? "เซิร์ฟเวอร์เกมออนไลน์" : "เซิร์ฟเวอร์เกมออฟไลน์");
            _ledWeb.SetState(snap.WebOnline ? LedOnline : LedOffline, snap.WebOnline ? "ระบบแพตช์และสมาชิกออนไลน์" : "เว็บสมาชิกออฟไลน์");
            _ledShop.SetState(snap.GatewayOnline ? LedOnline : LedOffline, snap.GatewayOnline ? "ระบบร้านค้าออฟไลน์พร้อมใช้งาน" : "ระบบร้านค้าออฟไลน์ปิดอยู่");

            var ready = snap.GameOnline && snap.WebOnline && snap.GatewayOnline;
            _progressBar.Value = ready ? 100 : (snap.GameOnline ? 68 : 15);
            _lblFooterStatus.Text = ready
                ? $"เซิร์ฟเวอร์ออนไลน์ พร้อมเข้าเล่น  •  อัปเดตล่าสุด {snap.CheckedAtLocal:HH:mm:ss}"
                : (snap.GameOnline
                    ? $"เซิร์ฟเวอร์เกมออนไลน์ (บางบริการเสริมปิดปรับปรุง)  •  {snap.CheckedAtLocal:HH:mm:ss}"
                    : $"ไม่สามารถเชื่อมต่อเซิร์ฟเวอร์ได้ในขณะนี้  •  {snap.CheckedAtLocal:HH:mm:ss}");
        }
        catch (OperationCanceledException)
        {
            return;
        }
        finally
        {
            if (!IsDisposed) _btnRefresh.Enabled = true;
        }

        if (autoPatchOnStartup && webOnline && !string.IsNullOrWhiteSpace(_config.PatchManifestUrl))
        {
            await RunPatchUpdateAsync(silentIfUpToDate: true);
        }
    }

    private void LaunchNormalGame()
    {
        if (_isPatching) return;
        try
        {
            var gameArgs = GameSettingsIni.ResolveNormalGameArgs(_baseDir);
            using var locks = ClientIntegrity.OpenAndVerifyNormalGameForLaunch(
                _baseDir,
                _config,
                _verifiedManifestHashes,
                _lastPatchFailed);
            StartProcessSafe(locks.GameExePath, gameArgs, "เปิดเกมโหมดปกติแล้ว (สามารถกด GAME START เปิดจอที่ 2 เพิ่มได้)");
        }
        catch (Exception ex) when (ex is InvalidOperationException or IOException or UnauthorizedAccessException)
        {
            ShowError(ex.Message);
        }
    }

    private void OpenSettingsDialog()
    {
        using var dlg = new SettingsForm(_baseDir);
        if (dlg.ShowDialog(this) == DialogResult.OK)
        {
            try
            {
                _language = GameSettingsIni.Load(_baseDir).Language;
            }
            catch
            {
                // Keep existing in-memory language
            }
            ApplyLanguageUi();
            _lblFooterStatus.ForeColor = TextCyan;
            _lblFooterStatus.Text = LauncherI18n.Tr(_language,
                "บันทึกการตั้งค่าเกมลงใน nage.ini เรียบร้อยแล้ว",
                "Saved settings to nage.ini",
                "已将设置保存至 nage.ini");
        }
    }

    private void LaunchOfflineShop()
    {
        try
        {
            var shopPath = ClientIntegrity.ResolveSafeLaunchExecutable(_baseDir, _config.OfflineShopExe, nameof(_config.OfflineShopExe));
            var gamePath = ClientIntegrity.ResolveSafeLaunchExecutable(_baseDir, _config.OfflineGameExe, nameof(_config.OfflineGameExe));
            if (!File.Exists(shopPath) || !File.Exists(gamePath))
            {
                ShowError($"ไม่พบไฟล์ร้านค้าออฟไลน์ ({_config.OfflineShopExe} หรือ {_config.OfflineGameExe})");
                return;
            }
            StartProcessSafe(shopPath, "", "เปิดตัวช่วยร้านค้าออฟไลน์แล้ว");
        }
        catch (Exception ex) when (ex is InvalidOperationException or IOException or UnauthorizedAccessException)
        {
            ShowError(ex.Message);
        }
    }

    private void LaunchRegister()
    {
        try
        {
            var regPath = ClientIntegrity.ResolveSafeLaunchExecutable(_baseDir, _config.RegisterExe, nameof(_config.RegisterExe));
            if (!File.Exists(regPath))
            {
                ShowError($"ไม่พบโปรแกรมสมัครสมาชิก: {_config.RegisterExe}");
                return;
            }
            StartProcessSafe(regPath, "", "เปิดหน้าต่างสมัครสมาชิกแล้ว");
        }
        catch (Exception ex) when (ex is InvalidOperationException or IOException or UnauthorizedAccessException)
        {
            ShowError(ex.Message);
        }
    }

    private void OpenGuideFile()
    {
        if (string.IsNullOrWhiteSpace(_config.GuideFile)) return;
        try
        {
            LauncherConfig.ValidateLocalFileName(_config.GuideFile, nameof(_config.GuideFile), [".txt", ".md"]);
            var guidePath = ClientIntegrity.SafeResolveRelativePath(_baseDir, _config.GuideFile);
            if (!File.Exists(guidePath))
            {
                ShowError($"ไม่พบไฟล์คู่มือ: {_config.GuideFile}");
                return;
            }
            var psi = new ProcessStartInfo
            {
                FileName = "notepad.exe",
                WorkingDirectory = _baseDir,
                UseShellExecute = false
            };
            psi.ArgumentList.Add(guidePath);
            Process.Start(psi);
        }
        catch (Exception ex)
        {
            ShowError($"ไม่สามารถเปิดคู่มือได้: {ex.Message}");
        }
    }

    private async Task RunIntegrityCheckAsync()
    {
        _btnVerify.Enabled = false;
        _progressBar.Value = 45;
        _lblFooterStatus.Text = "กำลังตรวจสอบความสมบูรณ์ของไฟล์เกม...";
        try
        {
            var result = await Task.Run(() => ClientIntegrity.VerifyLocalClient(_baseDir, _config, _verifiedManifestHashes));
            if (IsDisposed) return;

            _progressBar.Value = result.Passed ? 100 : 25;
            _lblFooterStatus.Text = result.Passed
                ? "ตรวจสอบไฟล์เกมเรียบร้อย พร้อมเข้าเล่น"
                : "พบไฟล์เกมไม่ครบหรือไม่สมบูรณ์ กรุณาแตกไฟล์แพ็กเกจเกมใหม่";

            var playerMsg = result.Passed
                ? "ตรวจสอบไฟล์เกมครบถ้วนสมบูรณ์ พร้อมเข้าเล่นได้ทันทีครับ"
                : "พบไฟล์เกมบางส่วนไม่ครบหรือไม่ตรงกับเวอร์ชันล่าสุด\nกรุณาดาวน์โหลดและแตกไฟล์แพตช์เกมทับใหม่อีกครั้ง";

            MessageBox.Show(
                this,
                playerMsg,
                result.Passed ? "ตรวจสอบไฟล์เกมเรียบร้อย" : "พบปัญหาไฟล์เกม",
                MessageBoxButtons.OK,
                result.Passed ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
        }
        finally
        {
            if (!IsDisposed) _btnVerify.Enabled = true;
        }
    }

    private async Task RunPatchUpdateAsync(bool silentIfUpToDate = false)
    {
        if (_isPatching) return;
        _isPatching = true;
        if (_btnPatch is not null) _btnPatch.Enabled = false;
        _btnPlayNormal.Enabled = false;
        _btnRefresh.Enabled = false;
        _progressBar.Value = 15;
        _lblFooterStatus.ForeColor = TextCyan;
        try
        {
            var progress = new Progress<PatchProgress>(p =>
            {
                if (!IsDisposed)
                {
                    _lblFooterStatus.ForeColor = TextCyan;
                    _lblFooterStatus.Text = p.Message;
                    _progressBar.Value = p.Percent;
                }
            });
            var res = await ClientIntegrity.ApplyPatchWithProgressAsync(_baseDir, _config, progress);
            if (IsDisposed) return;

            _lastPatchFailed = false;
            if (res.VerifiedFileHashes is not null)
            {
                _verifiedManifestHashes = res.VerifiedFileHashes;
            }
            _progressBar.Value = 100;
            _lblFooterStatus.ForeColor = TextCyan;
            _lblFooterStatus.Text = res.Summary;

            if (res.LauncherRestartRequired)
            {
                MessageBox.Show(this, "อัปเดตตัวเปิดเกมเวอร์ชันใหม่เรียบร้อยแล้ว กำลังเริ่มเปิดใหม่อัตโนมัติ", _config.ServerName, MessageBoxButtons.OK, MessageBoxIcon.Information);
                if (!string.IsNullOrWhiteSpace(Environment.ProcessPath))
                {
                    ClientIntegrity.EnsureNotReparsePoint(Environment.ProcessPath, Path.GetFileName(Environment.ProcessPath));
                    Process.Start(new ProcessStartInfo { FileName = Environment.ProcessPath, WorkingDirectory = _baseDir, UseShellExecute = false });
                }
                Close();
                return;
            }

            if (!silentIfUpToDate || res.UpdatedFiles > 0)
            {
                MessageBox.Show(this, res.Summary, "อัปเดตแพตช์", MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
        }
        catch (Exception ex)
        {
            _lastPatchFailed = true;
            if (!IsDisposed)
            {
                _progressBar.Value = 25;
                _lblFooterStatus.ForeColor = LedChecking;
                _lblFooterStatus.Text = silentIfUpToDate
                    ? "คำเตือน: ตรวจแพตช์อัตโนมัติไม่สำเร็จ (ใบรับรองหรือไฟล์ไม่ผ่านการตรวจ) กรุณากดอัปเดตแพตช์"
                    : "อัปเดตแพตช์ไม่สำเร็จ";
                if (!silentIfUpToDate)
                {
                    ShowError($"อัปเดตแพตช์ไม่สำเร็จ:\n{ex.Message}");
                }
            }
        }
        finally
        {
            _isPatching = false;
            if (!IsDisposed)
            {
                if (_btnPatch is not null) _btnPatch.Enabled = true;
                _btnPlayNormal.Enabled = true;
                _btnRefresh.Enabled = true;
            }
        }
    }

    private void StartProcessSafe(string exePath, string arguments, string successStatus)
    {
        try
        {
            ClientIntegrity.EnsureNotReparsePoint(_baseDir, _baseDir);
            ClientIntegrity.EnsureNotReparsePoint(exePath, Path.GetFileName(exePath));
            Process.Start(new ProcessStartInfo
            {
                FileName = exePath,
                Arguments = arguments,
                WorkingDirectory = _baseDir,
                UseShellExecute = false
            });
            _lblFooterStatus.Text = successStatus;
        }
        catch (Exception ex)
        {
            ShowError($"เปิดโปรแกรมไม่สำเร็จ:\n{ex.Message}");
        }
    }

    private void ShowError(string message)
    {
        MessageBox.Show(this, message, _config.ServerName, MessageBoxButtons.OK, MessageBoxIcon.Error);
    }

    private static Image? LoadEmbeddedImage(string resourceName)
    {
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(resourceName);
        return stream is null ? null : Image.FromStream(stream);
    }

    private static Icon? LoadEmbeddedIcon(string resourceName)
    {
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(resourceName);
        return stream is null ? null : new Icon(stream);
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            _probeCts?.Cancel();
            _probeCts?.Dispose();
            _logoImage?.Dispose();
            _bannerImage?.Dispose();
        }
        base.Dispose(disposing);
    }

    private enum ButtonTheme { SteelTeal, SteelCyan, SteelDark, AmberStart, CloseRed }

    // Authentic 2004 Korean MMO 3D Glossy Metallic Bevel Button
    private sealed class NageBevelButton : Control
    {
        private bool _hover;
        private bool _pressed;

        [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
        public ButtonTheme Theme { get; set; } = ButtonTheme.SteelTeal;
        [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
        public string? SubText { get; set; }

        public NageBevelButton()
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

            var (top, bot, rim, glossAlpha) = Theme switch
            {
                ButtonTheme.AmberStart => _hover
                    ? (Color.FromArgb(255, 174, 46), Color.FromArgb(204, 82, 10), Color.FromArgb(255, 224, 140), 105)
                    : (Color.FromArgb(236, 138, 22), Color.FromArgb(166, 58, 6), Color.FromArgb(255, 198, 102), 85),
                ButtonTheme.SteelCyan => _hover
                    ? (Color.FromArgb(52, 138, 158), Color.FromArgb(24, 72, 86), Color.FromArgb(168, 238, 246), 88)
                    : (Color.FromArgb(36, 104, 122), Color.FromArgb(18, 52, 64), Color.FromArgb(116, 194, 206), 68),
                ButtonTheme.SteelTeal => _hover
                    ? (Color.FromArgb(46, 114, 126), Color.FromArgb(22, 60, 68), Color.FromArgb(156, 226, 234), 80)
                    : (Color.FromArgb(32, 82, 92), Color.FromArgb(16, 42, 49), Color.FromArgb(100, 172, 182), 62),
                ButtonTheme.CloseRed => _hover
                    ? (Color.FromArgb(218, 66, 58), Color.FromArgb(136, 26, 22), Color.FromArgb(255, 174, 168), 80)
                    : (Color.FromArgb(152, 48, 44), Color.FromArgb(92, 22, 20), Color.FromArgb(212, 126, 122), 55),
                _ => _hover
                    ? (Color.FromArgb(46, 78, 86), Color.FromArgb(22, 42, 48), Color.FromArgb(140, 202, 210), 68)
                    : (Color.FromArgb(32, 58, 66), Color.FromArgb(16, 32, 37), Color.FromArgb(88, 140, 150), 50)
            };

            if (!Enabled)
            {
                top = Color.FromArgb(36, 48, 52);
                bot = Color.FromArgb(22, 30, 34);
                rim = Color.FromArgb(72, 92, 98);
                glossAlpha = 25;
            }

            // Outer dark metallic outline + gradient fill
            var fillRect = new Rectangle(1, 1, r.Width - 2, r.Height - 2);
            using (var grad = new LinearGradientBrush(fillRect, _pressed ? bot : top, _pressed ? top : bot, LinearGradientMode.Vertical))
                g.FillRectangle(grad, fillRect);

            // Classic 2004 glass gloss band on top half
            var glossRect = new Rectangle(2, 2, r.Width - 4, Math.Max(4, (r.Height - 4) / 2));
            using (var gloss = new LinearGradientBrush(glossRect, Color.FromArgb(glossAlpha, 255, 255, 255), Color.FromArgb(8, 255, 255, 255), LinearGradientMode.Vertical))
                g.FillRectangle(gloss, glossRect);

            // 3D Metallic Bevel Highlight & Shadow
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

            // Subtle corner tech ticks on larger buttons
            if (r.Height >= 32)
            {
                using var tickBrush = new SolidBrush(Color.FromArgb(150, rim));
                g.FillRectangle(tickBrush, 4, 4, 3, 3);
                g.FillRectangle(tickBrush, r.Width - 7, 4, 3, 3);
            }

            int shift = _pressed ? 1 : 0;
            using var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center };

            if (!string.IsNullOrEmpty(SubText))
            {
                var mainRect = new RectangleF(shift, (r.Height - 54) / 2f + shift, r.Width, 32);
                var subRect = new RectangleF(shift, mainRect.Bottom + 2, r.Width, 20);
                using var sh = new SolidBrush(Color.FromArgb(200, 40, 12, 0));
                using var fg = new SolidBrush(Color.White);
                using var subFont = new Font("Tahoma", 8.25f, FontStyle.Bold);
                using var subBrush = new SolidBrush(Color.FromArgb(255, 245, 212));

                g.DrawString(Text, Font, sh, new RectangleF(mainRect.X + 1, mainRect.Y + 1, mainRect.Width, mainRect.Height), sf);
                g.DrawString(Text, Font, fg, mainRect, sf);
                g.DrawString(SubText, subFont, sh, new RectangleF(subRect.X + 1, subRect.Y + 1, subRect.Width, subRect.Height), sf);
                g.DrawString(SubText, subFont, subBrush, subRect, sf);
            }
            else
            {
                var textRect = new RectangleF(shift, shift, r.Width, r.Height);
                using var sh = new SolidBrush(Color.FromArgb(190, 0, 0, 0));
                using var fg = new SolidBrush(Enabled ? TextBright : TextMuted);
                g.DrawString(Text, Font, sh, new RectangleF(textRect.X + 1, textRect.Y + 1, textRect.Width, textRect.Height), sf);
                g.DrawString(Text, Font, fg, textRect, sf);
            }
        }
    }

    // Authentic 2004 Glowing Glass Hardware LED Bead
    private sealed class LedIndicator : Control
    {
        private readonly string _caption;
        private readonly ToolTip _tip = new();
        private Color _ledColor = LedChecking;

        public LedIndicator(string caption)
        {
            _caption = caption;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.SupportsTransparentBackColor, true);
            BackColor = Color.Transparent;
        }

        public void SetState(Color color, string tooltip)
        {
            _ledColor = color;
            _tip.SetToolTip(this, tooltip);
            Invalidate();
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

            // Bezel socket + glowing glass bead
            using (var bezel = new SolidBrush(Color.FromArgb(8, 18, 20)))
                g.FillEllipse(bezel, 1, 3, 12, 12);
            using (var glow = new SolidBrush(Color.FromArgb(70, _ledColor)))
                g.FillEllipse(glow, 0, 2, 14, 14);
            using (var core = new SolidBrush(_ledColor))
                g.FillEllipse(core, 3, 5, 8, 8);
            using (var spec = new SolidBrush(Color.FromArgb(220, 255, 255, 255)))
                g.FillEllipse(spec, 4, 6, 3, 3);

            using var f = new Font("Tahoma", 7.5f, FontStyle.Bold);
            using var sh = new SolidBrush(Color.FromArgb(190, 0, 0, 0));
            using var fg = new SolidBrush(Color.FromArgb(215, 240, 244));
            g.DrawString(_caption, f, sh, 17, 4);
            g.DrawString(_caption, f, fg, 16, 3);
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing) _tip.Dispose();
            base.Dispose(disposing);
        }
    }

    // Authentic 2004 Segmented Glowing Patcher Progress Bar
    private sealed class SegmentedProgressBar : Control
    {
        private int _value;
        [System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
        public int Value
        {
            get => _value;
            set { _value = Math.Clamp(value, 0, 100); Invalidate(); }
        }

        public SegmentedProgressBar()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            var r = ClientRectangle;

            // Inset dark glass trough
            using (var bg = new SolidBrush(InsetBg))
                g.FillRectangle(bg, r);

            using (var darkPen = new Pen(ChromeDark))
            using (var midPen = new Pen(ChromeMid))
            {
                g.DrawRectangle(midPen, 0, 0, r.Width - 1, r.Height - 1);
                g.DrawRectangle(darkPen, 1, 1, r.Width - 3, r.Height - 3);
            }

            int pad = 4;
            int totalW = r.Width - pad * 2;
            int segCount = 24;
            int gap = 2;
            int segW = Math.Max(4, (totalW - gap * (segCount - 1)) / segCount);
            int litCount = (int)Math.Round(segCount * (_value / 100.0));

            for (int i = 0; i < segCount; i++)
            {
                int sx = pad + i * (segW + gap);
                var segRect = new Rectangle(sx, pad, segW, r.Height - pad * 2);
                if (i < litCount)
                {
                    var topC = _value >= 100 ? Color.FromArgb(128, 250, 206) : Color.FromArgb(100, 224, 240);
                    var botC = _value >= 100 ? Color.FromArgb(26, 166, 128) : Color.FromArgb(24, 128, 152);
                    using var sb = new LinearGradientBrush(segRect, topC, botC, LinearGradientMode.Vertical);
                    g.FillRectangle(sb, segRect);
                }
                else
                {
                    using var dim = new SolidBrush(Color.FromArgb(18, 36, 42));
                    g.FillRectangle(dim, segRect);
                }
            }
        }
    }
}
