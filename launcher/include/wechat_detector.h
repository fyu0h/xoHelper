#pragma once

#include <Windows.h>

#include <optional>
#include <string>
#include <vector>

#include "wechat_pc_x/version_util.h"

namespace wpx {

struct WeixinInstallInfo {
    std::wstring base_dir;
    std::wstring version_dir;
    std::wstring weixin_dll_path;
    FileVersion version;
};

struct WeixinProcessInfo {
    DWORD pid = 0;
    bool has_weixin_dll = false;
    bool has_main_window = false;
    bool has_core_dll = false;
    std::wstring exe_path;
    std::wstring weixin_dll_path;
};

class WechatDetector {
public:
    static std::optional<WeixinInstallInfo> DetectInstallation();
    static std::vector<WeixinProcessInfo> EnumerateProcesses();
    static std::optional<WeixinProcessInfo> FindMainProcess();
};

}  // namespace wpx
