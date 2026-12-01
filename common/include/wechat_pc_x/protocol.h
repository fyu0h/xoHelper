#pragma once

#include <string>

namespace wpx {

inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\WeChat_PC_x_IPC_v1";
inline constexpr wchar_t kCoreDllName[] = L"WeChat_PC_x_Core.dll";
inline constexpr char kTargetAppName[] = "Weixin";
inline constexpr wchar_t kTargetModuleName[] = L"Weixin.dll";

// JSON IPC commands sent over kPipeName (newline-delimited UTF-8 JSON):
//   {"cmd": "ping"}
//   {"cmd": "status"}
//   {"cmd": "toggle"}
//   {"cmd": "set_hidden", "hidden": true|false}
//   {"cmd": "set_friends", "friends": ["wxid_xxx", ...]}
//   {"cmd": "reload_config"}
//   {"cmd": "unload"}

}  // namespace wpx
