namespace NageRegister;

internal static class Program
{
    private static GameOwner? activeGame;

    // Re-enables the native game window on every exit path we can observe (normal exit,
    // UI-thread exception, background-thread crash, process exit). A hard kill
    // (TerminateProcess) cannot be intercepted by any managed handler.
    private static void RestoreGame()
    {
        try { Interlocked.Exchange(ref activeGame, null)?.Dispose(); } catch { }
    }

    [STAThread]
    private static void Main()
    {
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (_, _) =>
        {
            RestoreGame();
            try { MessageBox.Show("แบบฟอร์มสมัครสมาชิกเกิดข้อผิดพลาดและจะปิดลง หน้าต่างเกมถูกปลดล็อกแล้ว", "สมัครสมาชิก N-AGE", MessageBoxButtons.OK, MessageBoxIcon.Warning); } catch { }
            Application.Exit();
        };
        AppDomain.CurrentDomain.UnhandledException += (_, _) => RestoreGame();
        AppDomain.CurrentDomain.ProcessExit += (_, _) => RestoreGame();
        ApplicationConfiguration.Initialize();
        try
        {
            var config = RegistrationConfig.LoadEmbedded();
            using var client = new RegistrationClient(config);
            using var form = new RegistrationForm(client);
            using var game = GameOwner.Find();
            if (game is null) { form.StartPosition = FormStartPosition.CenterScreen; Application.Run(form); }
            else
            {
                // The finally/Dispose path re-enables this exact native game window; the
                // crash handlers above do the same if the finally block never runs.
                activeGame = game;
                try { game.Disable(); form.ShowDialog(game); }
                finally { RestoreGame(); }
            }
        }
        catch (RegistrationException e)
        { RestoreGame(); MessageBox.Show(e.Message, "สมัครสมาชิก N-AGE", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
        catch (Exception)
        { RestoreGame(); MessageBox.Show("เปิดแบบฟอร์มสมัครสมาชิกไม่สำเร็จ กรุณาขอไฟล์ Client ชุดล่าสุดจากผู้ดูแล", "สมัครสมาชิก N-AGE", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
    }
}
