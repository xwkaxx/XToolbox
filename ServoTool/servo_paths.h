#pragma once
#include <Windows.h>
#include <filesystem>

namespace servo_tool {
inline std::filesystem::path ServoExecutableDirectory() {
    wchar_t path[32768];
    const DWORD size = GetModuleFileNameW(nullptr, path, _countof(path));
    if (!size || size >= _countof(path)) return {};
    return std::filesystem::path(path).parent_path();
}

inline std::filesystem::path ServoConfigDirectory() {
    wchar_t path[32768];
    const DWORD size = GetEnvironmentVariableW(L"XTOOLBOX_SERVOTOOL_CONFIG_DIR", path, _countof(path));
    if (size >= _countof(path)) return {};
    if (size) return path;
    const auto directory = ServoExecutableDirectory();
    return directory.empty() ? directory : directory / L"config" / L"ServoTool";
}
}
