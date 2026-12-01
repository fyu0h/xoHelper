#include <Windows.h>

#include <atomic>
#include <filesystem>
#include <string>

#include "hook_manager.h"
#include "hotkey_manager.h"
#include "ipc_server.h"
#include "logger.h"
#include "secret_state.h"
#include "wechat_pc_x/version_util.h"

namespace {

HMODULE g_self_module = nullptr;
HANDLE g_shutdown_event = nullptr;
std::atomic<bool> g_unloading{false};

std::filesystem::path GetDllDirectory(HMODULE mod) {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(mod, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

DWORD WINAPI CoreMainThread(LPVOID) {
    auto base_dir = GetDllDirectory(g_self_module);
    wpx::Logger::Instance().Init((base_dir / L"WeChat_PC_x_Core.log").wstring());
    wpx::Logger::Instance().Info("=== WeChat_PC_x_Core attached (PID=" +
                                 std::to_string(GetCurrentProcessId()) + ") ===");

    auto settings_path = wpx::WideToUtf8((base_dir / L"config" / L"settings.json").wstring());
    auto patterns_path = wpx::WideToUtf8((base_dir / L"config" / L"patterns.json").wstring());

    wpx::SecretState::Instance().LoadConfig(settings_path);
    wpx::SecretState::Instance().SetOnVisibilityChanged([](bool is_hidden) {
        wpx::HookManager::Instance().NotifyVisibilityChanged(is_hidden);
    });

    wpx::HookManager::Instance().Initialize(patterns_path);

    wpx::HotkeyManager hotkey_mgr;
    hotkey_mgr.Start();

    wpx::IpcServer ipc;
    ipc.SetReloadHotkeyCallback([&hotkey_mgr]() { hotkey_mgr.ReloadHotkey(); });
    ipc.SetUnloadCallback([]() {
        if (!g_unloading.exchange(true) && g_shutdown_event) {
            SetEvent(g_shutdown_event);
        }
    });
    ipc.Start();

    if (g_shutdown_event) {
        WaitForSingleObject(g_shutdown_event, INFINITE);
    }

    wpx::Logger::Instance().Info("Shutting down WeChat_PC_x_Core...");
    ipc.Stop();
    hotkey_mgr.Stop();
    wpx::HookManager::Instance().Shutdown();
    wpx::Logger::Instance().Info("=== WeChat_PC_x_Core detached ===");
    wpx::Logger::Instance().Shutdown();

    if (g_shutdown_event) {
        CloseHandle(g_shutdown_event);
        g_shutdown_event = nullptr;
    }

    FreeLibraryAndExitThread(g_self_module, 0);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_self_module = hModule;
        g_shutdown_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE hThread = CreateThread(nullptr, 0, CoreMainThread, nullptr, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        }
    }
    return TRUE;
}
