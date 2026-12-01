#pragma once

#include <Windows.h>

#include <atomic>
#include <thread>

namespace wpx {

class HotkeyManager {
public:
    HotkeyManager() = default;
    ~HotkeyManager();

    bool Start();
    void Stop();
    bool ReloadHotkey();

private:
    void ThreadMain();
    static bool ParseHotkey(const struct HotkeyConfig& cfg, UINT& out_mods, UINT& out_vk);
    bool IsCurrentProcessForeground() const;

    std::atomic<bool> running_{false};
    std::thread thread_;
    DWORD thread_id_ = 0;
    HWND msg_hwnd_ = nullptr;
};

}  // namespace wpx
