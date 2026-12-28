using System.Text;

namespace Nage9Launcher;

internal sealed class GameSettings
{
    public const string DefaultResolution = "1280x720";
    public const string DefaultLanguage = "th";
    public const int ModeFullscreen = 0;
    public const int ModeWindowed = 1;
    public const int ModeBorderless = 2;

    public string Resolution { get; set; } = DefaultResolution;
    public int WindowMode { get; set; } = ModeWindowed;
    public bool Sound { get; set; } = true;
    public bool Music { get; set; } = true;
    public bool Vsync { get; set; } = true;
    public string Language { get; set; } = DefaultLanguage;

    public GameSettings Clone() => new()
    {
        Resolution = Resolution,
        WindowMode = WindowMode,
        Sound = Sound,
        Music = Music,
        Vsync = Vsync,
        Language = Language
    };
}

internal static class GameSettingsIni
{
    internal const string IniFileName = "nage.ini";
    internal const string SectionName = "nage";

    internal static readonly IReadOnlyList<string> AllowedResolutions =
    [
        "1024x768",
        "1280x720",
        "1366x768",
        "1600x900",
        "1920x1080",
        "1920x1200"
    ];

    private static readonly Encoding Utf8NoBom = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false);

    public static string NormalizeResolution(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return GameSettings.DefaultResolution;
        var trimmed = raw.Trim();
        foreach (var allowed in AllowedResolutions)
        {
            if (string.Equals(trimmed, allowed, StringComparison.OrdinalIgnoreCase))
            {
                return allowed;
            }
        }
        return GameSettings.DefaultResolution;
    }

    public static int NormalizeWindowMode(int rawMode) =>
        rawMode is GameSettings.ModeFullscreen or GameSettings.ModeWindowed or GameSettings.ModeBorderless
            ? rawMode
            : GameSettings.ModeWindowed;

    internal static readonly IReadOnlyList<string> AllowedLanguages = ["th", "en", "zh"];

    public static string NormalizeLanguage(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return GameSettings.DefaultLanguage;
        var v = raw.Trim().ToLowerInvariant();
        return v switch
        {
            "en" or "eng" or "english" => "en",
            "zh" or "cn" or "zh-cn" or "chinese" => "zh",
            _ => "th"
        };
    }

    public static GameSettings Normalize(GameSettings? settings)
    {
        var s = settings?.Clone() ?? new GameSettings();
        s.Resolution = NormalizeResolution(s.Resolution);
        s.WindowMode = NormalizeWindowMode(s.WindowMode);
        s.Language = NormalizeLanguage(s.Language);
        return s;
    }

    public static GameSettings Load(string baseDir)
    {
        if (string.IsNullOrWhiteSpace(baseDir))
        {
            throw new InvalidOperationException("ไม่พบโฟลเดอร์เกมสำหรับอ่านไฟล์ nage.ini");
        }

        var fullBase = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar);
        ClientIntegrity.EnsureNotReparsePoint(fullBase, fullBase);

        var iniPath = ClientIntegrity.SafeResolveRelativePath(fullBase, IniFileName);
        ClientIntegrity.EnsureNotReparsePoint(iniPath, IniFileName);

        var settings = new GameSettings();
        if (!File.Exists(iniPath))
        {
            return settings;
        }

        var lines = File.ReadAllLines(iniPath, Utf8NoBom);
        string currentSection = "";
        foreach (var rawLine in lines)
        {
            var line = rawLine.Trim();
            if (line.Length == 0 || line.StartsWith(';') || line.StartsWith('#'))
            {
                continue;
            }

            if (line.StartsWith('[') && line.EndsWith(']'))
            {
                currentSection = line[1..^1].Trim();
                continue;
            }

            if (!string.Equals(currentSection, SectionName, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }

            var eqIdx = line.IndexOf('=');
            if (eqIdx <= 0) continue;

            var key = line[..eqIdx].Trim().ToLowerInvariant();
            var val = line[(eqIdx + 1)..].Trim();

            switch (key)
            {
                case "resolution":
                    settings.Resolution = NormalizeResolution(val);
                    break;
                case "window_mode":
                    settings.WindowMode = int.TryParse(val, out var mode)
                        ? NormalizeWindowMode(mode)
                        : GameSettings.ModeWindowed;
                    break;
                case "sound":
                    settings.Sound = ParseBoolFlag(val, defaultValue: true);
                    break;
                case "music":
                    settings.Music = ParseBoolFlag(val, defaultValue: true);
                    break;
                case "vsync":
                    settings.Vsync = ParseBoolFlag(val, defaultValue: true);
                    break;
                case "language":
                    settings.Language = NormalizeLanguage(val);
                    break;
            }
        }

        return Normalize(settings);
    }

    public static void Save(string baseDir, GameSettings settings)
    {
        if (string.IsNullOrWhiteSpace(baseDir))
        {
            throw new InvalidOperationException("ไม่พบโฟลเดอร์เกมสำหรับบันทึกไฟล์ nage.ini");
        }

        var fullBase = Path.GetFullPath(baseDir).TrimEnd(Path.DirectorySeparatorChar);
        ClientIntegrity.EnsureNotReparsePoint(fullBase, fullBase);

        var iniPath = ClientIntegrity.SafeResolveRelativePath(fullBase, IniFileName);
        ClientIntegrity.EnsureNotReparsePoint(iniPath, IniFileName);

        var normalized = Normalize(settings);

        // Preserve any unrelated INI sections if nage.ini already exists.
        var otherLines = new List<string>();
        if (File.Exists(iniPath))
        {
            string currentSection = "";
            foreach (var rawLine in File.ReadAllLines(iniPath, Utf8NoBom))
            {
                var trimmed = rawLine.Trim();
                if (trimmed.StartsWith('[') && trimmed.EndsWith(']'))
                {
                    currentSection = trimmed[1..^1].Trim();
                    if (string.Equals(currentSection, SectionName, StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }
                }

                if (!string.Equals(currentSection, SectionName, StringComparison.OrdinalIgnoreCase))
                {
                    otherLines.Add(rawLine);
                }
            }
        }

        var sb = new StringBuilder();
        sb.Append('[').Append(SectionName).AppendLine("]");
        sb.Append("resolution=").AppendLine(normalized.Resolution);
        sb.Append("window_mode=").AppendLine(normalized.WindowMode.ToString());
        sb.Append("sound=").AppendLine(normalized.Sound ? "1" : "0");
        sb.Append("music=").AppendLine(normalized.Music ? "1" : "0");
        sb.Append("vsync=").AppendLine(normalized.Vsync ? "1" : "0");
        sb.Append("language=").AppendLine(normalized.Language);

        if (otherLines.Count > 0)
        {
            sb.AppendLine();
            foreach (var line in otherLines)
            {
                sb.AppendLine(line);
            }
        }

        var tempPath = iniPath + ".tmp";
        ClientIntegrity.EnsureNotReparsePoint(tempPath, IniFileName + ".tmp");
        try
        {
            File.WriteAllText(tempPath, sb.ToString(), Utf8NoBom);
            ClientIntegrity.EnsureNotReparsePoint(iniPath, IniFileName);
            ClientIntegrity.EnsureNotReparsePoint(tempPath, IniFileName + ".tmp");
            File.Move(tempPath, iniPath, overwrite: true);
        }
        finally
        {
            if (File.Exists(tempPath))
            {
                File.Delete(tempPath);
            }
        }
    }

    public static string GetNormalGameArgs(GameSettings settings)
    {
        _ = Normalize(settings);
        return LauncherConfig.ValidateNormalGameArgs("1 0");
    }

    public static string ResolveNormalGameArgs(string baseDir)
    {
        var settings = Load(baseDir);
        return GetNormalGameArgs(settings);
    }

    private static bool ParseBoolFlag(string raw, bool defaultValue)
    {
        if (string.IsNullOrWhiteSpace(raw)) return defaultValue;
        var v = raw.Trim();
        if (v == "1" || string.Equals(v, "true", StringComparison.OrdinalIgnoreCase)) return true;
        if (v == "0" || string.Equals(v, "false", StringComparison.OrdinalIgnoreCase)) return false;
        return defaultValue;
    }
}
