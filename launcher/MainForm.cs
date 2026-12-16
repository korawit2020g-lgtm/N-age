using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.Reflection;

namespace Nage9Launcher;

internal sealed class MainForm : Form
{
    private static readonly Color BgDark = Color.FromArgb(11, 18, 32);
    private static readonly Color CardBg = Color.FromArgb(19, 31, 54);
    private static readonly Color CardBorder = Color.FromArgb(36, 56, 88);
    private static readonly Color AccentOrange = Color.FromArgb(242, 100, 25);
    private static readonly Color AccentOrangeHover = Color.FromArgb(255, 124, 48);
    private static readonly Color AccentBlue = Color.FromArgb(30, 120, 214);
    private static readonly Color AccentBlueHover = Color.FromArgb(46, 140, 236);
    private static readonly Color AccentTeal = Color.FromArgb(17, 138, 126);
    private static readonly Color AccentTealHover = Color.FromArgb(24, 164, 150);
    private static readonly Color MutedText = Color.FromArgb(159, 179, 209);
    private static readonly Color OnlineGreen = Color.FromArgb(46, 204, 113);
    private static readonly Color OfflineRed = Color.FromArgb(231, 76, 60);
    private static readonly Color CheckingAmber = Color.FromArgb(243, 156, 18);

    private readonly string _baseDir;
    private readonly LauncherConfig _config;
    private readonly Image? _logoImage;

    private readonly Label _lblGameStatus;
    private readonly Label _lblWebStatus;
    private readonly Label _lblGatewayStatus;
    private readonly Label _lblFooterStatus;
    private readonly Button _btnRefresh;
    private readonly Button _btnVerify;
    private readonly Button? _btnPatch;
    private CancellationTokenSource? _probeCts;

