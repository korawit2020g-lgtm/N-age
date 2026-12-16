namespace Nage9Launcher;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        var baseDir = AppContext.BaseDirectory;
        try
        {
            var config = LauncherConfig.LoadFromDirectory(baseDir);
            Application.Run(new MainForm(baseDir, config));
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                $"ไม่สามารถเริ่มต้น Nage9-Launcher ได้:\n{ex.Message}",
                "Nage9-Launcher",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
        }
    }
}
