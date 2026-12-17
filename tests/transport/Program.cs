using System.IO.Pipes;
using System.Text;
using System.Text.Json.Nodes;
using WeChat_PC_x_GUI;

static void Check(bool pass, string description)
{
    if (!pass) throw new InvalidOperationException(description);
    Console.WriteLine($"PASS {description}");
}

// Each test owns a unique pipe. Never use the installed application's endpoint.
static async Task<JsonNode?> Exchange(string? response, int timeoutMs = 2000, bool readRequest = true)
{
    var name = $"TransportTests-{Guid.NewGuid():N}";
    using var server = new NamedPipeServerStream(name, PipeDirection.InOut, 1,
        PipeTransmissionMode.Byte, PipeOptions.Asynchronous, 8192, 8192);
    using var limit = new CancellationTokenSource(5000);
    var connected = server.WaitForConnectionAsync(limit.Token);
    var cmd = readRequest ? "list_sessions" : new string('x', 1024 * 1024);
    var request = IpcBridge.ExchangeAsync(name, new { cmd }, timeoutMs);
    await connected;
    if (readRequest)
    {
        using var reader = new StreamReader(server, Encoding.UTF8, leaveOpen: true);
        var line = await reader.ReadLineAsync(limit.Token);
        if (line != "{\"cmd\":\"list_sessions\"}") throw new InvalidDataException(line);
    }
    if (response != null)
    {
        var bytes = Encoding.UTF8.GetBytes(response);
        for (var i = 0; i < bytes.Length; i += 1021)
        {
            var n = Math.Min(1021, bytes.Length - i);
            await server.WriteAsync(bytes.AsMemory(i, n), limit.Token);
        }
        if (!response.EndsWith('\n'))
        {
            server.Close();
        }
    }
    return await request.WaitAsync(limit.Token);
}

var sessions = string.Join(',', Enumerable.Repeat("{\"display_name\":\"模拟昵称🌿\"}", 2000));
var result = await Exchange("{\"ok\":true,\"sessions\":[" + sessions + "]}\n");
Check(result?["sessions"]?.AsArray().Count == 2000 &&
    result["sessions"]?[1999]?["display_name"]?.GetValue<string>() == "模拟昵称🌿", "large UTF-8 response");
Check(await IpcBridge.ExchangeAsync($"TransportTests-{Guid.NewGuid():N}", new { cmd = "status" }, 100)
    .WaitAsync(TimeSpan.FromSeconds(5)) == null, "connection deadline");
Check(await Exchange(null, 300) == null, "read deadline");
Check(await Exchange(null, 300, readRequest: false) == null, "write deadline");
Check(await Exchange("{\"ok\":true}") == null, "disconnect without a terminator");
Check(await Exchange("{not-json}\n") == null, "malformed JSON");
Check(await Exchange("{\"ok\":\"true\"}\n") == null, "invalid response shape");
Check((await Exchange("{\"ok\":false,\"error\":\"test\"}\n"))?["error"]?.GetValue<string>() == "test",
    "server errors preserved after previous failures");
