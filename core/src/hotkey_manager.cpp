#include "hotkey_manager.h"

#include <algorithm>
#include <cctype>
#include <string>

#include "hook_manager.h"
#include "logger.h"
#include "secret_state.h"

namespace wpx {

namespace {
constexpr int kHotkeyId = 0x5750;  // 'WP'
constexpr UINT kMsgReloadHotkey = WM_APP + 1;
constexpr UINT_PTR kFocusTimerId = 1;
constexpr UINT kFocusCheckIntervalMs = 250;
}  // namespace

HotkeyManager::~HotkeyManager() {
    Stop();
}

bool HotkeyManager::Start() {
    if (running_.exchange(true)) {
        return true;
    }
    thread_ = std::thread(&HotkeyManager::ThreadMain, this);
    return true;
}

void HotkeyManager::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (thread_id_ != 0) {
        PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    thread_id_ = 0;
    msg_hwnd_ = nullptr;
}

bool HotkeyManager::ReloadHotkey() {
    if (!running_.load() || thread_id_ == 0) {
        return false;
    }
    return PostThreadMessageW(thread_id_, kMsgReloadHotkey, 0, 0) != FALSE;
}

bool HotkeyManager::ParseHotkey(const HotkeyConfig& cfg, UINT& out_mods, UINT& out_vk) {
    out_mods = MOD_NOREPEAT;
    for (std::string m : cfg.modifiers) {
        std::transform(m.begin(), m.end(), m.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (m == "CTRL" || m == "CONTROL") out_mods |= MOD_CONTROL;
        else if (m == "ALT") out_mods |= MOD_ALT;
        else if (m == "SHIFT") out_mods |= MOD_SHIFT;
        else if (m == "WIN") out_mods |= MOD_WIN;
    }

    std::string k = cfg.key;
    std::transform(k.begin(), k.end(), k.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    if (k.size() == 1 && ((k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) {
        out_vk = static_cast<UINT>(k[0]);
        return true;
    }
    if (k.size() >= 2 && k[0] == 'F') {
        try {
            int fnum = std::stoi(k.substr(1));
            if (fnum >= 1 && fnum <= 12) {
                out_vk = static_cast<UINT>(VK_F1 + (fnum - 1));
                return true;
            }
        } catch (...) {
            return false;
        }
    }
    return false;
}

bool HotkeyManager::IsCurrentProcessForeground() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
}

void HotkeyManager::ThreadMain() {
    thread_id_ = GetCurrentThreadId();
    // Force message queue creation.
    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    auto register_current = [&]() {
        UnregisterHotKey(nullptr, kHotkeyId);
        UINT mods = 0;
        UINT vk = 0;
        auto cfg = SecretState::Instance().GetHotkeyConfig();
        if (!ParseHotkey(cfg, mods, vk)) {
            Logger::Instance().Error("Failed to parse hotkey config, falling back to Ctrl+Alt+Shift+H");
            mods = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
            vk = 'H';
        }
        if (RegisterHotKey(nullptr, kHotkeyId, mods, vk)) {
            Logger::Instance().Info("Registered global hotkey (key=" + cfg.key + ")");
        } else {
            Logger::Instance().Error("RegisterHotKey failed, err=" + std::to_string(GetLastError()));
        }
    };

    register_current();
    UINT_PTR timer = SetTimer(nullptr, kFocusTimerId, kFocusCheckIntervalMs, nullptr);
    ULONGLONG focus_lost_since = 0;
    ULONGLONG inactive_dialog_since = 0;
    bool had_active_secret_dialog = false;

    while (running_.load()) {
        BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret <= 0) {
            break;
        }
        if (msg.message == WM_HOTKEY && msg.wParam == kHotkeyId) {
            bool now_hidden = SecretState::Instance().ToggleHidden();
            focus_lost_since = 0;
            inactive_dialog_since = 0;
            had_active_secret_dialog = false;
            Logger::Instance().Info(std::string("Global hotkey pressed -> ") +
                                    (now_hidden ? "HIDDEN" : "VISIBLE"));
        } else if (msg.message == kMsgReloadHotkey) {
            register_current();
        } else if (msg.message == WM_TIMER) {
            if (!SecretState::Instance().IsHidden()) {
                const ULONGLONG now = GetTickCount64();
                bool hid_now = false;

                // 1. Focus-loss auto-hide
                if (SecretState::Instance().AutoHideOnFocusLoss()) {
                    if (IsCurrentProcessForeground()) {
                        focus_lost_since = 0;
                    } else {
                        const uint32_t delay_ms = SecretState::Instance().AutoHideDelayMs();
                        if (delay_ms == 0) {
                            Logger::Instance().Info("WeChat lost focus (0ms) -> auto-hiding secret friends");
                            SecretState::Instance().SetHidden(true);
                            focus_lost_since = 0;
                            inactive_dialog_since = 0;
                            had_active_secret_dialog = false;
                            hid_now = true;
                        } else if (focus_lost_since == 0) {
                            focus_lost_since = now;
                        } else if (now - focus_lost_since >= delay_ms) {
                            Logger::Instance().Info("WeChat lost focus -> auto-hiding secret friends");
                            SecretState::Instance().SetHidden(true);
                            focus_lost_since = 0;
                            inactive_dialog_since = 0;
                            had_active_secret_dialog = false;
                            hid_now = true;
                        }
                    }
                } else {
                    focus_lost_since = 0;
                }

                // 2. Idle / inactive secret-friend dialog auto-hide (0ms = immediate hide on leaving secret dialog)
                if (!hid_now && SecretState::Instance().IdleHideEnabled()) {
                    const ULONGLONG idle_ms = static_cast<ULONGLONG>(SecretState::Instance().IdleHideDelayMs());

                    // 2a. User input idle timeout (when delay > 0, hides if user walks away)
                    if (idle_ms > 0) {
                        LASTINPUTINFO lii{};
                        lii.cbSize = sizeof(lii);
                        if (GetLastInputInfo(&lii)) {
                            const DWORD input_idle_ms = GetTickCount() - lii.dwTime;
                            if (static_cast<ULONGLONG>(input_idle_ms) >= idle_ms) {
                                Logger::Instance().Info("User input idle timeout -> auto-hiding secret friends");
                                SecretState::Instance().SetHidden(true);
                                focus_lost_since = 0;
                                inactive_dialog_since = 0;
                                had_active_secret_dialog = false;
                                hid_now = true;
                            }
                        }
                    }

                    // 2b. Secret-friend dialog not active inside WeChat
                    if (!hid_now) {
                        if (HookManager::Instance().IsActiveChatSecret()) {
                            had_active_secret_dialog = true;
                            inactive_dialog_since = 0;
                        } else {
                            // If 0ms and user already entered a secret chat then clicked away -> hide immediately.
                            // If user just pressed hotkey and hasn't clicked a secret chat yet, allow a short grace window (5s)
                            // so they have time to click the friend when delay is set to 0ms.
                            const ULONGLONG effective_ms =
                                (had_active_secret_dialog || idle_ms >= 5000ULL) ? idle_ms : 5000ULL;
                            if (effective_ms == 0) {
                                Logger::Instance().Info("Left secret-friend dialog (0ms) -> auto-hiding secret friends");
                                SecretState::Instance().SetHidden(true);
                                focus_lost_since = 0;
                                inactive_dialog_since = 0;
                                had_active_secret_dialog = false;
                            } else if (inactive_dialog_since == 0) {
                                inactive_dialog_since = now;
                            } else if (now - inactive_dialog_since >= effective_ms) {
                                Logger::Instance().Info("Secret-friend dialog inactive timeout -> auto-hiding secret friends");
                                SecretState::Instance().SetHidden(true);
                                focus_lost_since = 0;
                                inactive_dialog_since = 0;
                                had_active_secret_dialog = false;
                            }
                        }
                    }
                } else if (!hid_now) {
                    inactive_dialog_since = 0;
                }
            } else {
                focus_lost_since = 0;
                inactive_dialog_since = 0;
                had_active_secret_dialog = false;
            }
        }
    }

    if (timer) {
        KillTimer(nullptr, timer);
    }
    UnregisterHotKey(nullptr, kHotkeyId);
    Logger::Instance().Info("HotkeyManager thread exited");
}

}  // namespace wpx
