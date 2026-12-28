namespace Nage9Launcher;

internal static class LauncherI18n
{
    public static string Tr(string lang, string th, string en, string zh) =>
        GameSettingsIni.NormalizeLanguage(lang) switch
        {
            "en" => en,
            "zh" => zh,
            _ => th
        };

    public static string DisplayModeLabel(string lang, int mode) => mode switch
    {
        GameSettings.ModeFullscreen => Tr(lang, "เต็มจอ (Fullscreen เต็มหน้าจอ)", "Fullscreen (Full Monitor)", "全屏 (Fullscreen)"),
        GameSettings.ModeBorderless => Tr(lang, "ไร้ขอบ (Borderless)", "Borderless Window", "无边框窗口 (Borderless)"),
        _ => Tr(lang, "หน้าต่าง (Windowed)", "Windowed", "窗口模式 (Windowed)")
    };

    public static string NoticeDefault(string lang) => Tr(
        lang,
        "• กด GAME START เพื่อเข้าเล่นเกมปกติ หรือเปิดหลายจอพร้อมกันได้\n• กด \"เปิดร้านค้าออฟไลน์\" เพื่อตั้งร้านฝากขายแล้วปิดหน้าจอได้\n• ซื้อไอเท็มพ้อยต์และดูโปรโมชั่นได้ที่ปุ่ม SHOP (F10) ภายในเกม",
        "• Click GAME START to play normally (multi-client supported)\n• Click \"Offline Shop\" to keep your stall open with the game closed\n• Visit the in-game Point Shop & promos anytime with SHOP (F10)",
        "• 点击 GAME START 正常进入游戏（支持多开）\n• 点击“离线摆摊”即可挂摊并关闭游戏窗口\n• 游戏内按 F10 打开商城（SHOP）查看点券道具与活动");
}
