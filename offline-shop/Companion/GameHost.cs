using System.Diagnostics;
using System.Security.Cryptography;

namespace NageOfflineCompanion;

internal interface IGameHost : IDisposable
{
    bool IsRunning { get; }
    int? ProcessId => null;
    event Action? Exited;
    void Start();
    void StopOwned();
}

internal sealed class VerifiedGameLocks(FileStream gameExe, FileStream? ijl11Dll, FileStream? ijl11OrigDll) : IDisposable
{
    public FileStream GameExe { get; } = gameExe;
    public FileStream? Ijl11Dll { get; } = ijl11Dll;
    public FileStream? Ijl11OrigDll { get; } = ijl11OrigDll;
    public void Dispose()
    {
        Ijl11OrigDll?.Dispose();
        Ijl11Dll?.Dispose();
        GameExe.Dispose();
    }
}

internal sealed class NativeGameHost(string? directory = null, string? expectedGameSha256 = null, string? expectedIjl11Sha256 = null) : IGameHost
{
    internal const string RequiredGameSha256 = "6a2a9ab077688cbd4c12c299e6fb4eaa353947d32547bf8173e2fe0b874d7c5a";
    private readonly string gameDirectory = Path.GetFullPath(directory ?? AppContext.BaseDirectory);
    private readonly string requiredGameSha256 = string.IsNullOrEmpty(expectedGameSha256) ? RequiredGameSha256 : expectedGameSha256;
    private readonly string requiredIjl11Sha256 = expectedIjl11Sha256 ?? "";
    private volatile Process? owned;
    private int ownedProcessId;
    public event Action? Exited;
    public bool IsRunning
    {
        get { var process = owned; try { return process is not null && !process.HasExited; } catch (InvalidOperationException) { return false; } }
    }
    public int? ProcessId
    {
        get
        {
            int pid = Volatile.Read(ref ownedProcessId);
            return pid > 0 && IsRunning ? pid : null;
        }
    }

    private static bool TryGetAttributes(string path, out FileAttributes attributes)
    {
        try { attributes = File.GetAttributes(path); return true; }
        catch (Exception ex) when (ex is FileNotFoundException or DirectoryNotFoundException)
        { attributes = default; return false; }
    }

