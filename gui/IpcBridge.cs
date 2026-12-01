using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace WeChat_PC_x_GUI;

public static class IpcBridge
{
    private const string PipeName = "WeChat_PC_x_IPC_v1";

    public static string FindLauncherExe()
    {
        if (File.Exists(RuntimeExtractor.LauncherPath))
        {
            return RuntimeExtractor.LauncherPath;
        }
        var baseDir = AppContext.BaseDirectory;
        var candidates = new[]
        {
            Path.Combine(baseDir, "WeChat_PC_x.exe"),
            Path.GetFullPath(Path.Combine(baseDir, "..", "build", "bin", "Release", "WeChat_PC_x.exe")),
        };
        foreach (var c in candidates)
        {
            if (File.Exists(c)) return c;
        }
        return RuntimeExtractor.LauncherPath;
    }

    public static async Task<(bool Ok, string Output)> RunLauncherAsync(string args)
    {
        var exe = FindLauncherExe();
        if (!File.Exists(exe))
        {
            return (false, $"未找到启动器: {exe}");
        }
        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = exe,
                Arguments = args,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8,
            };
            using var proc = Process.Start(psi);
            if (proc == null) return (false, "无法启动 WeChat_PC_x.exe");
            var stdout = await proc.StandardOutput.ReadToEndAsync();
            var stderr = await proc.StandardError.ReadToEndAsync();
            await proc.WaitForExitAsync();
            var text = string.IsNullOrWhiteSpace(stdout) ? stderr : stdout;
            return (proc.ExitCode == 0, text.Trim());
        }
        catch (Exception ex)
        {
            return (false, ex.Message);
        }
    }

    public static async Task<JsonNode?> SendPipeCommandAsync(object payload, int timeoutMs = 1500)
    {
        try
        {
            using var client = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
            await client.ConnectAsync(timeoutMs);
            var json = JsonSerializer.Serialize(payload) + "\n";
            var bytes = Encoding.UTF8.GetBytes(json);
            await client.WriteAsync(bytes);
            await client.FlushAsync();

            using var reader = new StreamReader(client, Encoding.UTF8, leaveOpen: true);
            var line = await reader.ReadLineAsync();
            return string.IsNullOrWhiteSpace(line) ? null : JsonNode.Parse(line);
        }
        catch
        {
            return null;
        }
    }
}
