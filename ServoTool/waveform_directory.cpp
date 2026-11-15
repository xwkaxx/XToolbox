#include "waveform_directory.h"
#include "signal_profile_path.h"
#include "scope_csv.h"
#include "servo_paths.h"
#include <fstream>

namespace servo_tool {
namespace {
std::filesystem::path PreferencePath(const wchar_t* fileName) {
    const auto directory = ServoConfigDirectory();
    return directory.empty() ? directory : directory / fileName;
}

std::filesystem::path ReadPreference(const wchar_t* fileName) {
    std::ifstream input(PreferencePath(fileName), std::ios::binary | std::ios::ate);
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 4 * 32768) return {};
    std::string utf8(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(utf8.data(), size) || utf8.find('\0') != std::string::npos) return {};
    try {
        auto path = std::filesystem::u8path(utf8);
        if (path.is_absolute()) return path;
    } catch (const std::system_error&) {
        // A damaged preference must not prevent opening the file picker.
    }
    return {};
}

std::filesystem::path& LastDirectory() {
    static std::filesystem::path directory = ReadPreference(L"waveform-directory.txt");
    return directory;
}
bool WritePreference(const wchar_t* fileName, const std::filesystem::path& value) {
    const auto file = PreferencePath(fileName);
    if (file.empty() || !value.is_absolute()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) return false;
    std::string error;
    try {
        return WriteWaveformBytes(file, value.u8string(), error);
    } catch (const std::system_error&) {
        return false;
    }
}
}

std::filesystem::path WaveformDirectory() {
    std::error_code ec;
    const auto& last = LastDirectory();
    if (!last.empty() && std::filesystem::is_directory(last, ec)) return last;

    const auto executable = ServoExecutableDirectory();
    if (executable.empty()) return {};
    const auto folder = executable / L"Waveforms";
    std::filesystem::create_directories(folder, ec);
    return ec ? executable : folder;
}

bool RememberWaveformDirectory(const std::filesystem::path& chosenFile) {
    const auto directory = chosenFile.parent_path();
    if (!directory.is_absolute()) return false;
    LastDirectory() = directory;
    return WritePreference(L"waveform-directory.txt", directory);
}

std::filesystem::path DefaultSignalProfilePath() {
    const auto executable = ServoExecutableDirectory();
    return executable.empty() ? executable : executable / L"profiles" / L"servo-slots-v1.json";
}

std::filesystem::path SignalProfilePath() {
    const auto saved = ReadPreference(L"signal-profile.txt");
    return saved.empty() ? DefaultSignalProfilePath() : saved;
}

bool RememberSignalProfilePath(const std::filesystem::path& profile) {
    return WritePreference(L"signal-profile.txt", profile);
}
}
