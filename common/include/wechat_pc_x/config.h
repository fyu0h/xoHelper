#pragma once

#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

namespace wpx {

struct HotkeyConfig {
    std::vector<std::string> modifiers = {"CTRL", "ALT", "SHIFT"};
    std::string key = "H";
};

struct SettingsConfig {
    HotkeyConfig hotkey;
    bool auto_hide_on_focus_loss = true;
    uint32_t auto_hide_delay_ms = 1500;
    bool dialog_leave_hide_enabled = true;
    uint32_t dialog_leave_hide_delay_ms = 1000;
    bool idle_hide_enabled = true;
    uint32_t idle_hide_delay_ms = 30000;
    bool clear_right_pane_on_hide = true;
    bool mute_notifications_when_hidden = true;
    bool mute_sound_when_hidden = true;
    bool block_voip_when_hidden = true;
    bool anti_revoke = true;
    std::unordered_set<std::string> secret_friends;

    static SettingsConfig LoadFromFile(const std::string& path) {
        SettingsConfig cfg;
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            return cfg;
        }
        try {
            nlohmann::json j;
            ifs >> j;
            if (j.contains("hotkey") && j["hotkey"].is_object()) {
                const auto& hk = j["hotkey"];
                if (hk.contains("modifiers") && hk["modifiers"].is_array()) {
                    cfg.hotkey.modifiers.clear();
                    for (const auto& m : hk["modifiers"]) {
                        if (m.is_string()) {
                            cfg.hotkey.modifiers.push_back(m.get<std::string>());
                        }
                    }
                }
                if (hk.contains("key") && hk["key"].is_string()) {
                    cfg.hotkey.key = hk["key"].get<std::string>();
                }
            }
            if (j.contains("auto_hide_on_focus_loss") && j["auto_hide_on_focus_loss"].is_boolean()) {
                cfg.auto_hide_on_focus_loss = j["auto_hide_on_focus_loss"].get<bool>();
            }
            if (j.contains("auto_hide_delay_ms") && j["auto_hide_delay_ms"].is_number_unsigned()) {
                cfg.auto_hide_delay_ms = j["auto_hide_delay_ms"].get<uint32_t>();
            }
            if (j.contains("dialog_leave_hide_enabled") && j["dialog_leave_hide_enabled"].is_boolean()) {
                cfg.dialog_leave_hide_enabled = j["dialog_leave_hide_enabled"].get<bool>();
            }
            if (j.contains("dialog_leave_hide_delay_ms") && j["dialog_leave_hide_delay_ms"].is_number_unsigned()) {
                cfg.dialog_leave_hide_delay_ms = j["dialog_leave_hide_delay_ms"].get<uint32_t>();
            }
            if (j.contains("idle_hide_enabled") && j["idle_hide_enabled"].is_boolean()) {
                cfg.idle_hide_enabled = j["idle_hide_enabled"].get<bool>();
            }
            if (j.contains("idle_hide_delay_ms") && j["idle_hide_delay_ms"].is_number_unsigned()) {
                cfg.idle_hide_delay_ms = j["idle_hide_delay_ms"].get<uint32_t>();
            } else if (j.contains("idle_hide_seconds") && j["idle_hide_seconds"].is_number_unsigned()) {
                cfg.idle_hide_delay_ms = j["idle_hide_seconds"].get<uint32_t>() * 1000u;
            }
            if (j.contains("clear_right_pane_on_hide") && j["clear_right_pane_on_hide"].is_boolean()) {
                cfg.clear_right_pane_on_hide = j["clear_right_pane_on_hide"].get<bool>();
            }
            if (j.contains("mute_notifications_when_hidden") && j["mute_notifications_when_hidden"].is_boolean()) {
                cfg.mute_notifications_when_hidden = j["mute_notifications_when_hidden"].get<bool>();
            }
            if (j.contains("mute_sound_when_hidden") && j["mute_sound_when_hidden"].is_boolean()) {
                cfg.mute_sound_when_hidden = j["mute_sound_when_hidden"].get<bool>();
            }
            if (j.contains("block_voip_when_hidden") && j["block_voip_when_hidden"].is_boolean()) {
                cfg.block_voip_when_hidden = j["block_voip_when_hidden"].get<bool>();
            }
            if (j.contains("anti_revoke") && j["anti_revoke"].is_boolean()) {
                cfg.anti_revoke = j["anti_revoke"].get<bool>();
            }
            if (j.contains("secret_friends") && j["secret_friends"].is_array()) {
                for (const auto& item : j["secret_friends"]) {
                    if (item.is_string() && !item.get<std::string>().empty()) {
                        cfg.secret_friends.insert(item.get<std::string>());
                    }
                }
            }
        } catch (...) {
            // Fall back to defaults on parse error.
        }
        return cfg;
    }

