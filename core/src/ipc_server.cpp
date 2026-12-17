#include "ipc_server.h"

#include <Windows.h>

#include <nlohmann/json.hpp>

#include "hook_manager.h"
#include "logger.h"
#include "secret_state.h"
#include "wechat_pc_x/protocol.h"

namespace wpx {

IpcServer::~IpcServer() {
    Stop();
}

void IpcServer::SetUnloadCallback(std::function<void()> on_unload) {
    on_unload_ = std::move(on_unload);
}

void IpcServer::SetReloadHotkeyCallback(std::function<void()> on_reload_hotkey) {
    on_reload_hotkey_ = std::move(on_reload_hotkey);
}

bool IpcServer::Start() {
    if (running_.exchange(true)) {
        return true;
    }
    thread_ = std::thread(&IpcServer::ThreadMain, this);
    return true;
}

void IpcServer::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    // Wake up ConnectNamedPipe by briefly connecting as a dummy client.
    HANDLE wake = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (wake != INVALID_HANDLE_VALUE) {
        CloseHandle(wake);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

void IpcServer::ThreadMain() {
    Logger::Instance().Info("IPC server listening on named pipe.");
    while (running_.load()) {
        HANDLE pipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            1,
            8192,
            8192,
            0,
            nullptr);

        if (pipe == INVALID_HANDLE_VALUE) {
            Logger::Instance().Error("CreateNamedPipeW failed, err=" + std::to_string(GetLastError()));
            Sleep(500);
            continue;
        }

        BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!running_.load()) {
            CloseHandle(pipe);
            break;
        }

        if (connected) {
            std::string req;
            char buf[1024]{};
            DWORD bytes_read = 0;
            while (ReadFile(pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
                req.append(buf, bytes_read);
                if (req.find('\n') != std::string::npos) {
                    break;
                }
            }

            if (!req.empty()) {
                std::string resp = HandleRequest(req) + "\n";
                DWORD written = 0;
                WriteFile(pipe, resp.data(), static_cast<DWORD>(resp.size()), &written, nullptr);
                FlushFileBuffers(pipe);
            }
        }

        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
    Logger::Instance().Info("IPC server stopped.");
}

std::string IpcServer::HandleRequest(const std::string& request_json) {
    nlohmann::json resp;
    try {
        auto req = nlohmann::json::parse(request_json);
        std::string cmd = req.value("cmd", "");

        if (cmd == "ping") {
            resp["ok"] = true;
            resp["pong"] = true;
        } else if (cmd == "status") {
            resp["ok"] = true;
            resp["pid"] = GetCurrentProcessId();
            resp["weixin_version"] = HookManager::Instance().GetWeixinVersion();
            resp["hidden"] = SecretState::Instance().IsHidden();
            resp["secret_friends"] = SecretState::Instance().GetSecretFriends();
            auto snap_cfg = SecretState::Instance().GetSettingsSnapshot();
            resp["settings"] = {
                {"hotkey", {{"modifiers", snap_cfg.hotkey.modifiers}, {"key", snap_cfg.hotkey.key}}},
                {"auto_hide_on_focus_loss", snap_cfg.auto_hide_on_focus_loss},
                {"auto_hide_delay_ms", snap_cfg.auto_hide_delay_ms},
                {"dialog_leave_hide_enabled", snap_cfg.dialog_leave_hide_enabled},
                {"dialog_leave_hide_delay_ms", snap_cfg.dialog_leave_hide_delay_ms},
                {"idle_hide_enabled", snap_cfg.idle_hide_enabled},
                {"idle_hide_delay_ms", snap_cfg.idle_hide_delay_ms},
                {"clear_right_pane_on_hide", snap_cfg.clear_right_pane_on_hide},
                {"hide_disk_usage_when_hidden", snap_cfg.hide_disk_usage_when_hidden},
                {"mute_notifications_when_hidden", snap_cfg.mute_notifications_when_hidden},
                {"mute_sound_when_hidden", snap_cfg.mute_sound_when_hidden},
                {"block_voip_when_hidden", snap_cfg.block_voip_when_hidden},
                {"anti_revoke", snap_cfg.anti_revoke},
            };
            nlohmann::json hooks_j = nlohmann::json::object();
            for (const auto& [name, h] : HookManager::Instance().GetHooks()) {
                hooks_j[name] = {{"address", h.address}, {"active", h.active}};
            }
            resp["hooks"] = hooks_j;
            const auto stats = HookManager::Instance().GetRuntimeStats();
            resp["stats"] = {
                {"filter_calls", stats.filter_calls},
                {"last_total_sessions", stats.last_total_sessions},
                {"last_hidden_sessions", stats.last_hidden_sessions},
                {"secret_unread_count", stats.secret_unread_count},
                {"session_ready", stats.session_ready},
                {"session_revision", stats.session_revision},
                {"snapshot_count", stats.snapshot_count},
                {"tray_preview_ready", stats.tray_preview_ready},
                {"disk_usage_ready", stats.disk_usage_ready},
                {"anti_revoke_active", stats.anti_revoke_active},
                {"tray_preview_filtered", stats.tray_preview_filtered},
                {"disk_usage_filtered", stats.disk_usage_filtered},
                {"search_filtered", stats.search_filtered},
            };
        } else if (cmd == "toggle") {
            bool hidden = SecretState::Instance().ToggleHidden();
            resp["ok"] = true;
            resp["hidden"] = hidden;
        } else if (cmd == "set_hidden") {
            bool hidden = req.value("hidden", true);
            SecretState::Instance().SetHidden(hidden);
            resp["ok"] = true;
            resp["hidden"] = SecretState::Instance().IsHidden();
        } else if (cmd == "set_friends") {
            std::vector<std::string> friends;
            if (req.contains("friends") && req["friends"].is_array()) {
                for (const auto& f : req["friends"]) {
                    if (f.is_string()) friends.push_back(f.get<std::string>());
                }
            }
            if (SecretState::Instance().SetSecretFriends(friends)) {
                HookManager::Instance().NotifyVisibilityChanged(SecretState::Instance().IsHidden());
                resp["ok"] = true;
                resp["count"] = friends.size();
            } else {
                resp = {{"ok", false}, {"error", "save_failed"}};
            }
        } else if (cmd == "list_sessions") {
            const auto list = HookManager::Instance().ListSessions(req.value("force_refresh", false));
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& s : list.sessions) {
                arr.push_back({
                    {"wxid", s.wxid},
                    {"display_name", s.display_name},
                    {"is_secret", s.is_secret},
                    {"is_placeholder", s.is_placeholder},
                });
            }
            resp["ok"] = true;
            resp["session_ready"] = list.session_ready;
            resp["session_revision"] = list.session_revision;
            resp["sessions"] = std::move(arr);
        } else if (cmd == "set_options") {
            auto cfg = SecretState::Instance().GetSettingsSnapshot();
            if (req.contains("auto_hide_on_focus_loss") && req["auto_hide_on_focus_loss"].is_boolean()) {
                cfg.auto_hide_on_focus_loss = req["auto_hide_on_focus_loss"].get<bool>();
            }
            if (req.contains("auto_hide_delay_ms") && req["auto_hide_delay_ms"].is_number_unsigned()) {
                cfg.auto_hide_delay_ms = req["auto_hide_delay_ms"].get<uint32_t>();
            }
            if (req.contains("dialog_leave_hide_enabled") && req["dialog_leave_hide_enabled"].is_boolean()) {
                cfg.dialog_leave_hide_enabled = req["dialog_leave_hide_enabled"].get<bool>();
            }
            if (req.contains("dialog_leave_hide_delay_ms") && req["dialog_leave_hide_delay_ms"].is_number_unsigned()) {
                cfg.dialog_leave_hide_delay_ms = req["dialog_leave_hide_delay_ms"].get<uint32_t>();
            }
            if (req.contains("idle_hide_enabled") && req["idle_hide_enabled"].is_boolean()) {
                cfg.idle_hide_enabled = req["idle_hide_enabled"].get<bool>();
            }
            if (req.contains("idle_hide_delay_ms") && req["idle_hide_delay_ms"].is_number_unsigned()) {
                cfg.idle_hide_delay_ms = req["idle_hide_delay_ms"].get<uint32_t>();
            }
            if (req.contains("clear_right_pane_on_hide") && req["clear_right_pane_on_hide"].is_boolean()) {
                cfg.clear_right_pane_on_hide = req["clear_right_pane_on_hide"].get<bool>();
            }
            if (req.contains("hide_disk_usage_when_hidden") && req["hide_disk_usage_when_hidden"].is_boolean()) {
                cfg.hide_disk_usage_when_hidden = req["hide_disk_usage_when_hidden"].get<bool>();
            }
            if (req.contains("mute_notifications_when_hidden") && req["mute_notifications_when_hidden"].is_boolean()) {
                cfg.mute_notifications_when_hidden = req["mute_notifications_when_hidden"].get<bool>();
            }
            if (req.contains("mute_sound_when_hidden") && req["mute_sound_when_hidden"].is_boolean()) {
                cfg.mute_sound_when_hidden = req["mute_sound_when_hidden"].get<bool>();
            }
            if (req.contains("block_voip_when_hidden") && req["block_voip_when_hidden"].is_boolean()) {
                cfg.block_voip_when_hidden = req["block_voip_when_hidden"].get<bool>();
            }
            if (req.contains("anti_revoke") && req["anti_revoke"].is_boolean()) {
                cfg.anti_revoke = req["anti_revoke"].get<bool>();
            }
            if (req.contains("hotkey") && req["hotkey"].is_object()) {
                const auto& hk = req["hotkey"];
                if (hk.contains("modifiers") && hk["modifiers"].is_array()) {
                    cfg.hotkey.modifiers.clear();
                    for (const auto& m : hk["modifiers"]) {
                        if (m.is_string()) cfg.hotkey.modifiers.push_back(m.get<std::string>());
                    }
                }
                if (hk.contains("key") && hk["key"].is_string()) {
                    cfg.hotkey.key = hk["key"].get<std::string>();
                }
            }
            if (SecretState::Instance().UpdateSettings(cfg)) {
                HookManager::Instance().SetAntiRevokeEnabled(cfg.anti_revoke);
                if (on_reload_hotkey_) on_reload_hotkey_();
                resp["ok"] = true;
            } else {
                resp = {{"ok", false}, {"error", "save_failed"}};
            }
        } else if (cmd == "find_friend") {
            std::string query = req.value("query", "");
            auto found = HookManager::Instance().FindFriendsByKeyword(query, 8000);
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& f : found) {
                arr.push_back({
                    {"wxid", f.wxid},
                    {"display_name", f.display_name},
                    {"matched_field", f.matched_field},
                    {"matched_value", f.matched_value},
                });
            }
            resp["ok"] = true;
            resp["matches"] = arr;
        } else if (cmd == "reload_config") {
            SecretState::Instance().ReloadConfig();
            if (on_reload_hotkey_) on_reload_hotkey_();
            resp["ok"] = true;
        } else if (cmd == "unload") {
            resp["ok"] = true;
            resp["unloading"] = true;
            if (on_unload_) {
                std::thread([cb = on_unload_]() {
                    Sleep(50);
                    cb();
                }).detach();
            }
        } else {
            resp["ok"] = false;
            resp["error"] = "Unknown command: " + cmd;
        }
    } catch (const std::exception& e) {
        resp["ok"] = false;
        resp["error"] = e.what();
    }
    return resp.dump();
}

}  // namespace wpx
