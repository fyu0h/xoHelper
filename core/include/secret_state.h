#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "wechat_pc_x/config.h"

namespace wpx {

class SecretState {
public:
    static SecretState& Instance();

    void LoadConfig(const std::string& settings_path);
    bool ReloadConfig();
    bool SaveConfig() const;

    bool IsHidden() const;
    void SetHidden(bool hidden);
    bool ToggleHidden();
    uint64_t GetRevision() const;
    bool HasSecretFriends() const;

    bool IsSecretFriend(const std::string& wxid) const;
    std::vector<std::string> GetSecretFriends() const;
    [[nodiscard]] bool SetSecretFriends(const std::vector<std::string>& friends);

    HotkeyConfig GetHotkeyConfig() const;
    bool AutoHideOnFocusLoss() const;
    uint32_t AutoHideDelayMs() const;
    bool DialogLeaveHideEnabled() const;
    uint32_t DialogLeaveHideDelayMs() const;
    bool IdleHideEnabled() const;
    uint32_t IdleHideDelayMs() const;
    bool ClearRightPaneOnHide() const;
    bool MuteNotificationsWhenHidden() const;
    bool MuteSoundWhenHidden() const;
    bool BlockVoipWhenHidden() const;
    bool AntiRevokeEnabled() const;
    SettingsConfig GetSettingsSnapshot() const;
    [[nodiscard]] bool UpdateSettings(const SettingsConfig& new_cfg);

    void SetOnVisibilityChanged(std::function<void(bool)> cb);

private:
    SecretState() = default;
    bool CommitSettingsLocked(SettingsConfig next);

    mutable std::mutex mutex_;
    std::string settings_path_;
    SettingsConfig config_;
    std::atomic<bool> is_hidden_{true};
    std::atomic<uint64_t> revision_{1};
    std::function<void(bool)> on_visibility_changed_;
};

}  // namespace wpx
