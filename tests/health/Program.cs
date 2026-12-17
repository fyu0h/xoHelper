using System.Text.Json.Nodes;
using WeChat_PC_x_GUI;

var baseline = JsonNode.Parse("""
    {
      "ok": true, "hidden": true, "secret_friends": ["synthetic_private_id"],
      "stats": {
        "session_ready": true, "snapshot_count": 20, "last_total_sessions": 21, "last_hidden_sessions": 1,
        "tray_preview_ready": true, "disk_usage_ready": true, "anti_revoke_active": true,
        "tray_preview_filtered": 0, "disk_usage_filtered": 0, "search_filtered": 0
      },
      "settings": {
        "mute_notifications_when_hidden": true, "mute_sound_when_hidden": true, "clear_right_pane_on_hide": true,
        "hide_disk_usage_when_hidden": true, "block_voip_when_hidden": true, "anti_revoke": true
      }
    }
    """)!.AsObject();

string[] names =
[
    "session_list_filter", "session_list_by_key_filter", "session_list_create_cell", "virtual_list_reload",
    "search_result_filter", "search_result_get_item", "tray_mouse_hovered", "tray_unread_set_items",
    "tray_unread_show", "disk_usage_build", "disk_usage_add_attachment", "disk_usage_add_extra",
    "notify_new_msg", "notification_flash_mute", "notification_flash_legacy_mute", "notification_balloon_mute",
    "notify_sound_play", "notification_sound_mute", "notification_sound_ansi_mute", "notification_beep_mute",
    "voip_ui_show_call", "voip_tray_show", "voip_ringtone_play", "chat_clear_current", "anti_revoke_1", "anti_revoke_2"
];
var hooks = new JsonObject();
foreach (var name in names) hooks[name] = new JsonObject { ["active"] = true };
baseline["hooks"] = hooks;

HealthReport Report(Action<JsonObject>? modify = null)
{
    var input = baseline.DeepClone().AsObject();
    modify?.Invoke(input);
    return HealthReport.Evaluate(input);
}
int passed = 0;
void Check(bool ok, string test)
{
    if (!ok) throw new InvalidOperationException(test);
    passed++;
}

Check(HealthReport.Evaluate(null).Tone == "Muted", "offline");
Check(HealthReport.Evaluate(JsonNode.Parse("[]")).Tone == "Bad", "malformed root");
Check(HealthReport.Evaluate(JsonNode.Parse("""{"ok":false}""")).Tone == "Bad", "IPC error");
Check(Report(x => x["stats"] = 123).Tone != "Good", "invalid statistics");
Check(Report(x => x["hooks"] = new JsonObject()).Tone == "Bad", "unsupported build");
Check(Report(x => x["hidden"] = "true").Tone != "Good", "invalid visibility");
Check(Report(x => x["stats"]!["last_hidden_sessions"] = 90).Tone != "Good", "inconsistent totals");
Check(Report(x => x["stats"]!["last_hidden_sessions"] = 0).Title == "会话未匹配", "no matches");
var partial = Report(x => x["secret_friends"]!.AsArray().Add("synthetic_unmatched"));
Check(partial.Tone == "Warning" && partial.Checks.First().Status == "部分匹配", "partial match is not green");
Check(Report(x => x["secret_friends"] = new JsonArray()).Tone != "Good", "empty list");
Check(Report(x => x["hidden"] = false).Title == "当前可见", "visible mode");
Check(Report(x => x["stats"]!.AsObject().Remove("session_ready")).Tone != "Good", "old core");

var waiting = Report(x =>
{
    x["stats"]!["session_ready"] = false;
    x["stats"]!["last_total_sessions"] = 0;
    x["stats"]!["last_hidden_sessions"] = 0;
    x["stats"]!["snapshot_count"] = 0;
});
Check(waiting.Title == "等待会话同步" && waiting.Tone != "Good", "saved IDs are not sessions");
var live = Report();
Check(live.Tone == "Good" && live.Checks.Count == 10, "all components available");
Check(live.Checks.Single(c => c.Name == "托盘预览").Status == "已加载", "zero events does not claim filtering");
Check(!live.Checks.Any(c => c.Detail.Contains("synthetic_private_id")), "no identifiers");
foreach (var name in names)
{
    var report = Report(x => x["hooks"]![name]!["active"] = false);
    Check(name == "tray_mouse_hovered" ? report.Tone == "Good" : report.Tone != "Good", $"hook {name}");
}
var observed = Report(x =>
{
    x["stats"]!["search_filtered"] = 1;
    x["stats"]!["tray_preview_filtered"] = 2;
    x["stats"]!["disk_usage_filtered"] = 3;
});
Check(observed.Checks.Count(c => c.Status == "已过滤") == 4, "counts confirm observed filtering");
var fallback = Report(x =>
{
    x["hooks"]!.AsObject().Remove("tray_unread_show");
    x["stats"]!["tray_preview_ready"] = false;
});
Check(fallback.Checks.Single(c => c.Name == "托盘预览").Status == "已降级", "whole card fallback");
Check(Report(x => x["stats"]!["disk_usage_ready"] = false).Tone == "Bad", "registration without readiness");
Check(Report(x => x["stats"]!["anti_revoke_active"] = false).Tone == "Bad", "enabled but inactive");
Check(Report(x => x["settings"]!["anti_revoke"] = false).Tone == "Bad", "disabled but still active");
var mutedOff = Report(x =>
{
    x["settings"]!["mute_notifications_when_hidden"] = false;
    x["hooks"]!.AsObject().Remove("tray_unread_set_items");
    x["stats"]!["tray_preview_filtered"] = 2;
});
Check(mutedOff.Checks.Count(c => c.Status == "已关闭") == 2 && mutedOff.Tone == "Good", "intentional opt-out");
Check(mutedOff.Checks.Single(c => c.Name == "聊天数据管理").Status == "已加载", "storage independent of mute");
var storageOff = Report(x =>
{
    x["settings"]!["hide_disk_usage_when_hidden"] = false;
    x["stats"]!["disk_usage_filtered"] = 7;
    x["stats"]!["disk_usage_ready"] = false;
    x["hooks"]!.AsObject().Remove("disk_usage_build");
});
Check(storageOff.Checks.Single(c => c.Name == "聊天数据管理") is { Status: "已关闭", Tone: "Muted" },
    "storage opt-out takes precedence over past filtering and unavailable components");
Check(storageOff.Tone == "Good" && storageOff.Checks.Single(c => c.Name == "托盘预览").Status == "已加载",
    "disabling storage does not disable tray preview or indicate failure");
var oldStorage = Report(x => x["settings"]!.AsObject().Remove("hide_disk_usage_when_hidden"));
Check(oldStorage.Tone == "Warning" && oldStorage.Checks.Single(c => c.Name == "聊天数据管理").Status == "待核验",
    "a legacy core cannot confirm the storage setting");
var malformedStorage = Report(x => x["settings"]!["hide_disk_usage_when_hidden"] = "false");
Check(malformedStorage.Checks.Single(c => c.Name == "聊天数据管理").Status == "待核验",
    "a malformed storage option does not confirm the setting");
Console.WriteLine($"Health checks passed: {passed}");
