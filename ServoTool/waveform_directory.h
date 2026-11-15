#pragma once
#include <filesystem>

namespace servo_tool {
std::filesystem::path WaveformDirectory();
// Call only after opening or saving the selected file succeeded.
bool RememberWaveformDirectory(const std::filesystem::path& chosenFile);
}
