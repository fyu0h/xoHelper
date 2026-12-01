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

    public static void EnsureExtracted()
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
        if (stream == null) return;

        using var ms = new MemoryStream();
        stream.CopyTo(ms);
        var resBytes = ms.ToArray();

        try
        {
            if (File.Exists(targetPath))
            {
                var existingHash = SHA256.HashData(File.ReadAllBytes(targetPath));
                var newHash = SHA256.HashData(resBytes);
                if (existingHash.AsSpan().SequenceEqual(newHash))
                {
                    return;
                }
            }
            File.WriteAllBytes(targetPath, resBytes);
        }
        catch (IOException)
        {
            // File may currently be loaded in Weixin.exe; keep using the active copy.
        }
        catch (UnauthorizedAccessException)
        {
        }
    }
}
