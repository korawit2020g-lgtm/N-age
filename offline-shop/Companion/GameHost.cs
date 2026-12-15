using System.Diagnostics;
using System.Security.Cryptography;

namespace NageOfflineCompanion;

internal interface IGameHost : IDisposable
{
    bool IsRunning { get; }
    event Action? Exited;
    void Start();
    void StopOwned();
}

internal sealed class NativeGameHost(string? directory = null) : IGameHost
{
    internal const string RequiredGameSha256 = "6a2a9ab077688cbd4c12c299e6fb4eaa353947d32547bf8173e2fe0b874d7c5a";
    private readonly string gameDirectory = Path.GetFullPath(directory ?? AppContext.BaseDirectory);
    private Process? owned;
    public event Action? Exited;
    public bool IsRunning
    {
        get { try { return owned is not null && !owned.HasExited; } catch (InvalidOperationException) { return false; } }
    }

    internal static void VerifyGame(string gameDirectory)
    {
        string path = Path.Combine(Path.GetFullPath(gameDirectory), "N-Age-Play.exe");
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            string sha = Convert.ToHexString(SHA256.HashData(file));
            if (!string.Equals(sha, RequiredGameSha256, StringComparison.OrdinalIgnoreCase))
                throw new CompanionException("ไฟล์เข้าเกมไม่ตรงกับชุดทดลองร้านออฟไลน์ กรุณาวางตัวช่วยนี้ข้าง N-Age-Play.exe จากชุดทดลองเดียวกัน");
        }
        catch (CompanionException) { throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        { throw new CompanionException("ไม่พบหรือเปิด N-Age-Play.exe ข้างตัวช่วยไม่ได้ กรุณาวางไฟล์ชุดทดลองไว้ในโฟลเดอร์เกม"); }
    }

    public void Start()
    {
        if (IsRunning) throw new CompanionException("เกมที่เปิดผ่านตัวช่วยนี้ยังทำงานอยู่");
        VerifyGame(gameDirectory);
        var info = new ProcessStartInfo(Path.Combine(gameDirectory, "N-Age-Play.exe"))
        { WorkingDirectory = gameDirectory, UseShellExecute = false };
        info.ArgumentList.Add("1"); info.ArgumentList.Add("0");
        var process = new Process { StartInfo = info, EnableRaisingEvents = true };
        process.Exited += (_, _) => Exited?.Invoke();
        try
        {
            if (!process.Start()) throw new CompanionException("เริ่มเกมไม่สำเร็จ");
            owned?.Dispose(); owned = process;
        }
        catch
        { process.Dispose(); throw; }
    }

    public void StopOwned()
    {
        // Never looks up or kills a process by name/PID supplied by another source.
        try { if (owned is not null && !owned.HasExited) owned.Kill(entireProcessTree: false); }
        catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception)
        { throw new CompanionException("Server รับฝากร้านแล้ว แต่ปิดหน้าต่างเกมที่ตัวช่วยเปิดไม่ได้ กรุณาปิดหน้าต่างเกมนี้เอง"); }
    }

    public void Dispose() { owned?.Dispose(); owned = null; }
}