    private static FileStream? OpenOptionalVerifiedDll(string fullDirectory, string fileName, string? expectedSha256)
    {
        string dllPath = Path.Combine(fullDirectory, fileName);
        if (!TryGetAttributes(dllPath, out var attrs))
        {
            if (!string.IsNullOrEmpty(expectedSha256))
                throw new CompanionException($"ไม่พบไฟล์ {fileName} ตามค่าที่ตั้งไว้ในไฟล์ตั้งค่า กรุณาตรวจไฟล์เกมใหม่");
            return null;
        }
        if ((attrs & FileAttributes.ReparsePoint) != 0)
            throw new CompanionException($"ไฟล์ {fileName} ต้องไม่ใช่ symlink หรือ junction");
        if ((attrs & FileAttributes.Directory) != 0)
            throw new CompanionException($"ไฟล์ {fileName} ไม่ถูกต้อง");

        FileStream? stream = null;
        try
        {
            stream = new FileStream(dllPath, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (!string.IsNullOrEmpty(expectedSha256))
            {
                string actualSha = Convert.ToHexString(SHA256.HashData(stream));
                if (!string.Equals(actualSha, expectedSha256, StringComparison.OrdinalIgnoreCase))
                    throw new CompanionException($"ไฟล์ {fileName} ไม่ตรงกับค่าที่ตรวจสอบไว้ กรุณาตรวจสอบไฟล์เกมใหม่");
            }
            var verified = stream;
            stream = null;
            return verified;
        }
        catch (CompanionException) { stream?.Dispose(); throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        { stream?.Dispose(); throw new CompanionException($"เปิดไฟล์ {fileName} ในโฟลเดอร์เกมไม่ได้"); }
    }

    internal static void VerifyGame(string gameDirectory, string? expectedGameSha256 = null, string? expectedIjl11Sha256 = null)
    {
        using var _ = OpenVerifiedGameWithDllLocks(gameDirectory, expectedGameSha256, expectedIjl11Sha256);
    }

    internal static FileStream OpenVerifiedGame(string gameDirectory, string? expectedGameSha256 = null)
    {
        string expected = string.IsNullOrEmpty(expectedGameSha256) ? RequiredGameSha256 : expectedGameSha256;
        string fullDirectory = Path.GetFullPath(gameDirectory);
        string path = Path.Combine(fullDirectory, "N-Age-Play.exe");
        FileStream? file = null;
        try
        {
            if ((File.GetAttributes(fullDirectory) & FileAttributes.ReparsePoint) != 0)
                throw new CompanionException("โฟลเดอร์เกมไม่ปลอดภัย (ไม่อนุญาตให้ใช้ symlink/junction)");
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                throw new CompanionException("ไฟล์เข้าเกม N-Age-Play.exe ต้องไม่ใช่ symlink หรือ junction");
            file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            string sha = Convert.ToHexString(SHA256.HashData(file));
            if (!string.Equals(sha, expected, StringComparison.OrdinalIgnoreCase))
                throw new CompanionException("ไฟล์เข้าเกมไม่ตรงกับชุดทดลองร้านออฟไลน์ กรุณาวางตัวช่วยนี้ข้าง N-Age-Play.exe จากชุดทดลองเดียวกัน");
            var verified = file;
            file = null;
            return verified;
        }
        catch (CompanionException) { file?.Dispose(); throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        { file?.Dispose(); throw new CompanionException("ไม่พบหรือเปิด N-Age-Play.exe ข้างตัวช่วยไม่ได้ กรุณาวางไฟล์ชุดทดลองไว้ในโฟลเดอร์เกม"); }
    }

    internal static VerifiedGameLocks OpenVerifiedGameWithDllLocks(
        string gameDirectory,
        string? expectedGameSha256 = null,
        string? expectedIjl11Sha256 = null)
    {
        string fullDirectory = Path.GetFullPath(gameDirectory);
        FileStream? exeLock = null;
        FileStream? ijlLock = null;
        FileStream? ijlOrigLock = null;
        try
        {
            exeLock = OpenVerifiedGame(fullDirectory, expectedGameSha256);
            ijlLock = OpenOptionalVerifiedDll(fullDirectory, "ijl11.dll", expectedIjl11Sha256);
            ijlOrigLock = OpenOptionalVerifiedDll(fullDirectory, "ijl11_orig.dll", null);
            var locks = new VerifiedGameLocks(exeLock, ijlLock, ijlOrigLock);
            exeLock = ijlLock = ijlOrigLock = null;
            return locks;
        }
        catch
        {
            ijlOrigLock?.Dispose();
            ijlLock?.Dispose();
            exeLock?.Dispose();
            throw;
        }
    }

    public void Start()
    {
        if (IsRunning) throw new CompanionException("เกมที่เปิดผ่านตัวช่วยนี้ยังทำงานอยู่");
        // Keep the verified executable and ijl11 DLLs locked with FileShare.Read across Process.Start
        // so another process cannot swap, overwrite or rename them (TOCTOU).
        using var verifiedLocks = OpenVerifiedGameWithDllLocks(gameDirectory, requiredGameSha256, requiredIjl11Sha256);
        var info = new ProcessStartInfo(Path.Combine(gameDirectory, "N-Age-Play.exe"))
        { WorkingDirectory = gameDirectory, UseShellExecute = false };
        info.ArgumentList.Add("1"); info.ArgumentList.Add("0");
        var process = new Process { StartInfo = info, EnableRaisingEvents = true };
        process.Exited += (_, _) => Exited?.Invoke();
        // Publish ownership before Start so an immediate Exited callback sees
        // the new process (HasExited=true) rather than the previous one.
        var previous = owned; owned = process; Volatile.Write(ref ownedProcessId, 0);
        try
        {
            if (!process.Start()) throw new CompanionException("เริ่มเกมไม่สำเร็จ");
            Volatile.Write(ref ownedProcessId, process.Id);
        }
        catch
        { owned = previous; Volatile.Write(ref ownedProcessId, 0); process.Dispose(); throw; }
        previous?.Dispose();
    }

    public void StopOwned()
    {
        // Never looks up or kills a process by name/PID supplied by another source.
        var process = owned;
        if (process is null) return;
        try { if (!process.HasExited) process.Kill(entireProcessTree: false); }
        catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            // Exiting between the check and Kill is success, not a failure.
            bool exited;
            try { exited = process.HasExited; } catch (InvalidOperationException) { exited = true; }
            if (!exited)
                throw new CompanionException("Server รับฝากร้านแล้ว แต่ปิดหน้าต่างเกมที่ตัวช่วยเปิดไม่ได้ กรุณาปิดหน้าต่างเกมนี้เอง");
        }
    }

    public void Dispose() { var process = owned; owned = null; Volatile.Write(ref ownedProcessId, 0); process?.Dispose(); }
}
