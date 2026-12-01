#include <Windows.h>

#include <filesystem>
#include <iostream>
#include <string>

#include "injector.h"
#include "ipc_client.h"
#include "multi_instance.h"
#include "wechat_detector.h"
#include "wechat_pc_x/protocol.h"
#include "wechat_pc_x/version_util.h"

namespace {

void PrintUsage() {
    std::cout << "WeChat_PC_x Launcher (Target: WeChat PC 4.2.0.13 x64)\n"
              << "Usage:\n"
              << "  WeChat_PC_x.exe --detect                 Detect WeChat 4.x install & running main process\n"
              << "  WeChat_PC_x.exe --inject [pid]           Inject WeChat_PC_x_Core.dll into Weixin.exe\n"
              << "  WeChat_PC_x.exe --status                 Query injected Core DLL status\n"
              << "  WeChat_PC_x.exe --toggle                 Toggle secret friends visibility via IPC\n"
              << "  WeChat_PC_x.exe --friends wxid1,wxid2    Update secret friends list via IPC\n"
              << "  WeChat_PC_x.exe --sessions               List cached sessions (wxid + display_name)\n"
              << "  WeChat_PC_x.exe --find <keyword>         Find friend wxid by alias/nickname/remark\n"
              << "  WeChat_PC_x.exe --multi                  Launch an additional Weixin.exe instance\n"
              << "  WeChat_PC_x.exe --unload                 Safely unload Core DLL from Weixin.exe\n";
}

std::wstring GetSelfDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path().wstring();
}

int CmdDetect() {
    auto install = wpx::WechatDetector::DetectInstallation();
    if (install) {
        std::cout << "[Install] Found WeChat 4.x:\n"
                  << "  BaseDir : " << wpx::WideToUtf8(install->base_dir) << "\n"
                  << "  VerDir  : " << wpx::WideToUtf8(install->version_dir) << "\n"
                  << "  DLL     : " << wpx::WideToUtf8(install->weixin_dll_path) << "\n"
                  << "  Version : " << install->version.ToString() << "\n";
    } else {
        std::cout << "[Install] WeChat 4.x installation not found.\n";
    }

    auto procs = wpx::WechatDetector::EnumerateProcesses();
    std::cout << "\n[Processes] Found " << procs.size() << " Weixin.exe process(es):\n";
    for (const auto& p : procs) {
        std::cout << "  PID=" << p.pid
                  << " | Weixin.dll=" << (p.has_weixin_dll ? "YES" : "no")
                  << " | MainWindow=" << (p.has_main_window ? "YES" : "no")
                  << " | CoreDLL=" << (p.has_core_dll ? "LOADED" : "no") << "\n";
    }

    auto main_proc = wpx::WechatDetector::FindMainProcess();
    if (main_proc) {
        std::cout << "\n[Target] Main Weixin.exe PID = " << main_proc->pid << "\n";
    } else {
        std::cout << "\n[Target] Main Weixin.exe process not running.\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    SetConsoleOutputCP(CP_UTF8);

    if (argc < 2) {
        PrintUsage();
        return 0;
    }

    std::string cmd = argv[1];
    if (cmd == "--detect") {
        return CmdDetect();
    }

    if (cmd == "--inject") {
        DWORD target_pid = 0;
        if (argc >= 3) {
            target_pid = static_cast<DWORD>(std::stoul(argv[2]));
        } else {
            auto main_proc = wpx::WechatDetector::FindMainProcess();
            if (!main_proc) {
                std::cerr << "Error: Could not find main Weixin.exe process.\n";
                return 1;
            }
            if (main_proc->has_core_dll) {
                std::cout << "Core DLL is already loaded in PID " << main_proc->pid << ".\n";
                return 0;
            }
            target_pid = main_proc->pid;
        }

        std::wstring dll_path = (std::filesystem::path(GetSelfDir()) / wpx::kCoreDllName).wstring();
        std::string err;
        if (!wpx::Injector::InjectDll(target_pid, dll_path, err)) {
            std::cerr << "Injection failed: " << err << "\n";
            return 1;
        }
        std::cout << "Injected " << wpx::WideToUtf8(dll_path) << " into PID " << target_pid << ".\n";
        return 0;
    }

    if (cmd == "--friends") {
        std::vector<std::string> friends;
        if (argc >= 3) {
            std::string raw = argv[2];
            size_t start = 0;
            while (start <= raw.size()) {
                size_t comma = raw.find(',', start);
                std::string token = (comma == std::string::npos) ? raw.substr(start) : raw.substr(start, comma - start);
                if (!token.empty()) friends.push_back(token);
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        }
        std::string err;
        auto resp = wpx::IpcClient::SendCommand({{"cmd", "set_friends"}, {"friends", friends}}, err);
        if (!resp) {
            std::cerr << "IPC error: " << err << "\n";
            return 1;
        }
        std::cout << resp->dump(2) << "\n";
        return 0;
    }

    if (cmd == "--sessions") {
        std::string err;
        auto resp = wpx::IpcClient::SendCommand({{"cmd", "list_sessions"}}, err);
        if (!resp) {
            std::cerr << "IPC error: " << err << "\n";
            return 1;
        }
        std::cout << resp->dump(2) << "\n";
        return 0;
    }

    if (cmd == "--multi") {
        auto install = wpx::WechatDetector::DetectInstallation();
        if (!install) {
            std::cerr << "Error: WeChat 4.x installation not found.\n";
            return 1;
        }
        std::wstring exe_path = (std::filesystem::path(install->base_dir) / L"Weixin.exe").wstring();
        std::string msg;
        if (!wpx::MultiInstance::LaunchNewInstance(exe_path, msg)) {
            std::cerr << "Multi-instance launch failed: " << msg << "\n";
            return 1;
        }
        std::cout << msg << "\n";
        return 0;
    }

    if (cmd == "--find") {
        if (argc < 3) {
            std::cerr << "Usage: WeChat_PC_x.exe --find <keyword>\n";
            return 1;
        }
        std::string err;
        auto resp = wpx::IpcClient::SendCommand({{"cmd", "find_friend"}, {"query", argv[2]}}, err);
        if (!resp) {
            std::cerr << "IPC error: " << err << "\n";
            return 1;
        }
        std::cout << resp->dump(2) << "\n";
        return 0;
    }

    if (cmd == "--status" || cmd == "--toggle" || cmd == "--unload") {
        std::string ipc_cmd = cmd.substr(2);
        std::string err;
        auto resp = wpx::IpcClient::SendCommand({{"cmd", ipc_cmd}}, err);
        if (!resp) {
            std::cerr << "IPC error: " << err << "\n";
            return 1;
        }
        std::cout << resp->dump(2) << "\n";
        return 0;
    }

    PrintUsage();
    return 1;
}
