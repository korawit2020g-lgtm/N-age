using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace NageRegister;

internal sealed class GameOwner : IWin32Window, IDisposable
{
    public IntPtr Handle { get; }
    private readonly uint processId;
    private readonly bool originallyEnabled;
    private int disposed;
    private GameOwner(IntPtr handle)
    { Handle = handle; originallyEnabled = IsWindowEnabled(handle); GetWindowThreadProcessId(handle, out processId); }

    private bool SameWindow()
    { GetWindowThreadProcessId(Handle, out uint current); return IsWindow(Handle) && current == processId; }

    internal static bool MatchesGamePath(string path, string directory)
    {
        string filename = Path.GetFileName(path);
        return (filename.Equals("N-Age-Play.exe", StringComparison.OrdinalIgnoreCase) || filename.Equals("Nage.exe", StringComparison.OrdinalIgnoreCase)) &&
            string.Equals(Path.GetFullPath(Path.GetDirectoryName(path) ?? "").TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar),
                Path.GetFullPath(directory).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar), StringComparison.OrdinalIgnoreCase);
    }

    public static GameOwner? Find(string? directory = null)
    {
        directory ??= AppContext.BaseDirectory;
        uint parent = ParentProcessId();
        IntPtr foreground = GetForegroundWindow();
        var candidates = new List<(IntPtr Handle, uint Pid)>();
        EnumWindows((window, _) =>
        {
            if (!IsWindowVisible(window) || GetWindow(window, 4) != IntPtr.Zero) return true;
            GetWindowThreadProcessId(window, out uint pid);
            if (pid == Environment.ProcessId) return true;
            using var process = OpenProcess(0x1000, false, pid);
            if (process.IsInvalid) return true;
            var path = new StringBuilder(32768); uint size = (uint)path.Capacity;
            if (QueryFullProcessImageName(process, 0, path, ref size) && MatchesGamePath(path.ToString(), directory))
                candidates.Add((window, pid));
            return true;
        }, IntPtr.Zero);
        var match = candidates.FirstOrDefault(x => x.Pid == parent);
        if (match.Handle == IntPtr.Zero) match = candidates.FirstOrDefault(x => x.Handle == foreground);
        if (match.Handle == IntPtr.Zero && candidates.Count == 1) match = candidates[0];
        // Multiple unrelated instances are ambiguous: show a standalone registration form.
        return match.Handle == IntPtr.Zero ? null : new GameOwner(match.Handle);
    }

    public void Disable()
    { if (Volatile.Read(ref disposed) == 0 && SameWindow() && originallyEnabled) EnableWindow(Handle, false); }

    // Idempotent and safe to call from crash/ProcessExit handlers on any thread.
    public void Dispose()
    {
        if (Interlocked.Exchange(ref disposed, 1) != 0) return;
        if (SameWindow() && originallyEnabled) { EnableWindow(Handle, true); SetForegroundWindow(Handle); }
    }

    private static uint ParentProcessId()
    {
        using var snapshot = CreateToolhelp32Snapshot(2, 0);
        if (snapshot.IsInvalid) return 0;
        var entry = new ProcessEntry { Size = (uint)Marshal.SizeOf<ProcessEntry>(), ExeFile = "" };
        if (!Process32First(snapshot, ref entry)) return 0;
        do { if (entry.ProcessId == Environment.ProcessId) return entry.ParentProcessId; }
        while (Process32Next(snapshot, ref entry));
        return 0;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct ProcessEntry
    {
        public uint Size, Usage, ProcessId;
        public UIntPtr DefaultHeapId;
        public uint ModuleId, Threads, ParentProcessId;
        public int Priority;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string ExeFile;
    }
    private delegate bool EnumWindowsCallback(IntPtr hwnd, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsCallback callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool IsWindow(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool EnableWindow(IntPtr hwnd, bool enabled);
    [DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr hwnd, uint command);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern SafeProcessHandle OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern bool QueryFullProcessImageName(SafeProcessHandle process, uint flags, StringBuilder path, ref uint size);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern SafeFileHandle CreateToolhelp32Snapshot(uint flags, uint pid);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "Process32FirstW")] private static extern bool Process32First(SafeFileHandle snapshot, ref ProcessEntry entry);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "Process32NextW")] private static extern bool Process32Next(SafeFileHandle snapshot, ref ProcessEntry entry);
}
