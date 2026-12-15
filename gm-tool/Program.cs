namespace NageGmTool;
internal static class Program
{
    [STAThread]
    static void Main(string[] args)
    {
        ApplicationConfiguration.Initialize();
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (_, e) => MessageBox.Show("โปรแกรมพบข้อผิดพลาด: " + e.Exception.Message, "Nage9 GMTool", MessageBoxButtons.OK, MessageBoxIcon.Error);
        try
        {
            int fileArg = Array.IndexOf(args, "--config-file");
            if (fileArg >= 0)
            {
                if (fileArg + 1 >= args.Length || args[fileArg + 1].StartsWith("--", StringComparison.Ordinal) || string.IsNullOrWhiteSpace(args[fileArg + 1]))
                { MessageBox.Show("ระบุตำแหน่งไฟล์หลัง --config-file เช่น --config-file D:\\GMTool\\GMToolConfig.json", "Nage9 GMTool", MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
                ConfigStore.PathName = Path.GetFullPath(args[fileArg + 1]);
            }
            bool config = args.Contains("--config") || string.Equals(Path.GetFileNameWithoutExtension(Environment.ProcessPath), "GMToolConfig", StringComparison.OrdinalIgnoreCase);
            Application.Run(args.Contains("--patch-builder") ? new PatchBuilderForm() : config ? new ConfigurationForm() : new LoginForm());
        }
        catch (Exception e) { MessageBox.Show(e.Message + "\n\nConfig: " + ConfigStore.PathName, "Nage9 GMTool", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
    }
}
