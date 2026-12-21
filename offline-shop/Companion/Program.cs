namespace NageOfflineCompanion;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        Application.SetDefaultFont(new Font("Leelawadee UI", 10F));
        try
        {
            CompanionConfig config = CompanionConfig.LoadEmbedded();
            Application.Run(new MainForm(config, () => new BridgeTransport(config)));
        }
        catch (CompanionException ex)
        { MessageBox.Show(ex.Message, "N-AGE • ชุดทดลองร้านออฟไลน์", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
        catch (Exception)
        { MessageBox.Show("เปิดตัวช่วยไม่สำเร็จ กรุณาขอไฟล์ชุดทดลองจากผู้ดูแลอีกครั้ง", "N-AGE • ชุดทดลองร้านออฟไลน์", MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }
}
