#pragma once
#include <filesystem>
#include <string>

namespace servo_tool {
struct Snapshot;

// Recognizes native ServoTool records and delimited time/channel tables by their header.
bool LoadWaveform(const std::filesystem::path& path, Snapshot& destination, std::string& error);
bool SaveWaveformTable(const std::filesystem::path& path, const Snapshot& source, std::string& error);
}
