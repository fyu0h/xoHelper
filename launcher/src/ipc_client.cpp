#include "ipc_client.h"

#include <Windows.h>

#include "wechat_pc_x/protocol.h"

namespace wpx {

std::optional<nlohmann::json> IpcClient::SendCommand(const nlohmann::json& request,
                                                     std::string& out_error) {
    if (!WaitNamedPipeW(kPipeName, 1500)) {
        out_error = "Core DLL IPC pipe not available (is WeChat_PC_x_Core.dll injected?).";
        return std::nullopt;
    }

    HANDLE pipe = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        out_error = "CreateFileW on IPC pipe failed (err=" + std::to_string(GetLastError()) + ").";
        return std::nullopt;
    }

    std::string payload = request.dump() + "\n";
    DWORD written = 0;
    if (!WriteFile(pipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr)) {
        out_error = "WriteFile to IPC pipe failed.";
        CloseHandle(pipe);
        return std::nullopt;
    }

    std::string resp_str;
    char buf[1024]{};
    DWORD bytes_read = 0;
    while (ReadFile(pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
        resp_str.append(buf, bytes_read);
        if (resp_str.find('\n') != std::string::npos) {
            break;
        }
    }
    CloseHandle(pipe);

    try {
        return nlohmann::json::parse(resp_str);
    } catch (const std::exception& e) {
        out_error = std::string("Invalid JSON response: ") + e.what();
        return std::nullopt;
    }
}

}  // namespace wpx
