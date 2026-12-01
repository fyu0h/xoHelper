#pragma once

#include <Windows.h>

#include <string>
#include <unordered_map>

#include "wechat_pc_x/config.h"
#include "wechat_pc_x/version_util.h"

namespace wpx {

struct ResolvedHook {
    std::string name;
    uintptr_t address = 0;
    bool active = false;
};

struct SessionSummary {
    std::string wxid;
    std::string display_name;
    bool is_secret = false;
};

struct FoundFriend {
    std::string wxid;
    std::string display_name;
    std::string matched_field;
    std::string matched_value;
};

class HookManager {
public:
    static HookManager& Instance();

    bool Initialize(const std::string& patterns_json_path);
    void Shutdown();

    std::string GetWeixinVersion() const { return weixin_version_.ToString(); }
    uintptr_t GetWeixinBase() const { return reinterpret_cast<uintptr_t>(weixin_module_); }
    const std::unordered_map<std::string, ResolvedHook>& GetHooks() const { return hooks_; }

    uint64_t GetFilterCalls() const;
    size_t GetLastTotalSessions() const;
    size_t GetLastHiddenSessions() const;
    int32_t GetSecretUnreadCount() const;
    bool IsActiveChatSecret() const;

    // Safely searches current in-memory sessions on the next UI callback (timeout_ms).
    std::vector<FoundFriend> FindFriendsByKeyword(const std::string& keyword, uint32_t timeout_ms = 3000);

    // Returns cached snapshot of sessions (wxid + display_name) for GUI friend picker.
    std::vector<SessionSummary> ListSessions() const;

    // Applies or reverts in-memory anti-revoke patches.
    void SetAntiRevokeEnabled(bool enabled);

    // Called when secret friend visibility toggles.
    void NotifyVisibilityChanged(bool is_hidden);

private:
    HookManager() = default;

    HMODULE weixin_module_ = nullptr;
    FileVersion weixin_version_;
    bool mh_initialized_ = false;
    std::unordered_map<std::string, ResolvedHook> hooks_;
};

}  // namespace wpx
