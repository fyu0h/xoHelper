#include "multi_instance.h"

#include <Windows.h>
#include <TlHelp32.h>
#include <winternl.h>

#include <string>
#include <unordered_set>
#include <vector>

namespace wpx {

namespace {

constexpr ULONG kSystemExtendedHandleInformation = 64;
constexpr ULONG kObjectNameInformation = 1;
constexpr NTSTATUS kStatusInfoLengthMismatch = static_cast<NTSTATUS>(0xC0000004L);

struct SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX_LOCAL {
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};

struct SYSTEM_HANDLE_INFORMATION_EX_LOCAL {
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX_LOCAL Handles[1];
};

using NtQuerySystemInformationFn = NTSTATUS(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
using NtQueryObjectFn = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

std::unordered_set<DWORD> GetWeixinPids() {
    std::unordered_set<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Weixin.exe") == 0) {
                pids.insert(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

int CloseWeixinInstanceMutexes() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return 0;
    auto nt_qsi = reinterpret_cast<NtQuerySystemInformationFn>(
        GetProcAddress(ntdll, "NtQuerySystemInformation"));
    auto nt_qo = reinterpret_cast<NtQueryObjectFn>(
        GetProcAddress(ntdll, "NtQueryObject"));
    if (!nt_qsi || !nt_qo) return 0;

    auto pids = GetWeixinPids();
    if (pids.empty()) return 0;

    ULONG buf_size = 1024 * 1024 * 4;
    std::vector<BYTE> buf(buf_size);
    NTSTATUS status = 0;
    while ((status = nt_qsi(kSystemExtendedHandleInformation, buf.data(), buf_size, &buf_size)) ==
           kStatusInfoLengthMismatch) {
        buf_size += 1024 * 1024;
        buf.resize(buf_size);
    }
    if (status < 0) return 0;

    auto* info = reinterpret_cast<SYSTEM_HANDLE_INFORMATION_EX_LOCAL*>(buf.data());
    int closed = 0;
    std::vector<BYTE> name_buf(2048);

    for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
        const auto& h = info->Handles[i];
        DWORD pid = static_cast<DWORD>(h.UniqueProcessId);
        if (pids.find(pid) == pids.end()) continue;

        // Skip synchronous pipe/file handles with known hanging access masks.
        if (h.GrantedAccess == 0x0012019F || h.GrantedAccess == 0x001A019F ||
            h.GrantedAccess == 0x00120189 || h.GrantedAccess == 0x00100000) {
            continue;
        }

        HANDLE proc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
        if (!proc) continue;

        HANDLE dup = nullptr;
        if (DuplicateHandle(proc, reinterpret_cast<HANDLE>(h.HandleValue),
                            GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            ULONG ret_len = 0;
            if (nt_qo(dup, kObjectNameInformation, name_buf.data(),
                      static_cast<ULONG>(name_buf.size()), &ret_len) >= 0) {
                auto* uni = reinterpret_cast<UNICODE_STRING*>(name_buf.data());
                if (uni->Buffer && uni->Length > 0) {
                    std::wstring obj_name(uni->Buffer, uni->Length / sizeof(wchar_t));
                    if (obj_name.find(L"App_Instance_Identity_Mutex_Name") != std::wstring::npos ||
                        obj_name.find(L"WeChat_Global_Config_Mutex") != std::wstring::npos) {
                        CloseHandle(dup);
                        dup = nullptr;
                        HANDLE close_dup = nullptr;
                        if (DuplicateHandle(proc, reinterpret_cast<HANDLE>(h.HandleValue),
                                            GetCurrentProcess(), &close_dup, 0, FALSE,
                                            DUPLICATE_CLOSE_SOURCE)) {
                            if (close_dup) CloseHandle(close_dup);
                            ++closed;
                        }
                    }
                }
            }
            if (dup) CloseHandle(dup);
        }
        CloseHandle(proc);
    }
    return closed;
}

}  // namespace

bool MultiInstance::LaunchNewInstance(const std::wstring& weixin_exe_path, std::string& out_msg) {
    int closed = CloseWeixinInstanceMutexes();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + weixin_exe_path + L"\"";
    if (!CreateProcessW(weixin_exe_path.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &si, &pi)) {
        out_msg = "CreateProcessW failed (err=" + std::to_string(GetLastError()) + ").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    out_msg = "Closed " + std::to_string(closed) + " instance mutex(es) and launched new Weixin.exe (PID=" +
              std::to_string(pi.dwProcessId) + ").";
    return true;
}

}  // namespace wpx
