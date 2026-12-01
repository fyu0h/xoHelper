#include "injector.h"

#include <filesystem>

namespace wpx {

bool Injector::InjectDll(DWORD pid, const std::wstring& dll_full_path, std::string& out_error) {
    if (!std::filesystem::exists(dll_full_path)) {
        out_error = "DLL file does not exist.";
        return false;
    }

    HANDLE proc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
            PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!proc) {
        out_error = "OpenProcess failed (err=" + std::to_string(GetLastError()) +
                    "). Try running as Administrator if Weixin is elevated.";
        return false;
    }

    const size_t byte_size = (dll_full_path.size() + 1) * sizeof(wchar_t);
    LPVOID remote_mem = VirtualAllocEx(proc, nullptr, byte_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_mem) {
        out_error = "VirtualAllocEx failed (err=" + std::to_string(GetLastError()) + ").";
        CloseHandle(proc);
        return false;
    }

    if (!WriteProcessMemory(proc, remote_mem, dll_full_path.c_str(), byte_size, nullptr)) {
        out_error = "WriteProcessMemory failed (err=" + std::to_string(GetLastError()) + ").";
        VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto load_lib = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    if (!load_lib) {
        out_error = "Failed to resolve LoadLibraryW.";
        VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }

    HANDLE thread = CreateRemoteThread(proc, nullptr, 0, load_lib, remote_mem, 0, nullptr);
    if (!thread) {
        out_error = "CreateRemoteThread failed (err=" + std::to_string(GetLastError()) + ").";
        VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }

    WaitForSingleObject(thread, 5000);
    DWORD exit_code = 0;
    GetExitCodeThread(thread, &exit_code);

    CloseHandle(thread);
    VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
    CloseHandle(proc);

    if (exit_code == 0) {
        out_error = "Remote LoadLibraryW returned NULL.";
        return false;
    }
    return true;
}

}  // namespace wpx
