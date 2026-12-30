cmake_minimum_required(VERSION 3.20)
project(WeChat_PC_x VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "WeChat_PC_x targets Windows x64 (WeChat 4.x Weixin.dll).")
endif()

add_compile_definitions(
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)

if(MSVC)
    add_compile_options(/utf-8 /W4 /permissive-)
endif()

# Vendored dependencies
add_subdirectory(third_party/minhook)

# Shared header-only library
add_library(wechat_pc_x_common INTERFACE)
target_include_directories(wechat_pc_x_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/common/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

# Core DLL (injected into Weixin.exe main process)
add_library(WeChat_PC_x_Core SHARED
    core/src/dllmain.cpp
    core/src/logger.cpp
    core/src/pattern_scanner.cpp
    core/src/secret_state.cpp
    core/src/hotkey_manager.cpp
    core/src/ipc_server.cpp
    core/src/hook_manager.cpp
)
target_include_directories(WeChat_PC_x_Core PRIVATE core/include)
target_link_libraries(WeChat_PC_x_Core PRIVATE wechat_pc_x_common minhook version user32)
set_target_properties(WeChat_PC_x_Core PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Launcher / Injector CLI
add_executable(WeChat_PC_x
    launcher/src/main.cpp
    launcher/src/wechat_detector.cpp
    launcher/src/injector.cpp
    launcher/src/ipc_client.cpp
    launcher/src/multi_instance.cpp
)
target_include_directories(WeChat_PC_x PRIVATE launcher/include)
target_link_libraries(WeChat_PC_x PRIVATE wechat_pc_x_common version psapi advapi32)
set_target_properties(WeChat_PC_x PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Copy config directory next to output binaries
add_custom_command(TARGET WeChat_PC_x POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:WeChat_PC_x>/config"
)

option(BUILD_TESTING "Build local regression tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    add_executable(pattern_scanner_test tests/pattern_scanner_test.cpp core/src/pattern_scanner.cpp)
    target_include_directories(pattern_scanner_test PRIVATE core/include)
    add_test(NAME pattern_scanner COMMAND pattern_scanner_test)
    add_executable(tray_preview_test tests/tray_preview_test.cpp)
    target_include_directories(tray_preview_test PRIVATE core/include)
    add_test(NAME tray_preview COMMAND tray_preview_test)
    add_executable(disk_usage_filter_test tests/disk_usage_filter_test.cpp)
    target_include_directories(disk_usage_filter_test PRIVATE core/include)
    add_test(NAME disk_usage_filter COMMAND disk_usage_filter_test)
    add_executable(session_snapshot_test tests/session_snapshot_test.cpp)
    target_include_directories(session_snapshot_test PRIVATE core/include)
    add_test(NAME session_snapshot COMMAND session_snapshot_test)
    add_executable(settings_save_test tests/settings_save_test.cpp core/src/secret_state.cpp core/src/logger.cpp)
    target_include_directories(settings_save_test PRIVATE core/include)
    target_link_libraries(settings_save_test PRIVATE wechat_pc_x_common)
    add_test(NAME settings_save COMMAND settings_save_test)
endif()
