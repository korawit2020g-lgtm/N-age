using System.Text.Json.Nodes;

namespace NageOfflineCompanion;

internal interface IRetainedSessionService
{
    Task<JsonNode> StatusAsync(CompanionConfig config, string token, CancellationToken cancellationToken);
    Task CloseAsync(CompanionConfig config, string token, CancellationToken cancellationToken);
}

internal sealed class RetainedService : IRetainedSessionService
{
    public Task<JsonNode> StatusAsync(CompanionConfig config, string token, CancellationToken cancellationToken) =>
        RetainedSessionClient.StatusAsync(config, token, cancellationToken);
    public Task CloseAsync(CompanionConfig config, string token, CancellationToken cancellationToken) =>
        RetainedSessionClient.CloseAsync(config, token, cancellationToken);
}

internal sealed class MainForm : Form
{
    private readonly CompanionConfig config;
    private readonly Func<IBridgeTransport> bridgeFactory;
    private readonly ITokenVault vault;
    private readonly IGameHost game;
    private readonly IRetainedSessionService retainedApi;
    private readonly CancellationTokenSource lifetime = new();
    private IBridgeTransport? bridge;
    private RetainedSession? retained;
    private BridgeView view = new("waiting", false, false, "กดเปิดเกม แล้วตั้งร้านผู้เล่นในเกมตามปกติ");
    private bool busy, vaultProblem, detachRequested, detachedByStatus, disposing, cleanupStarted, cleanupDone;
    // A failure stays visible (in red) until the bridge reports a different
    // message; repeated identical poll updates cannot clobber it.
    private string? failureText, failureViewMessage;
    private static readonly Color NormalText = Color.FromArgb(31, 46, 65), ErrorText = Color.FromArgb(151, 50, 35);
    private readonly Label phase = TextLabel("พร้อมเริ่มชุดทดลอง", 17, true, "OfflineStage");
    private readonly Label message = TextLabel("", 10, false, "OfflineMessage");
    private readonly Label retainedLabel = TextLabel("ยังไม่มีข้อมูลร้านเดิมในเครื่องนี้", 10, false, "OfflineRetained");
    private readonly Label caution = TextLabel("เมื่อปิดร้านเดิมแล้ว ต้องรอ Server บันทึกก่อนเข้าใหม่ หากยังเข้าไม่ได้ ให้รอแล้วลองอีกครั้ง", 9, false, "OfflineCaution");
    private readonly Button launch = ActionButton("เปิดเกมชุดทดลอง", "OfflineLaunch");
    private readonly Button detach = ActionButton("ปิดเกมและฝากร้านบน Server", "OfflineDetach");
    private readonly Button refresh = ActionButton("ตรวจร้านเดิม", "OfflineRefresh");
    private readonly Button closeRetained = ActionButton("ปิดร้านเดิม", "OfflineCloseRetained");
    private readonly ProgressBar progress = new() { Name = "OfflineProgress", Dock = DockStyle.Fill, Height = 5, Style = ProgressBarStyle.Marquee, MarqueeAnimationSpeed = 35, Visible = false };

    internal MainForm(CompanionConfig config, Func<IBridgeTransport> bridgeFactory,
        ITokenVault? tokenVault = null, IGameHost? gameHost = null, IRetainedSessionService? retainedService = null)
    {
        _ = config.GatewayUri();
        this.config = config; this.bridgeFactory = bridgeFactory;
        vault = tokenVault ?? new DpapiTokenVault(); game = gameHost ?? new NativeGameHost(expectedGameSha256: config.EffectiveGameSha256(), expectedIjl11Sha256: config.Ijl11Sha256);
        retainedApi = retainedService ?? new RetainedService();
        Text = "N-AGE • TEST ชุดทดลองร้านออฟไลน์";
        Name = "OfflineCompanionMain"; StartPosition = FormStartPosition.CenterScreen;
        Font = new Font("Leelawadee UI", 10F); BackColor = Color.FromArgb(241, 245, 249);
        ClientSize = new Size(800, 590); MinimumSize = new Size(760, 570);
        BuildLayout();
        launch.Click += async (_, _) => await LaunchAsync();
        detach.Click += async (_, _) => await DetachAsync();
        refresh.Click += async (_, _) => await RefreshRetainedAsync();
        closeRetained.Click += async (_, _) => await CloseRetainedAsync();
        game.Exited += GameExited;
        FormClosing += ClosingGuard;
        try { retained = vault.Load(config); }
        catch (CompanionException ex) { vaultProblem = true; message.Text = ex.Message; }
        UpdateControls();
    }

