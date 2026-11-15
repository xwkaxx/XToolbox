#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace servo_tool {
struct Snapshot;

// CSV/TSV single-line fields. Preserve doubled quotes and empty trailing cells.
bool ReadDelimitedFields(std::string_view line, char delimiter, std::vector<std::string>& fields);
void WriteDelimitedCell(std::ostream& out, const std::string& text, char delimiter);

// Parse the native device CSV format. Replace the snapshot only on success.
bool ParseScopeCsv(std::string_view contents, Snapshot& destination, std::string& error);
bool SaveScopeCsv(const std::filesystem::path& path, const Snapshot& record, std::string& error);
// Used by both native CSV and time/channel table writers.
bool WriteWaveformBytes(const std::filesystem::path& path, const std::string& bytes, std::string& error);
}
