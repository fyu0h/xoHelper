#pragma once

#include <Windows.h>

#include <string>

namespace wpx {

class Injector {
public:
    static bool InjectDll(DWORD pid, const std::wstring& dll_full_path, std::string& out_error);
};

}  // namespace wpx
