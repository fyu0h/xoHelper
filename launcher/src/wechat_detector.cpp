#include "wechat_detector.h"

#include <Psapi.h>
#include <TlHelp32.h>

#include <algorithm>
#include <filesystem>
#include <unordered_set>

#include "wechat_pc_x/protocol.h"

namespace wpx {

namespace {

namespace fs = std::filesystem;

std::wstring ReadRegistryString(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return {};
    }
    DWORD type = 0;
    DWORD size = 0;
    std::wstring result;
    if (RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && size >= sizeof(wchar_t)) {
        result.resize(size / sizeof(wchar_t));
        if (RegQueryValueExW(key, value_name, nullptr, &type,
                             reinterpret_cast<LPBYTE>(result.data()), &size) == ERROR_SUCCESS) {
            while (!result.empty() && result.back() == L'\0') {
                result.pop_back();
            }
        } else {
            result.clear();
        }
    }
    RegCloseKey(key);
    return result;
}

std::wstring StripQuotes(std::wstring s) {
    s.erase(std::remove(s.begin(), s.end(), L'"'), s.end());
    return s;
}

std::optional<WeixinInstallInfo> ResolveVersionDir(const fs::path& base_dir) {
    std::error_code ec;
    if (!fs::exists(base_dir, ec) || !fs::is_directory(base_dir, ec)) {
        return std::nullopt;
    }

    std::vector<fs::directory_entry> subdirs;
    for (const auto& entry : fs::directory_iterator(base_dir, ec)) {
        if (entry.is_directory(ec)) {
            subdirs.push_back(entry);
        }
    }

    // Sort by last_write_time descending (mirrors RevokeMsgPatcher's WeixinModifier strategy).
    std::sort(subdirs.begin(), subdirs.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
        std::error_code e1, e2;
        return a.last_write_time(e1) > b.last_write_time(e2);
    });

    for (const auto& dir : subdirs) {
        fs::path dll_path = dir.path() / kTargetModuleName;
        if (fs::exists(dll_path, ec)) {
            WeixinInstallInfo info;
            info.base_dir = base_dir.wstring();
            info.version_dir = dir.path().wstring();
            info.weixin_dll_path = dll_path.wstring();
            GetBinaryFileVersion(info.weixin_dll_path, info.version);
            return info;
        }
    }
    return std::nullopt;
}

struct WindowEnumContext {
    std::unordered_set<DWORD> pids_with_visible_windows;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 100 || (rc.bottom - rc.top) < 100) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0) {
        auto* ctx = reinterpret_cast<WindowEnumContext*>(lparam);
        ctx->pids_with_visible_windows.insert(pid);
    }
    return TRUE;
}

}  // namespace

std::optional<WeixinInstallInfo> WechatDetector::DetectInstallation() {
    std::vector<fs::path> candidates;

    // 1. Registry lookup (WOW6432Node and native HKLM/HKCU Uninstall keys).
    const wchar_t* reg_paths[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Weixin",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Weixin",
    };
    for (const wchar_t* subkey : reg_paths) {
        std::wstring uninstall = StripQuotes(ReadRegistryString(HKEY_LOCAL_MACHINE, subkey, L"UninstallString"));
        if (!uninstall.empty()) {
            candidates.push_back(fs::path(uninstall).parent_path());
        }
        std::wstring loc = StripQuotes(ReadRegistryString(HKEY_LOCAL_MACHINE, subkey, L"InstallLocation"));
        if (!loc.empty()) {
            candidates.push_back(fs::path(loc));
        }
    }

    // 2. Fallback: scan logical drives for default Tencent\Weixin paths.
    DWORD drive_mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((drive_mask & (1u << i)) == 0) continue;
        wchar_t root[4] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', L'\0'};
        candidates.push_back(fs::path(root) / L"Program Files" / L"Tencent" / L"Weixin");
        candidates.push_back(fs::path(root) / L"Program Files (x86)" / L"Tencent" / L"Weixin");
    }

    for (const auto& base : candidates) {
        if (auto info = ResolveVersionDir(base)) {
            return info;
        }
    }
    return std::nullopt;
}

std::vector<WeixinProcessInfo> WechatDetector::EnumerateProcesses() {
    std::vector<WeixinProcessInfo> result;

    WindowEnumContext win_ctx;
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&win_ctx));

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return result;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Weixin.exe") != 0) {
                continue;
            }
            WeixinProcessInfo info;
            info.pid = pe.th32ProcessID;
            info.has_main_window = win_ctx.pids_with_visible_windows.count(info.pid) > 0;

            HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, info.pid);
            if (proc) {
                wchar_t exe_buf[MAX_PATH]{};
                DWORD exe_len = MAX_PATH;
                if (QueryFullProcessImageNameW(proc, 0, exe_buf, &exe_len)) {
                    info.exe_path = exe_buf;
                }

                HMODULE mods[1024]{};
                DWORD needed = 0;
                if (EnumProcessModulesEx(proc, mods, sizeof(mods), &needed, LIST_MODULES_64BIT)) {
                    DWORD count = needed / sizeof(HMODULE);
                    if (count > 1024) count = 1024;
                    for (DWORD i = 0; i < count; ++i) {
                        wchar_t mod_path[MAX_PATH]{};
                        if (GetModuleFileNameExW(proc, mods[i], mod_path, MAX_PATH) > 0) {
                            std::wstring fname = fs::path(mod_path).filename().wstring();
                            if (_wcsicmp(fname.c_str(), kTargetModuleName) == 0) {
                                info.has_weixin_dll = true;
                                info.weixin_dll_path = mod_path;
                            } else if (_wcsicmp(fname.c_str(), kCoreDllName) == 0) {
                                info.has_core_dll = true;
                            }
                        }
                    }
                }
                CloseHandle(proc);
            }
            result.push_back(std::move(info));
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return result;
}

std::optional<WeixinProcessInfo> WechatDetector::FindMainProcess() {
    auto procs = EnumerateProcesses();
    // Prefer the process that both loads Weixin.dll and owns a visible main window.
    for (const auto& p : procs) {
        if (p.has_weixin_dll && p.has_main_window) {
            return p;
        }
    }
    // Fallback: any process with Weixin.dll loaded (e.g. minimized to tray).
    for (const auto& p : procs) {
        if (p.has_weixin_dll) {
            return p;
        }
    }
    return std::nullopt;
}

}  // namespace wpx
