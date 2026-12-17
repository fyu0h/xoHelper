using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Win32;

namespace WeChat_PC_x_GUI;

public class GuiLocalConfig
{
    public string PasswordHash { get; set; } = "";
    public bool AutoGuard { get; set; } = true;
    public bool PrivateOnly { get; set; } = true;
    public bool CovertCornerDot { get; set; } = true;
    public bool DarkMode { get; set; }

    private static string ConfigPath => Path.Combine(RuntimeExtractor.ConfigDir, "gui_settings.json");

    public static GuiLocalConfig Load()
    {
        try
        {
            if (File.Exists(ConfigPath))
            {
                var json = File.ReadAllText(ConfigPath, Encoding.UTF8);
                return JsonSerializer.Deserialize<GuiLocalConfig>(json) ?? new GuiLocalConfig();
            }
        }
        catch { }
        return new GuiLocalConfig();
    }

    public bool Save()
    {
        string temp = ConfigPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            var dir = Path.GetDirectoryName(ConfigPath);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            File.WriteAllText(temp, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }), Encoding.UTF8);
            File.Move(temp, ConfigPath, true);
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            try { File.Delete(temp); }
            catch (Exception cleanup) when (cleanup is IOException or UnauthorizedAccessException) { }
            return false;
        }
    }

    public static string HashPassword(string plain)
    {
        if (string.IsNullOrEmpty(plain)) return "";
        var bytes = SHA256.HashData(Encoding.UTF8.GetBytes("wpx_salt_v1:" + plain));
        return Convert.ToHexString(bytes);
    }

    private const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string RunValueName = "WindowsAudioHelperSvc";

    public static bool IsAutoStartEnabled()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, false);
            return key?.GetValue(RunValueName) != null;
        }
        catch { return false; }
    }

    public static bool SetAutoStart(bool enabled)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, true);
            if (key == null) return false;
            if (enabled)
            {
                var exe = Environment.ProcessPath;
                if (string.IsNullOrEmpty(exe)) return false;
                key.SetValue(RunValueName, $"\"{exe}\" --minimized");
            }
            else
            {
                key.DeleteValue(RunValueName, false);
            }
            return true;
        }
        catch { return false; }
    }
}
