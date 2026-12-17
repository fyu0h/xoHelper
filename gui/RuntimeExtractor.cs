using System.IO;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;

namespace WeChat_PC_x_GUI;

public static class RuntimeExtractor
{
    public static string RuntimeDir { get; } =
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowsAudioHelper");

    public static string ConfigDir => Path.Combine(RuntimeDir, "config");
    public static string LauncherPath => Path.Combine(RuntimeDir, "WeChat_PC_x.exe");
    public static string CoreDllPath => Path.Combine(RuntimeDir, "WeChat_PC_x_Core.dll");
    public static string PatternsPath => Path.Combine(ConfigDir, "patterns.json");
    public static string SettingsPath => Path.Combine(ConfigDir, "settings.json");

    public static bool EnsureExtracted()
    {
        try
        {
            PrepareRuntime();
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    private static void PrepareRuntime()
    {
        Directory.CreateDirectory(RuntimeDir);
        Directory.CreateDirectory(ConfigDir);

        ExtractResourceIfChanged("WeChat_PC_x.exe", LauncherPath);
        ExtractResourceIfChanged("WeChat_PC_x_Core.dll", CoreDllPath);
        ExtractResourceIfChanged("patterns.json", PatternsPath);

        if (!File.Exists(SettingsPath))
        {
            const string defaultSettings = """
            {
              "hotkey": {
                "modifiers": ["CTRL", "ALT", "SHIFT"],
                "key": "H"
              },
              "auto_hide_on_focus_loss": true,
              "auto_hide_delay_ms": 1500,
              "dialog_leave_hide_enabled": true,
              "dialog_leave_hide_delay_ms": 1000,
              "idle_hide_enabled": true,
              "idle_hide_delay_ms": 30000,
              "clear_right_pane_on_hide": true,
              "hide_disk_usage_when_hidden": true,
              "mute_notifications_when_hidden": true,
              "mute_sound_when_hidden": true,
              "block_voip_when_hidden": true,
              "anti_revoke": true,
              "secret_friends": []
            }
            """;
            File.WriteAllText(SettingsPath, defaultSettings, Encoding.UTF8);
        }
    }

    private static void ExtractResourceIfChanged(string resourceName, string targetPath)
    {
        var asm = Assembly.GetExecutingAssembly();
        using var stream = asm.GetManifestResourceStream(resourceName);
        if (stream == null) throw new FileNotFoundException("Missing embedded runtime file", resourceName);

        using var ms = new MemoryStream();
        stream.CopyTo(ms);
        var resBytes = ms.ToArray();

        if (File.Exists(targetPath))
        {
            using var current = File.OpenRead(targetPath);
            if (SHA256.HashData(current).AsSpan().SequenceEqual(SHA256.HashData(resBytes))) return;
        }
        // A locked or interrupted update must leave the previous file intact.
        var temp = targetPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllBytes(temp, resBytes);
            File.Move(temp, targetPath, true);
        }
        finally
        {
            if (File.Exists(temp)) File.Delete(temp);
        }
    }
}
