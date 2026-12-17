#include "secret_state.h"

#include <utility>

#include "logger.h"

namespace wpx {

SecretState& SecretState::Instance() {
    static SecretState inst;
    return inst;
}

void SecretState::LoadConfig(const std::string& settings_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_path_ = settings_path;
    config_ = SettingsConfig::LoadFromFile(settings_path_);
    Logger::Instance().Info("Loaded settings from " + settings_path_ +
                            ", secret_friends=" + std::to_string(config_.secret_friends.size()));
}

bool SecretState::ReloadConfig() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (settings_path_.empty()) {
        return false;
    }
    config_ = SettingsConfig::LoadFromFile(settings_path_);
    revision_.fetch_add(1, std::memory_order_acq_rel);
    Logger::Instance().Info("Reloaded settings, secret_friends=" +
                            std::to_string(config_.secret_friends.size()));
    return true;
}

bool SecretState::SaveConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (settings_path_.empty()) {
        return false;
    }
    return config_.SaveToFile(settings_path_);
}

bool SecretState::IsHidden() const {
    return is_hidden_.load(std::memory_order_acquire);
}

void SecretState::SetHidden(bool hidden) {
    bool prev = is_hidden_.exchange(hidden, std::memory_order_acq_rel);
    if (prev != hidden) {
        revision_.fetch_add(1, std::memory_order_acq_rel);
        Logger::Instance().Info(std::string("Secret mode visibility changed: ") +
                                (hidden ? "HIDDEN" : "VISIBLE"));
        std::function<void(bool)> cb;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cb = on_visibility_changed_;
        }
        if (cb) {
            cb(hidden);
        }
    }
}

bool SecretState::ToggleHidden() {
    bool next = !IsHidden();
    SetHidden(next);
    return next;
}

uint64_t SecretState::GetRevision() const {
    return revision_.load(std::memory_order_acquire);
}

bool SecretState::HasSecretFriends() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !config_.secret_friends.empty();
}

bool SecretState::IsSecretFriend(const std::string& wxid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.secret_friends.find(wxid) != config_.secret_friends.end();
}

std::vector<std::string> SecretState::GetSecretFriends() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::vector<std::string>(config_.secret_friends.begin(), config_.secret_friends.end());
}

bool SecretState::CommitSettingsLocked(SettingsConfig next) {
    if (settings_path_.empty() || !next.SaveToFile(settings_path_)) {
        Logger::Instance().Warn("Could not save settings. Keeping the previous configuration.");
        return false;
    }
    config_ = std::move(next);
    revision_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool SecretState::SetSecretFriends(const std::vector<std::string>& friends) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto next = config_;
    next.secret_friends.clear();
    for (const auto& f : friends) {
        if (!f.empty()) {
            next.secret_friends.insert(f);
        }
    }
    if (!CommitSettingsLocked(std::move(next))) return false;
    Logger::Instance().Info("Updated secret_friends count=" +
                            std::to_string(config_.secret_friends.size()));
    return true;
}

HotkeyConfig SecretState::GetHotkeyConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.hotkey;
}

bool SecretState::AutoHideOnFocusLoss() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.auto_hide_on_focus_loss;
}

uint32_t SecretState::AutoHideDelayMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.auto_hide_delay_ms;
}

bool SecretState::DialogLeaveHideEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.dialog_leave_hide_enabled;
}

uint32_t SecretState::DialogLeaveHideDelayMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.dialog_leave_hide_delay_ms;
}

bool SecretState::IdleHideEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.idle_hide_enabled;
}

uint32_t SecretState::IdleHideDelayMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.idle_hide_delay_ms;
}

bool SecretState::ClearRightPaneOnHide() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.clear_right_pane_on_hide;
}

bool SecretState::MuteNotificationsWhenHidden() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.mute_notifications_when_hidden;
}

bool SecretState::MuteSoundWhenHidden() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.mute_sound_when_hidden;
}

bool SecretState::BlockVoipWhenHidden() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.block_voip_when_hidden;
}

bool SecretState::AntiRevokeEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.anti_revoke;
}

SettingsConfig SecretState::GetSettingsSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

bool SecretState::UpdateSettings(const SettingsConfig& new_cfg) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!CommitSettingsLocked(new_cfg)) return false;
    }
    Logger::Instance().Info("Updated settings via IPC.");
    return true;
}

void SecretState::SetOnVisibilityChanged(std::function<void(bool)> cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    on_visibility_changed_ = std::move(cb);
}

}  // namespace wpx
