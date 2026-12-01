#pragma once

#include <string>

namespace wpx {

class MultiInstance {
public:
    // Closes WeChat's single-instance mutex handle(s) in existing Weixin.exe processes
    // and launches a new Weixin.exe instance.
    static bool LaunchNewInstance(const std::wstring& weixin_exe_path, std::string& out_msg);
};

}  // namespace wpx
