#pragma once
#include <filesystem>

namespace servo_tool {
std::filesystem::path DefaultSignalProfilePath();
std::filesystem::path SignalProfilePath();
bool RememberSignalProfilePath(const std::filesystem::path& profile);
}