    bool SaveToFile(const std::string& path) const {
        nlohmann::json j;
        j["hotkey"] = {
            {"modifiers", hotkey.modifiers},
            {"key", hotkey.key},
        };
        j["auto_hide_on_focus_loss"] = auto_hide_on_focus_loss;
        j["auto_hide_delay_ms"] = auto_hide_delay_ms;
        j["dialog_leave_hide_enabled"] = dialog_leave_hide_enabled;
        j["dialog_leave_hide_delay_ms"] = dialog_leave_hide_delay_ms;
        j["idle_hide_enabled"] = idle_hide_enabled;
        j["idle_hide_delay_ms"] = idle_hide_delay_ms;
        j["clear_right_pane_on_hide"] = clear_right_pane_on_hide;
        j["mute_notifications_when_hidden"] = mute_notifications_when_hidden;
        j["mute_sound_when_hidden"] = mute_sound_when_hidden;
        j["block_voip_when_hidden"] = block_voip_when_hidden;
        j["anti_revoke"] = anti_revoke;
        j["secret_friends"] = std::vector<std::string>(secret_friends.begin(), secret_friends.end());
        std::ofstream ofs(path);
        if (!ofs.is_open()) {
            return false;
        }
        ofs << j.dump(2) << "\n";
        return ofs.good();
    }
};

struct HookPatternEntry {
    std::string name;
    std::string description;
    std::string pattern;  // e.g. "48 89 5C 24 ?? 57 48 83 EC 20"
    int64_t offset = 0;
    size_t wxid_offset = 0x160;
    bool enabled = false;
};

struct VersionPatternProfile {
    std::string version;
    std::string start_version;
    std::string end_version;
    std::unordered_map<std::string, HookPatternEntry> hooks;
};

struct PatternDatabase {
    int schema_version = 1;
    std::string target_module = "Weixin.dll";
    std::vector<VersionPatternProfile> versions;

    static std::optional<PatternDatabase> LoadFromFile(const std::string& path) {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            return std::nullopt;
        }
        try {
            nlohmann::json j;
            ifs >> j;
            PatternDatabase db;
            db.schema_version = j.value("schema_version", 1);
            if (j.contains("apps") && j["apps"].contains("Weixin")) {
                const auto& app = j["apps"]["Weixin"];
                db.target_module = app.value("target_module", "Weixin.dll");
                if (app.contains("versions") && app["versions"].is_array()) {
                    for (const auto& v : app["versions"]) {
                        VersionPatternProfile prof;
                        prof.version = v.value("version", "");
                        prof.start_version = v.value("start_version", "");
                        prof.end_version = v.value("end_version", "");
                        if (v.contains("hooks") && v["hooks"].is_object()) {
                            for (const auto& [k, hv] : v["hooks"].items()) {
                                HookPatternEntry entry;
                                entry.name = k;
                                entry.description = hv.value("description", "");
                                entry.pattern = hv.value("pattern", "");
                                entry.offset = hv.value("offset", int64_t{0});
                                entry.wxid_offset = hv.value("wxid_offset", size_t{0x160});
                                entry.enabled = hv.value("enabled", false);
                                prof.hooks[k] = std::move(entry);
                            }
                        }
                        db.versions.push_back(std::move(prof));
                    }
                }
            }
            return db;
        } catch (...) {
            return std::nullopt;
        }
    }
};

}  // namespace wpx
