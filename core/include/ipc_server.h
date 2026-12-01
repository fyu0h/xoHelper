#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace wpx {

class IpcServer {
public:
    IpcServer() = default;
    ~IpcServer();

    void SetUnloadCallback(std::function<void()> on_unload);
    void SetReloadHotkeyCallback(std::function<void()> on_reload_hotkey);

    bool Start();
    void Stop();

private:
    void ThreadMain();
    std::string HandleRequest(const std::string& request_json);

    std::atomic<bool> running_{false};
    std::thread thread_;
    std::function<void()> on_unload_;
    std::function<void()> on_reload_hotkey_;
};

}  // namespace wpx
