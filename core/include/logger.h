#pragma once

#include <string>

namespace wpx {

class Logger {
public:
    static Logger& Instance();
    void Init(const std::wstring& log_file_path);
    void Info(const std::string& msg);
    void Warn(const std::string& msg);
    void Error(const std::string& msg);
    void Shutdown();

private:
    Logger() = default;
    void Write(const char* level, const std::string& msg);
};

}  // namespace wpx