    public MainForm(string baseDir, LauncherConfig config)
    {
        _baseDir = baseDir;
        _config = config;
        _logoImage = LoadEmbeddedImage("Nage9Launcher.Assets.Logo.png");

        Text = $"{_config.ServerName} — Launcher";
        ClientSize = new Size(740, 500);
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        BackColor = BgDark;
        ForeColor = Color.White;
        Font = new Font("Segoe UI", 9.5f, FontStyle.Regular);
        DoubleBuffered = true;

        var appIcon = LoadEmbeddedIcon("Nage9Launcher.Assets.App.ico");
        if (appIcon is not null) Icon = appIcon;

        // 1. Header Banner
        var header = new Panel
        {
            Location = new Point(0, 0),
            Size = new Size(740, 116),
            BackColor = Color.FromArgb(16, 27, 48)
        };
        header.Paint += (_, e) =>
        {
            using var brush = new LinearGradientBrush(
                header.ClientRectangle,
                Color.FromArgb(14, 24, 44),
                Color.FromArgb(24, 39, 68),
                LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(brush, header.ClientRectangle);
            using var accentBrush = new LinearGradientBrush(
                new Rectangle(0, header.Height - 3, header.Width, 3),
                AccentOrange,
                AccentBlue,
                LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(accentBrush, 0, header.Height - 3, header.Width, 3);
        };

        var picLogo = new PictureBox
        {
            Location = new Point(22, 13),
            Size = new Size(88, 88),
            BackColor = Color.Transparent,
            SizeMode = PictureBoxSizeMode.Zoom,
            Image = _logoImage
        };
        header.Controls.Add(picLogo);

        var lblTitle = new Label
        {
            Text = _config.ServerName,
            Location = new Point(124, 20),
            Size = new Size(440, 38),
            Font = new Font("Segoe UI", 19f, FontStyle.Bold),
            ForeColor = Color.White,
            BackColor = Color.Transparent
        };
        header.Controls.Add(lblTitle);

        var lblSub = new Label
        {
            Text = _config.ServerSubtitle,
            Location = new Point(126, 62),
            Size = new Size(420, 26),
            Font = new Font("Segoe UI", 10f, FontStyle.Regular),
            ForeColor = MutedText,
            BackColor = Color.Transparent
        };
        header.Controls.Add(lblSub);

        var lblHostBadge = new Label
        {
            Text = $"Server: {_config.ServerHost}",
            Location = new Point(544, 24),
            Size = new Size(174, 28),
            TextAlign = ContentAlignment.MiddleCenter,
            Font = new Font("Segoe UI", 9f, FontStyle.Bold),
            ForeColor = Color.FromArgb(220, 232, 250),
            BackColor = Color.FromArgb(28, 45, 76)
        };
        header.Controls.Add(lblHostBadge);

        var lblVer = new Label
        {
            Text = $"Launcher v{Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "1.0.0"}",
            Location = new Point(544, 60),
            Size = new Size(174, 22),
            TextAlign = ContentAlignment.MiddleRight,
            Font = new Font("Segoe UI", 8.5f, FontStyle.Regular),
            ForeColor = MutedText,
            BackColor = Color.Transparent
        };
        header.Controls.Add(lblVer);
        Controls.Add(header);

        // 2. Live Status Cards (3 columns)
        (_lblGameStatus, var cardGame) = CreateStatusCard("เซิร์ฟเวอร์เกม (100 / 300)", new Point(22, 132), 222);
        (_lblWebStatus, var cardWeb) = CreateStatusCard("ระบบสมัครสมาชิก (8443)", new Point(259, 132), 222);
        (_lblGatewayStatus, var cardGw) = CreateStatusCard("ร้านค้าออฟไลน์ (8444)", new Point(496, 132), 222);
        Controls.Add(cardGame);
        Controls.Add(cardWeb);
        Controls.Add(cardGw);

        // 3. Announcement Card
        var cardNotice = new Panel
        {
            Location = new Point(22, 206),
            Size = new Size(696, 86),
            BackColor = Color.FromArgb(16, 26, 46)
        };
        cardNotice.Paint += (_, e) =>
        {
            using var pen = new Pen(CardBorder);
            e.Graphics.DrawRectangle(pen, 0, 0, cardNotice.Width - 1, cardNotice.Height - 1);
            using var bar = new SolidBrush(AccentBlue);
            e.Graphics.FillRectangle(bar, 0, 0, 4, cardNotice.Height);
        };
        var lblNoticeTitle = new Label
        {
            Text = "ประกาศและคำแนะนำการเข้าเล่น",
            Location = new Point(16, 10),
            Size = new Size(320, 22),
            Font = new Font("Segoe UI", 9.5f, FontStyle.Bold),
            ForeColor = Color.FromArgb(120, 188, 255),
            BackColor = Color.Transparent
        };
        var lblNoticeBody = new Label
        {
            Text = _config.Announcement,
            Location = new Point(16, 34),
            Size = new Size(666, 44),
            Font = new Font("Segoe UI", 9f, FontStyle.Regular),
            ForeColor = Color.FromArgb(222, 232, 245),
            BackColor = Color.Transparent
        };
        cardNotice.Controls.Add(lblNoticeTitle);
        cardNotice.Controls.Add(lblNoticeBody);
        Controls.Add(cardNotice);

        // 4. Primary & Secondary Action Buttons
        var btnPlayNormal = CreateStyledButton(
            "เข้าเกม (โหมดปกติ)\nเล่นปกติ • เปิดหลายจอได้",
            new Point(22, 308),
            new Size(342, 104),
            AccentOrange,
            AccentOrangeHover,
            new Font("Segoe UI", 12.5f, FontStyle.Bold));
        btnPlayNormal.Name = "btnPlayNormal";
        btnPlayNormal.Click += (_, _) => LaunchNormalGame();
        Controls.Add(btnPlayNormal);

        var btnOfflineShop = CreateStyledButton(
            "เปิดร้านค้าออฟไลน์  (ฝากร้านปิดจอได้)",
            new Point(378, 308),
            new Size(340, 48),
            AccentBlue,
            AccentBlueHover,
            new Font("Segoe UI", 10.5f, FontStyle.Bold));
        btnOfflineShop.Name = "btnOfflineShop";
        btnOfflineShop.Click += (_, _) => LaunchOfflineShop();
        Controls.Add(btnOfflineShop);

        var btnRegister = CreateStyledButton(
            "สมัครสมาชิกใหม่",
            new Point(378, 364),
            new Size(166, 48),
            AccentTeal,
            AccentTealHover,
            new Font("Segoe UI", 10f, FontStyle.Bold));
        btnRegister.Name = "btnRegister";
        btnRegister.Click += (_, _) => LaunchRegister();
        Controls.Add(btnRegister);

        var btnMemberPortal = CreateStyledButton(
            "เติมเงิน / เว็บมอลล์",
            new Point(552, 364),
            new Size(166, 48),
            Color.FromArgb(139, 92, 246),
            Color.FromArgb(158, 115, 255),
            new Font("Segoe UI", 10f, FontStyle.Bold));
        btnMemberPortal.Name = "btnMemberPortal";
        btnMemberPortal.Click += (_, _) => OpenMemberPortal();
        Controls.Add(btnMemberPortal);

        // 5. Bottom Utility Bar
        var footerBar = new Panel
        {
            Location = new Point(0, 434),
            Size = new Size(740, 66),
            BackColor = Color.FromArgb(14, 22, 38)
        };
        footerBar.Paint += (_, e) =>
        {
            using var pen = new Pen(CardBorder);
            e.Graphics.DrawLine(pen, 0, 0, footerBar.Width, 0);
        };

        _lblFooterStatus = new Label
        {
            Text = "กำลังตรวจสอบสถานะเซิร์ฟเวอร์...",
            Location = new Point(22, 20),
            Size = new Size(345, 26),
            Font = new Font("Segoe UI", 9f, FontStyle.Regular),
            ForeColor = MutedText,
            BackColor = Color.Transparent,
            AutoEllipsis = true
        };
        footerBar.Controls.Add(_lblFooterStatus);

        int rightX = 718;
        _btnRefresh = CreateFooterButton("รีเฟรช", new Size(76, 32));
        rightX -= _btnRefresh.Width;
        _btnRefresh.Location = new Point(rightX, 17);
        _btnRefresh.Click += async (_, _) => await RefreshServerStatusAsync();
        footerBar.Controls.Add(_btnRefresh);

        var btnGuide = CreateFooterButton("คู่มือ", new Size(72, 32));
        rightX -= (btnGuide.Width + 8);
        btnGuide.Location = new Point(rightX, 17);
        btnGuide.Click += (_, _) => OpenGuideFile();
        footerBar.Controls.Add(btnGuide);

        _btnVerify = CreateFooterButton("ตรวจไฟล์เกม", new Size(102, 32));
        rightX -= (_btnVerify.Width + 8);
        _btnVerify.Location = new Point(rightX, 17);
        _btnVerify.Click += async (_, _) => await RunIntegrityCheckAsync();
        footerBar.Controls.Add(_btnVerify);

        if (!string.IsNullOrWhiteSpace(_config.PatchManifestUrl))
        {
            _btnPatch = CreateFooterButton("อัปเดตแพตช์", new Size(98, 32));
            rightX -= (_btnPatch.Width + 8);
            _btnPatch.Location = new Point(rightX, 17);
            _btnPatch.Click += async (_, _) => await RunPatchUpdateAsync();
            footerBar.Controls.Add(_btnPatch);
        }

        Controls.Add(footerBar);

        Shown += async (_, _) => await RefreshServerStatusAsync();
        FormClosing += (_, _) => _probeCts?.Cancel();
    }

    private (Label StatusLabel, Panel Card) CreateStatusCard(string title, Point location, int width)
    {
        var card = new Panel
        {
            Location = location,
            Size = new Size(width, 60),
            BackColor = CardBg
        };
        card.Paint += (_, e) =>
        {
            using var pen = new Pen(CardBorder);
            e.Graphics.DrawRectangle(pen, 0, 0, card.Width - 1, card.Height - 1);
        };
        var lblHeading = new Label
        {
            Text = title,
            Location = new Point(12, 8),
            Size = new Size(width - 24, 20),
            Font = new Font("Segoe UI", 8.5f, FontStyle.Regular),
            ForeColor = MutedText,
            BackColor = Color.Transparent
        };
        var lblStatus = new Label
        {
            Text = "● กำลังตรวจสอบ...",
            Location = new Point(12, 30),
            Size = new Size(width - 24, 22),
            Font = new Font("Segoe UI", 10f, FontStyle.Bold),
            ForeColor = CheckingAmber,
            BackColor = Color.Transparent
        };
        card.Controls.Add(lblHeading);
        card.Controls.Add(lblStatus);
        return (lblStatus, card);
    }

    private static Button CreateStyledButton(string text, Point location, Size size, Color normal, Color hover, Font font)
    {
        var btn = new Button
        {
            Text = text,
            Location = location,
            Size = size,
            FlatStyle = FlatStyle.Flat,
            BackColor = normal,
            ForeColor = Color.White,
            Font = font,
            Cursor = Cursors.Hand,
            TextAlign = ContentAlignment.MiddleCenter
        };
        btn.FlatAppearance.BorderSize = 0;
        btn.FlatAppearance.MouseOverBackColor = hover;
        btn.FlatAppearance.MouseDownBackColor = normal;
        return btn;
    }

    private static Button CreateFooterButton(string text, Size size)
    {
        var btn = new Button
        {
            Text = text,
            Size = size,
            FlatStyle = FlatStyle.Flat,
            BackColor = Color.FromArgb(26, 40, 68),
            ForeColor = Color.FromArgb(224, 234, 248),
            Font = new Font("Segoe UI", 8.8f, FontStyle.Regular),
            Cursor = Cursors.Hand
        };
        btn.FlatAppearance.BorderColor = CardBorder;
        btn.FlatAppearance.BorderSize = 1;
        btn.FlatAppearance.MouseOverBackColor = Color.FromArgb(38, 58, 94);
        return btn;
    }

    private static void SetPill(Label label, bool online)
    {
        label.Text = online ? "● ออนไลน์" : "● ออฟไลน์";
        label.ForeColor = online ? OnlineGreen : OfflineRed;
    }

    private async Task RefreshServerStatusAsync()
    {
        _probeCts?.Cancel();
        _probeCts = new CancellationTokenSource();
        var token = _probeCts.Token;

        _btnRefresh.Enabled = false;
        _lblGameStatus.Text = "● กำลังตรวจสอบ...";
        _lblGameStatus.ForeColor = CheckingAmber;
        _lblWebStatus.Text = "● กำลังตรวจสอบ...";
        _lblWebStatus.ForeColor = CheckingAmber;
        _lblGatewayStatus.Text = "● กำลังตรวจสอบ...";
        _lblGatewayStatus.ForeColor = CheckingAmber;
        _lblFooterStatus.Text = $"กำลังเช็กสถานะ {_config.ServerHost}...";

        try
        {
            var snap = await ServerProbe.CheckAsync(_config, token);
            if (IsDisposed || token.IsCancellationRequested) return;

            SetPill(_lblGameStatus, snap.GameOnline);
            SetPill(_lblWebStatus, snap.WebOnline);
            SetPill(_lblGatewayStatus, snap.GatewayOnline);

            var ready = snap.GameOnline && snap.WebOnline && snap.GatewayOnline;
            _lblFooterStatus.Text = ready
                ? $"พร้อมเข้าเล่น ({snap.LatencyMs} ms) • ตรวจล่าสุด {snap.CheckedAtLocal:HH:mm:ss}"
                : $"บางบริการออฟไลน์ • ตรวจล่าสุด {snap.CheckedAtLocal:HH:mm:ss}";
        }
        catch (OperationCanceledException)
        {
        }
        finally
        {
            if (!IsDisposed) _btnRefresh.Enabled = true;
        }
    }

    private void LaunchNormalGame()
    {
        var path = Path.Combine(_baseDir, _config.NormalGameExe);
        if (!File.Exists(path))
        {
            ShowError($"ไม่พบไฟล์ตัวเกมโหมดปกติ: {_config.NormalGameExe}\nกรุณาแตกไฟล์แพ็กเกจเกมให้ครบก่อนเข้าเล่น");
            return;
        }
        StartProcessSafe(path, _config.NormalGameArgs, "เปิดเกมโหมดปกติแล้ว (สามารถเปิดจอที่ 2 เพิ่มได้)");
    }

    private void LaunchOfflineShop()
    {
        var shopPath = Path.Combine(_baseDir, _config.OfflineShopExe);
        var gamePath = Path.Combine(_baseDir, _config.OfflineGameExe);
        if (!File.Exists(shopPath) || !File.Exists(gamePath))
        {
            ShowError($"ไม่พบไฟล์ร้านค้าออฟไลน์ ({_config.OfflineShopExe} หรือ {_config.OfflineGameExe})");
            return;
        }
        StartProcessSafe(shopPath, "", "เปิดตัวช่วยร้านค้าออฟไลน์แล้ว");
    }

    private void LaunchRegister()
    {
        var regPath = Path.Combine(_baseDir, _config.RegisterExe);
        if (!File.Exists(regPath))
        {
            ShowError($"ไม่พบโปรแกรมสมัครสมาชิก: {_config.RegisterExe}");
            return;
        }
        StartProcessSafe(regPath, "", "เปิดหน้าต่างสมัครสมาชิกแล้ว");
    }

    private void OpenMemberPortal()
    {
        var target = !string.IsNullOrWhiteSpace(_config.WebsiteUrl)
            ? _config.WebsiteUrl.Trim()
            : (!string.IsNullOrWhiteSpace(_config.WebUrl) ? _config.WebUrl.TrimEnd('/') + "/member" : "");
        if (string.IsNullOrWhiteSpace(target))
        {
            ShowError("ยังไม่ได้ตั้งค่าลิงก์หน้าสมาชิก/เติมเงินใน Nage9-Launcher.json");
            return;
        }
        try
        {
            Process.Start(new ProcessStartInfo { FileName = target, UseShellExecute = true });
            _lblFooterStatus.Text = "เปิดหน้าเติมเงิน / โปรโมชั่นสะสม & เว็บมอลล์ในเบราว์เซอร์แล้ว";
        }
        catch (Exception ex)
        {
            ShowError($"ไม่สามารถเปิดเว็บสมาชิกได้: {ex.Message}");
        }
    }

    private void OpenGuideFile()
    {
        if (string.IsNullOrWhiteSpace(_config.GuideFile)) return;
        var guidePath = Path.Combine(_baseDir, _config.GuideFile);
        if (!File.Exists(guidePath))
        {
            ShowError($"ไม่พบไฟล์คู่มือ: {_config.GuideFile}");
            return;
        }
        try
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = guidePath,
                WorkingDirectory = _baseDir,
                UseShellExecute = true
            });
        }
        catch (Exception ex)
        {
            ShowError($"ไม่สามารถเปิดคู่มือได้: {ex.Message}");
        }
    }

    private async Task RunIntegrityCheckAsync()
    {
        _btnVerify.Enabled = false;
        _lblFooterStatus.Text = "กำลังตรวจสอบความสมบูรณ์ไฟล์เกม (SHA-256)...";
        try
        {
            var result = await Task.Run(() => ClientIntegrity.VerifyLocalClient(_baseDir, _config));
            if (IsDisposed) return;

            _lblFooterStatus.Text = result.Passed
                ? "ตรวจไฟล์เกมผ่านครบถ้วน พร้อมใช้งาน"
                : "พบไฟล์ไม่ครบหรือไม่ตรง กรุณาตรวจสอบรายละเอียด";

            MessageBox.Show(
                this,
                string.Join(Environment.NewLine, result.Messages),
                result.Passed ? "ตรวจไฟล์เกมผ่านครบถ้วน" : "พบปัญหาไฟล์เกม",
                MessageBoxButtons.OK,
                result.Passed ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
        }
        finally
        {
            if (!IsDisposed) _btnVerify.Enabled = true;
        }
    }

    private async Task RunPatchUpdateAsync()
    {
        if (_btnPatch is null) return;
        _btnPatch.Enabled = false;
        try
        {
            var progress = new Progress<string>(msg =>
            {
                if (!IsDisposed) _lblFooterStatus.Text = msg;
            });
            var res = await ClientIntegrity.ApplyPatchFromManifestAsync(_baseDir, _config, progress);
            if (IsDisposed) return;
            _lblFooterStatus.Text = res.Summary;
            MessageBox.Show(this, res.Summary, "อัปเดตแพตช์", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        catch (Exception ex)
        {
            if (!IsDisposed)
            {
                _lblFooterStatus.Text = "อัปเดตแพตช์ไม่สำเร็จ";
                ShowError($"อัปเดตแพตช์ไม่สำเร็จ:\n{ex.Message}");
            }
        }
        finally
        {
            if (!IsDisposed) _btnPatch.Enabled = true;
        }
    }

    private void StartProcessSafe(string exePath, string arguments, string successStatus)
    {
        try
        {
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
        }
        base.Dispose(disposing);
    }
}
