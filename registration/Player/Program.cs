namespace NageRegister;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        try
        {
            var config = RegistrationConfig.Load();
            using var client = new RegistrationClient(config);
            using var form = new RegistrationForm(client);
            using var game = GameOwner.Find();
            if (game is null) { form.StartPosition = FormStartPosition.CenterScreen; Application.Run(form); }
            else
            {
                // The finally/Dispose path re-enables this exact native game window.
                try { game.Disable(); form.ShowDialog(game); }
                finally { game.Dispose(); }
            }
        }
        catch (RegistrationException e)
        { MessageBox.Show(e.Message, "สมัครสมาชิก N-AGE", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
        catch (Exception)
        { MessageBox.Show("เปิดแบบฟอร์มสมัครสมาชิกไม่สำเร็จ กรุณาขอไฟล์ Client ชุดล่าสุดจากผู้ดูแล", "สมัครสมาชิก N-AGE", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
    }
}
