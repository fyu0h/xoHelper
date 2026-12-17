using System.Text.Json.Nodes;

namespace WeChat_PC_x_GUI;

public record HealthCheck(string Name, string Detail, string Status, string Tone);

public record HealthReport(string Title, string Detail, string Tone, IReadOnlyList<HealthCheck> Checks)
{
    // Older cores omit readiness flags. Missing information must not become a success.
    private static bool? Flag(JsonObject? source, string key) =>
        source?[key] is JsonValue value && value.TryGetValue<bool>(out var result) ? result : null;

    private static long? Count(JsonObject? source, string key)
    {
        if (source?[key] is not JsonValue value) return null;
        if (value.TryGetValue<long>(out var n) && n >= 0) return n;
        if (value.TryGetValue<int>(out var i) && i >= 0) return i;
        return null;
    }

    public static HealthReport Evaluate(JsonNode? status)
    {
        if (status is not JsonObject root || Flag(root, "ok") != true)
        {
            var offline = status is null;
            var detail = offline ? "请打开微信并连接核心后再检查。" : "未收到有效状态，请重新连接核心。";
            var tone = offline ? "Muted" : "Bad";
            return new(offline ? "未连接" : "状态异常", detail, tone,
                [new("核心连接", detail, offline ? "未连接" : "异常", tone)]);
        }

        var hooks = root["hooks"] as JsonObject;
        var stats = root["stats"] as JsonObject;
        var settings = root["settings"] as JsonObject;
        var hidden = Flag(root, "hidden");
        var saved = (root["secret_friends"] as JsonArray)?.Count;
        var ready = Flag(stats, "session_ready");
        var snapshot = Count(stats, "snapshot_count");
        var total = Count(stats, "last_total_sessions");
        var filtered = Count(stats, "last_hidden_sessions");
        bool Active(string key) => Flag(hooks?[key] as JsonObject, "active") == true;
        bool? Option(string key) => Flag(settings, key);

        HealthCheck SessionCheck()
        {
            const string name = "会话列表";
            var main = Active("session_list_filter");
            var keyed = Active("session_list_by_key_filter");
            if (!main && !keyed)
                return new(name, "会话过滤未加载，请检查微信版本是否兼容。", "未加载", "Bad");
            if (!main || !keyed)
                return new(name, "仅部分会话列表支持过滤，请检查版本。", "已降级", "Warning");
            if (ready is null || snapshot is null || total is null || filtered is null)
                return new(name, "核心未返回完整统计，请换用新版后重连。", "待核验", "Warning");
            if (!ready.Value || total == 0 || snapshot == 0)
                return new(name, "请打开微信聊天页并刷新会话列表。", "等待数据", "Info");
            if (hidden is null || saved is null || filtered > total)
                return new(name, "显隐状态或统计不完整，请重新同步。", "待核验", "Warning");
            if (!hidden.Value)
                return new(name, "当前为显示模式，名单中的会话可见。", "可见", "Muted");
            if (saved == 0)
                return new(name, "勾选需要隐藏的会话并保存名单。", "待配置", "Info");
            if (filtered == 0)
                return new(name, "当前会话未匹配名单，请核对账号或备注。", "未匹配", "Warning");
            if (filtered < saved)
                return new(name, $"已保存 {saved} 项，当前只过滤了 {filtered} 个会话，请核对待匹配项。", "部分匹配", "Warning");
            return new(name, $"最近一次读取的 {total} 个会话中已过滤 {filtered} 个。", "已过滤", "Good");
        }

        HealthCheck Feature(string name, string detail, string[] required, bool? enabled = true,
            string? capability = null, string? counter = null)
        {
            var confirmed = capability is null ? true : Flag(stats, capability);
            if (enabled is null)
                return new(name, "未收到开关状态，请重新连接。", "待核验", "Warning");
            if (!enabled.Value)
            {
                if (capability == "anti_revoke_active" && confirmed == true)
                    return new(name, "关闭设置与实际状态不一致，请重新连接。", "异常", "Bad");
                return new(name, "可在设置中开启。", "已关闭", "Muted");
            }

            var loaded = required.Count(Active);
            if (capability == "tray_preview_ready" && (confirmed != true || loaded != required.Length)
                && (Active("tray_mouse_hovered") || Active("tray_unread_show")))
            {
                if (confirmed == false)
                    return new(name, "隐藏模式下将屏蔽整张卡片，普通预览也会隐藏。", "已降级", "Warning");
                return new(name, "未确认逐条过滤，请更新核心后重连。", "待核验", "Warning");
            }
            if (loaded < required.Length)
            {
                if (loaded == 0 || confirmed == false)
                    return new(name, "缺少必要组件，请检查微信版本是否兼容。", "未加载", "Bad");
                return new(name, $"仅加载 {loaded}/{required.Length} 个组件，请检查版本。", "已降级", "Warning");
            }
            if (confirmed is null)
                return new(name, "当前核心未报告实际状态，请更新后重连。", "待核验", "Warning");
            if (!confirmed.Value)
                return new(name, "组件已加载但未启用，请重新连接核心。", "异常", "Bad");
            if (capability == "anti_revoke_active")
                return new(name, detail, "已启用", "Good");

            // Counters describe past events in this connection, not a live end-to-end test.
            if (counter is not null && hidden == true && saved > 0 && Count(stats, counter) is > 0 and var events)
                return new(name, $"本次连接已记录 {events} 次过滤。", "已过滤", "Good");
            return new(name, detail, "已加载", "Info");
        }

        var sessions = SessionCheck();
        var visual = Option("mute_notifications_when_hidden");
        HealthCheck[] checks =
        [
            sessions,
            Feature("列表刷新", "切换显隐后刷新微信会话列表。",
                ["session_list_create_cell", "virtual_list_reload"]),
            Feature("全局搜索", "隐藏时过滤搜索结果和常用联系人。",
                ["search_result_filter", "search_result_get_item"], counter: "search_filtered"),
            Feature("托盘预览", "隐藏时仅保留普通聊天的预览。",
                ["tray_unread_set_items", "tray_unread_show"], visual, "tray_preview_ready", "tray_preview_filtered"),
            Feature("聊天数据管理", "更改设置或切换显隐后，请重新进入微信存储空间。",
                ["disk_usage_build", "disk_usage_add_attachment", "disk_usage_add_extra"],
                Option("hide_disk_usage_when_hidden"), "disk_usage_ready", "disk_usage_filtered"),
            Feature("闪烁与气泡", "隐藏时抑制密友消息的闪烁和气泡。",
                ["notify_new_msg", "notification_flash_mute", "notification_flash_legacy_mute", "notification_balloon_mute"], visual),
            Feature("消息提示音", "隐藏时静音密友消息。",
                ["notify_new_msg", "notify_sound_play", "notification_sound_mute", "notification_sound_ansi_mute", "notification_beep_mute"],
                Option("mute_sound_when_hidden")),
            Feature("语音与视频通话", "隐藏时屏蔽密友来电弹窗与铃声。",
                ["voip_ui_show_call", "voip_tray_show", "voip_ringtone_play"], Option("block_voip_when_hidden")),
            Feature("右侧清屏", "隐藏时清空正在显示的密友聊天窗口。",
                ["chat_clear_current", "session_list_create_cell"], Option("clear_right_pane_on_hide")),
            Feature("防撤回", "核心已确认开启防撤回。",
                ["anti_revoke_1", "anti_revoke_2"], Option("anti_revoke"), "anti_revoke_active")
        ];

        var issues = checks.Count(c => c.Tone is "Bad" or "Warning");
        var severity = checks.Any(c => c.Tone == "Bad") ? "Bad" : "Warning";
        if (hidden == false)
            return new("当前可见", issues > 0 ? $"当前未隐藏会话，另有 {issues} 项需要检查。" : "切换到隐藏模式后开始过滤名单。",
                issues > 0 ? severity : "Info", checks);
        if (sessions.Tone == "Bad")
            return new("会话过滤异常", sessions.Detail, "Bad", checks);
        if (sessions.Status == "等待数据")
            return new("等待会话同步", issues > 0 ? $"尚未获取会话，另有 {issues} 项需要检查。" : sessions.Detail,
                issues > 0 ? severity : "Info", checks);
        if (sessions.Status == "未匹配" && issues == 1)
            return new("会话未匹配", sessions.Detail, "Warning", checks);
        if (sessions.Status == "部分匹配" && issues == 1)
            return new("部分会话待核对", sessions.Detail, "Warning", checks);
        if (issues > 0)
            return new("有项目待检查", $"请查看自检中标出的 {issues} 项。", severity, checks);
        if (saved == 0)
            return new("待设置名单", sessions.Detail, "Info", checks);
        return new("会话已过滤", sessions.Detail, "Good", checks);
    }
}
