#pragma once

#include <Windows.h>

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace wpx {

struct FileVersion {
    uint16_t major = 0;
    uint16_t minor = 0;
    uint16_t build = 0;
    uint16_t revision = 0;

    std::string ToString() const {
        return std::to_string(major) + "." + std::to_string(minor) + "." +
               std::to_string(build) + "." + std::to_string(revision);
    }

    auto operator<=>(const FileVersion&) const = default;

    static FileVersion Parse(const std::string& text) {
        FileVersion v;
        std::array<uint16_t*, 4> parts = {&v.major, &v.minor, &v.build, &v.revision};
        std::stringstream ss(text);
        std::string token;
        size_t idx = 0;
        while (std::getline(ss, token, '.') && idx < parts.size()) {
            try {
                int val = std::stoi(token);
                if (val >= 0 && val <= 65535) {
                    *parts[idx] = static_cast<uint16_t>(val);
                }
            } catch (...) {
                break;
            }
            ++idx;
        }
        return v;
    }
};

inline bool GetBinaryFileVersion(const std::wstring& file_path, FileVersion& out_version) {
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(file_path.c_str(), &handle);
    if (size == 0) {
        return false;
    }
    std::vector<BYTE> buffer(size);
    if (!GetFileVersionInfoW(file_path.c_str(), handle, size, buffer.data())) {
        return false;
    }
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<LPVOID*>(&info), &len) || !info) {
        return false;
    }
    out_version.major = HIWORD(info->dwFileVersionMS);
    out_version.minor = LOWORD(info->dwFileVersionMS);
    out_version.build = HIWORD(info->dwFileVersionLS);
    out_version.revision = LOWORD(info->dwFileVersionLS);
    return true;
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                     nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        out.data(), needed);
    return out;
}

}  // namespace wpx