    private static Label TextLabel(string text, float size, bool bold, string name) => new()
    {
        Text = text, Name = name, AutoSize = true, Dock = DockStyle.Fill,
        Font = new Font("Leelawadee UI", size, bold ? FontStyle.Bold : FontStyle.Regular),
        ForeColor = Color.FromArgb(31, 46, 65), Margin = new Padding(0, 3, 0, 5)
    };
    private static Button ActionButton(string text, string name) => new()
    {
        Text = text, Name = name, Dock = DockStyle.Fill, Height = 45,
        FlatStyle = FlatStyle.Flat, BackColor = Color.White,
        ForeColor = Color.FromArgb(31, 46, 65), Margin = new Padding(4),
        Font = new Font("Leelawadee UI", 10F), UseVisualStyleBackColor = false
    };
    private static TableLayoutPanel Column() => new()
    {
        Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
        ColumnCount = 1, ColumnStyles = { new ColumnStyle(SizeType.Percent, 100) }, Margin = Padding.Empty
    };

    private void BuildLayout()
    {
        var root = Column(); root.Dock = DockStyle.Fill; root.Padding = new Padding(20, 14, 20, 14);
        root.AutoScroll = true; Controls.Add(root);
        var title = TextLabel("TEST / ชุดทดลองร้านออฟไลน์", 19, true, "OfflineTitle");
        title.ForeColor = Color.FromArgb(141, 81, 0); root.Controls.Add(title);
        root.Controls.Add(TextLabel("ร้านผู้เล่นจะใช้ Server เดิมดูแลการขาย ขณะคุณปิดหน้าต่างเกม", 10, false, "OfflineSubtitle"));
        var server = TextLabel("Server: " + config.GatewayUri().Authority, 9, false, "OfflineGateway");
        server.ForeColor = Color.FromArgb(92, 107, 124); root.Controls.Add(server);

        var card = Column(); card.BackColor = Color.White; card.Padding = new Padding(14, 9, 14, 10);
        card.Margin = new Padding(0, 9, 0, 9); card.Controls.Add(phase); card.Controls.Add(message);
        root.Controls.Add(card);
        root.Controls.Add(TextLabel("1  เปิดเกมด้วยปุ่มด้านล่าง\n2  ตั้งร้านผู้เล่นในเกม และรอ Server ยืนยัน\n3  กดฝากร้าน ตัวช่วยจะปิดเฉพาะเกมที่เปิดผ่านตัวช่วยนี้", 10, false, "OfflineSteps"));

        var actions = new TableLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2, RowCount = 2,
            Margin = new Padding(-4, 6, -4, 6),
            ColumnStyles = { new ColumnStyle(SizeType.Percent, 50), new ColumnStyle(SizeType.Percent, 50) },
            RowStyles = { new RowStyle(SizeType.Absolute, 51), new RowStyle(SizeType.Absolute, 51) }
        };
        launch.BackColor = Color.FromArgb(23, 79, 115); launch.ForeColor = Color.White;
        detach.BackColor = Color.FromArgb(29, 108, 91); detach.ForeColor = Color.White;
        actions.Controls.Add(launch, 0, 0); actions.Controls.Add(detach, 1, 0);
        actions.Controls.Add(refresh, 0, 1); actions.Controls.Add(closeRetained, 1, 1);
        root.Controls.Add(actions); root.Controls.Add(retainedLabel);
        caution.ForeColor = Color.FromArgb(125, 76, 16); root.Controls.Add(caution);
        root.Controls.Add(progress);
        var limits = TextLabel("ชุดทดลองนี้ยังไม่ได้ยืนยันการซื้อขายจริงหลังปิด Client\nร้านไม่อยู่ข้ามการเริ่ม Gateway / Server ใหม่ และยังไม่รับประกันการบันทึกเมื่อระบบขัดข้อง", 9, false, "OfflineLimits");
        limits.ForeColor = Color.FromArgb(102, 113, 128); limits.Margin = new Padding(0, 9, 0, 0);
        root.Controls.Add(limits);
    }

    private void UpdateControls()
    {
        if (IsDisposed || disposing) return;
        bool running = game.IsRunning;
        bool confirmed = view.Detached || detachedByStatus;
        phase.Text = confirmed ? "ฝากร้านแล้ว • ปิดตัวช่วยได้" : view.ShopActive ? "Server ยืนยันว่าร้านเปิดอยู่" :
            view.Stage switch
            {
                "connecting" => "กำลังเชื่อม Server",
                "attached" => "เกมเชื่อมต่อแล้ว • รอตั้งร้าน",
                "error" => "ยังยืนยันการเชื่อมต่อไม่ได้",
                "closed" => "การเชื่อมต่อปิดแล้ว",
                _ => running ? "เปิดเกมแล้ว • รอเชื่อมต่อ" : "พร้อมเริ่มชุดทดลอง"
            };
        if (!vaultProblem && !busy)
        {
            if (failureText is not null && view.Message == failureViewMessage)
            { message.Text = failureText; message.ForeColor = ErrorText; }
            else
            { failureText = failureViewMessage = null; message.Text = view.Message; message.ForeColor = NormalText; }
        }
        launch.Enabled = !busy && !running && retained is null && !vaultProblem;
        detach.Enabled = !busy && running && bridge is not null && view.ShopActive && !confirmed && !vaultProblem;
        refresh.Enabled = !busy && retained is not null;
        closeRetained.Enabled = !busy && retained is not null && !running;
        launch.BackColor = launch.Enabled ? Color.FromArgb(23, 79, 115) : Color.FromArgb(224, 230, 236);
        launch.ForeColor = launch.Enabled ? Color.White : Color.FromArgb(91, 103, 116);
        detach.BackColor = detach.Enabled ? Color.FromArgb(29, 108, 91) : Color.FromArgb(224, 230, 236);
        detach.ForeColor = detach.Enabled ? Color.White : Color.FromArgb(91, 103, 116);
        retainedLabel.Text = retained is null ? "ยังไม่มีข้อมูลร้านเดิมในเครื่องนี้" : confirmed ?
            "เก็บสิทธิ์ควบคุมร้านไว้กับบัญชี Windows นี้แล้ว ใช้ “ปิดร้านเดิม” ก่อนเข้าใหม่" :
            "มีสิทธิ์ควบคุมเซสชันร้านในเครื่องนี้ • กด “ตรวจร้านเดิม” เพื่อยืนยันสถานะ";
        progress.Visible = busy;
    }

    private void BridgeChanged(BridgeView next)
    {
        if (IsDisposed || disposing) return;
        if (InvokeRequired)
        {
            try { BeginInvoke(() => BridgeChanged(next)); } catch (InvalidOperationException) { }
            return;
        }
        view = next; UpdateControls();
    }
    private void GameExited()
    {
        if (IsDisposed || disposing) return;
        try { BeginInvoke(UpdateControls); } catch (InvalidOperationException) { }
    }
    private void ShowFailure(Exception error)
    {
        // Only our own fixed Thai messages reach the UI. Raw .NET exception
        // text (including IOException, TimeoutException and JSON shape errors) never does.
        string text = error switch
        {
            CompanionException or BridgeStateException or SessionUnavailableException or GatewayProtocolException => error.Message,
            TimeoutException => "Server ใช้เวลาตอบกลับนานเกินกำหนด กรุณาตรวจการเชื่อมต่อและลองใหม่",
            IOException => "การสื่อสารกับ Gateway ขัดข้อง กรุณาตรวจการเชื่อมต่อและลองใหม่",
            _ => "ทำรายการชุดทดลองไม่สำเร็จ กรุณาตรวจการเชื่อมต่อและลองใหม่"
        };
        ShowError(text);
    }
    private void ShowError(string text)
    {
        if (IsDisposed || disposing) return;
        failureText = new string(text.Where(c => !char.IsControl(c) || c == '\n').Take(450).ToArray());
        failureViewMessage = view.Message;
        message.Text = failureText;
        message.ForeColor = ErrorText;
    }
    private async Task Operation(Func<Task> action)
    {
        if (busy || disposing) return;
        busy = true; failureText = failureViewMessage = null; message.ForeColor = NormalText; UpdateControls();
        Exception? failure = null;
        try { await action(); }
        catch (Exception ex) { failure = ex; }
        finally { busy = false; UpdateControls(); }
        if (failure is not null) ShowFailure(failure);
    }

    internal Task LaunchAsync() => Operation(async () =>
    {
        if (game.IsRunning || retained is not null || vaultProblem)
            throw new CompanionException("ปิดร้านเดิมและตรวจสถานะให้เรียบร้อยก่อนเปิดเกมใหม่");
        if (bridge is not null) { bridge.Changed -= BridgeChanged; await bridge.DisposeAsync(); }
        bridge = bridgeFactory(); bridge.Changed += BridgeChanged;
        detachRequested = false; detachedByStatus = false; view = bridge.State;
        try
        {
            await bridge.StartAsync(lifetime.Token);
            game.Start();
            bridge.SetExpectedProcessId(game.ProcessId);
        }
        catch
        {
            bridge.Changed -= BridgeChanged; await bridge.DisposeAsync(); bridge = null;
            throw;
        }
    });

    internal Task DetachAsync() => Operation(async () =>
    {
        if (bridge is null || !game.IsRunning || !view.ShopActive || view.Detached)
            throw new CompanionException("ต้องตั้งร้านในเกมและรอ Server ยืนยันก่อนฝากร้าน");
        string token = bridge.SessionToken ?? throw new CompanionException("ยังไม่ได้รับสิทธิ์ควบคุมเซสชันร้าน");
        // Save BEFORE the request: an accepted request with a lost ACK must
        // remain recoverable. Stored token alone does not claim shop-active.
        vault.Save(config, token);
        retained = new RetainedSession(config.GatewayUri().GetLeftPart(UriPartial.Authority), token, DateTimeOffset.UtcNow, config.CertificateSha256);
        detachRequested = true;
        message.Text = "กำลังรอ Server ยืนยันฝากร้าน ยังไม่ปิดเกมจนกว่าจะยืนยันสำเร็จ";
        try { await bridge.DetachAsync(lifetime.Token); }
        catch (DetachRejectedException)
        {
            // Definitive refusal: nothing is retained on the Gateway, so the
            // pre-saved capability must not lock the launch button forever.
            vault.Clear(); retained = null; detachRequested = false;
            view = new("attached", false, false, "Server ยังไม่ยืนยันว่าร้านเปิดอยู่ จึงยังไม่ฝากร้าน ตั้งร้านในเกมแล้วลองอีกครั้ง");
            throw;
        }
        catch
        {
            view = new("error", false, false, "ยังยืนยันฝากร้านไม่ได้ เกมจึงยังไม่ถูกปิด กด “ตรวจร้านเดิม” ก่อนทำรายการต่อ");
            throw;
        }
        if (!bridge.State.Detached) throw new CompanionException("Server ยังไม่ได้ยืนยันคงร้าน จึงไม่ปิดเกม");
        view = bridge.State; game.StopOwned();
    });

    internal Task RefreshRetainedAsync() => Operation(async () =>
    {
        var saved = retained ?? throw new CompanionException("ไม่มีข้อมูลร้านเดิมในเครื่องนี้");
        JsonNode status;
        try { status = await retainedApi.StatusAsync(config, saved.Token, lifetime.Token); }
        catch (SessionUnavailableException)
        {
            vault.Clear(); retained = null; detachedByStatus = false;
            view = new("closed", false, false, "Server ไม่พบเซสชันร้านเดิมแล้ว โปรดรอการบันทึกของเกมก่อนเข้าใหม่");
            return;
        }
        string? stage = GatewayJson.Text(status, "state");
        bool active = GatewayJson.Flag(status, "shopActive") == true;
        if (stage == "closed")
        {
            vault.Clear(); retained = null; detachedByStatus = false;
            view = new("closed", false, false, ClosedSessionMessage(status));
        }
        else if (stage == "detached")
        {
            detachedByStatus = true;
            view = new("detached", active, true, active ? "Server ยืนยันว่าร้านยังเปิดอยู่" : "Server ยังเก็บเซสชันร้านอยู่ แต่ร้านไม่ได้อยู่ในสถานะเปิด");
            // A prior explicit detach intent plus an authoritative status can
            // resolve a lost acknowledgement; never kill an unrelated process.
            if (detachRequested && game.IsRunning && bridge?.SessionToken == saved.Token) game.StopOwned();
        }
        else if (stage == "attached")
            view = new("attached", active, false, "เซสชันยังเชื่อมกับเกมอยู่ ยังไม่ได้ยืนยันฝากร้านออฟไลน์");
        else throw new CompanionException("Server ส่งสถานะร้านที่ไม่รู้จัก จึงยังไม่เปลี่ยนสถานะในเครื่องนี้");
    });

    internal static string ClosedSessionMessage(JsonNode status)
    {
        string? reason = status["closeReason"] is JsonValue value && value.TryGetValue<string>(out var code)
            ? code : null;
        // Only fixed reason codes may enter the UI. Never display arbitrary server text,
        // tokens, exceptions or packet contents as a diagnostic.
        string? description = reason switch
        {
            "upstream-eof" => "Server เกมปิดการเชื่อมต่อร้านแล้ว",
            "socket-exception" => "การเชื่อมต่อระหว่าง Gateway กับ Server เกมขัดข้อง",
            "native-frame-invalid" => "ข้อมูลการเชื่อมต่อเกมไม่ตรงรูปแบบ Gateway จึงปิดเซสชันร้าน",
            "shop-close-ack" => "Server เกมยืนยันปิดร้านแล้ว",
            "unexpected-client-disconnect" => "เกมขาดการเชื่อมต่อก่อนยืนยันฝากร้าน",
            "explicit-owner-close" => "ได้รับคำสั่งปิดร้านจากเจ้าของแล้ว",
            "gateway-stopping" => "Gateway หยุดทำงาน จึงปิดการเชื่อมต่อร้าน",
            "client-protocol-error" => "ข้อมูลจากตัวช่วยไม่ตรงรูปแบบ Gateway จึงปิดเซสชันร้าน",
            "client-idle-timeout" => "ตัวช่วยไม่ส่งข้อมูลภายในเวลาที่กำหนด Gateway จึงปิดเซสชัน",
            "retained-duration-expired" => "ร้านออฟไลน์ครบระยะเวลาสูงสุดที่กำหนด Gateway จึงปิดเซสชันร้าน",
            "write-timeout" => "การส่งข้อมูลกับ Gateway หมดเวลาจึงปิดเซสชันร้าน",
            "attached-idle-timeout" => "ไม่มีข้อมูลจากเกมเป็นเวลานาน Gateway จึงปิดเซสชัน",
            "attached-duration-expired" => "เซสชันเกมเปิดเกินระยะเวลาสูงสุดที่กำหนด Gateway จึงปิดเซสชัน",
            "client-rate-limit" => "ปริมาณข้อมูลจากเกมเกินขีดจำกัด Gateway จึงปิดเซสชัน",
            _ => null
        };
        string message = description is null ? "ปิดเซสชันร้านแล้ว" : $"{description} [{reason}]";
        return message + " โปรดรอ Server บันทึกก่อนเข้าเกมใหม่";
    }

    internal Task CloseRetainedAsync() => Operation(async () =>
    {
        if (game.IsRunning) throw new CompanionException("ปิดหน้าต่างเกมที่ตัวช่วยเปิดก่อนปิดร้านเดิม");
        var saved = retained ?? throw new CompanionException("ไม่มีข้อมูลร้านเดิมในเครื่องนี้");
        try { await retainedApi.CloseAsync(config, saved.Token, lifetime.Token); }
        catch (SessionUnavailableException) { /* Already absent is safe to clear locally. */ }
        vault.Clear(); retained = null; detachedByStatus = false;
        view = new("closed", false, false, "ส่งคำสั่งปิดการเชื่อมต่อร้านแล้ว โปรดรอ Server บันทึกก่อนเข้าใหม่ หากยังเข้าไม่ได้ ให้รอแล้วลองอีกครั้ง");
    });

    private async void ClosingGuard(object? sender, FormClosingEventArgs e)
    {
        if (cleanupDone) return;
        if (e.CloseReason == CloseReason.UserClosing && (busy || game.IsRunning))
        {
            e.Cancel = true;
            ShowError(busy ? "กำลังรอผลจาก Server กรุณารอให้รายการเสร็จก่อนปิดตัวช่วย" :
                "เกมกำลังใช้ตัวช่วยนี้ กรุณาฝากร้านให้ Server ยืนยัน หรือปิดหน้าต่างเกมก่อนปิดตัวช่วย");
            return;
        }
        // Asynchronous cleanup cannot run inside FormClosed (the form would be
        // gone before it finishes). Cancel this close, await cleanup, then close.
        e.Cancel = true;
        if (cleanupStarted) return;
        cleanupStarted = true;
        try { await CleanupAsync(); }
        catch { /* Cleanup is best-effort; never crash the UI thread. */ }
        finally
        {
            cleanupDone = true;
            try { if (!IsDisposed) BeginInvoke(Close); } catch (InvalidOperationException) { }
        }
    }

    private async Task CleanupAsync()
    {
        if (disposing) return; disposing = true;
        lifetime.Cancel(); game.Exited -= GameExited;
        if (bridge is not null) { bridge.Changed -= BridgeChanged; await bridge.DisposeAsync(); }
        game.Dispose(); lifetime.Dispose();
    }
}
