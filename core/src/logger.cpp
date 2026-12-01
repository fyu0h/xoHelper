#include "logger.h"

#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>

namespace wpx {

namespace {
std::mutex g_log_mutex;
std::ofstream g_log_file;
}  // namespace

Logger& Logger::Instance() {
    static Logger inst;
    return inst;
}

void Logger::Init(const std::wstring& log_file_path) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file.is_open()) {
        g_log_file.close();
    }
    g_log_file.open(log_file_path, std::ios::out | std::ios::app);
}

void Logger::Info(const std::string& msg) { Write("INFO", msg); }
void Logger::Warn(const std::string& msg) { Write("WARN", msg); }
void Logger::Error(const std::string& msg) { Write("ERROR", msg); }

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file.is_open()) {
        g_log_file.flush();
        g_log_file.close();
    }
}

void Logger::Write(const char* level, const std::string& msg) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char ts[32]{};
    std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file.is_open()) {
        g_log_file << "[" << ts << "] [" << level << "] " << msg << "\n";
        g_log_file.flush();
    }
}

}  // namespace wpx
