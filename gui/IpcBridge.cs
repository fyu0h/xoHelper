using System.Buffers;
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

    public static Task<JsonNode?> SendPipeCommandAsync(object payload, int timeoutMs = 1500)
        => ExchangeAsync(PipeName, payload, timeoutMs);

    internal static async Task<JsonNode?> ExchangeAsync(string pipeName, object payload, int timeoutMs)
    {
        if (timeoutMs <= 0) return null;
        try
        {
            // One deadline covers connecting, sending and receiving, even if the
            // server accepts the connection and then stalls partway through.
            using var deadline = new CancellationTokenSource(timeoutMs);
            var token = deadline.Token;
            using var client = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
            await client.ConnectAsync(timeoutMs, token).ConfigureAwait(false);
            var bytes = Encoding.UTF8.GetBytes(JsonSerializer.Serialize(payload) + "\n");
            await client.WriteAsync(bytes, token).ConfigureAwait(false);

            // The server sends a single LF-terminated UTF-8 object. A session
            // list may span many pipe buffers or split a multi-byte character.
            const int maxResponseBytes = 16 * 1024 * 1024;
            var response = new ArrayBufferWriter<byte>(8192);
            while (response.WrittenCount < maxResponseBytes)
            {
                var chunk = response.GetMemory();
                var read = await client.ReadAsync(chunk, token).ConfigureAwait(false);
                if (read == 0) return null; // Disconnected before the terminator.
                var end = chunk.Span[..read].IndexOf((byte)'\n');
                response.Advance(end < 0 ? read : end);
                if (end >= 0)
                {
                    var reply = JsonNode.Parse(response.WrittenSpan) as JsonObject;
                    return reply?["ok"] is JsonValue ok && ok.TryGetValue<bool>(out _) ? reply : null;
                }
            }
            return null;
        }
        catch
        {
            return null;
        }
    }
}
