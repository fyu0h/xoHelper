using System.Text.Json;
using System.Text.Json.Nodes;

// Revision 0 has only saved IDs. Revisions 1 and 2 differ by one nickname, not row count.
internal static class Sample
{
    static readonly string[] Contacts =
        ["小禾", "陈晓", "Andrea", "周老师", "图书俱乐部", "许清", "阿杰", "🌿 小叶", "设计工作组", "咖啡和茶", "林宁", "Jasmine", "户外摄影小组"];

    static readonly string[] Components =
    [
        "session_list_filter", "session_list_by_key_filter", "session_list_create_cell", "virtual_list_reload",
        "search_result_filter", "search_result_get_item", "tray_mouse_hovered", "tray_unread_set_items",
        "tray_unread_show", "disk_usage_build", "disk_usage_add_attachment", "disk_usage_add_extra",
        "notify_new_msg", "notification_flash_mute", "notification_flash_legacy_mute", "notification_balloon_mute",
        "notify_sound_play", "notification_sound_mute", "notification_sound_ansi_mute", "notification_beep_mute",
        "voip_ui_show_call", "voip_tray_show", "voip_ringtone_play", "chat_clear_current", "anti_revoke_1", "anti_revoke_2"
    ];

    static string Id(int i) => $"wxid_demo_{i + 1:D4}" + (i is 4 or 8 or 12 ? "@chatroom" : "");

    public static JsonObject Sessions(int revision) => JsonSerializer.SerializeToNode(new
    {
        ok = true, session_ready = revision > 0, session_revision = revision,
        sessions = Contacts.Take(revision == 0 ? 2 : Contacts.Length).Select((name, i) => new
        {
            wxid = Id(i), display_name = revision == 0 || (revision == 1 && i == 1) ? Id(i) : name,
            is_secret = i < 2, is_placeholder = revision == 0
        })
    })!.AsObject();

    public static JsonNode Status(int revision, bool degraded = false)
    {
        bool ready = revision > 0;
        return JsonSerializer.SerializeToNode(new
        {
            ok = true, pid = 4321, weixin_version = "4.2.1.11", hidden = true,
            secret_friends = new[] { Id(0), Id(1) },
            hooks = Components.ToDictionary(k => k, k => new
            {
                active = !degraded || k is not ("tray_unread_set_items" or "disk_usage_build")
            }),
            settings = new
            {
                hotkey = new { modifiers = new[] { "Ctrl", "Alt" }, key = "K" },
                auto_hide_on_focus_loss = true, auto_hide_delay_ms = 2300,
                dialog_leave_hide_enabled = true, dialog_leave_hide_delay_ms = 1000,
                idle_hide_enabled = true, idle_hide_delay_ms = 30000, clear_right_pane_on_hide = true,
                hide_disk_usage_when_hidden = true, mute_notifications_when_hidden = true, mute_sound_when_hidden = true,
                block_voip_when_hidden = true, anti_revoke = true
            },
            stats = new
            {
                session_ready = ready, session_revision = revision, snapshot_count = ready ? Contacts.Length : 0,
                last_total_sessions = ready ? Contacts.Length : 0, last_hidden_sessions = ready ? 2 : 0,
                secret_unread_count = ready ? 1 : 0, anti_revoke_active = true,
                tray_preview_ready = !degraded, disk_usage_ready = !degraded,
                tray_preview_filtered = ready ? 2 : 0, disk_usage_filtered = ready ? 4 : 0, search_filtered = ready ? 3 : 0
            }
        })!;
    }
}
