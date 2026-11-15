#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace servo_tool {
struct ProjectSignal {
    uint16_t id;
    std::string name, unit;
    uint8_t encoding;
    uint16_t slot = 0; // Optional display number in the project catalog.
};

struct SignalPreset {
    std::string name;
    std::vector<uint16_t> signals;
};

struct SignalCatalog {
    std::string name;
    std::vector<ProjectSignal> signals;
    std::vector<SignalPreset> presets;

    const ProjectSignal* Find(uint16_t id) const {
        for (const auto& signal : signals)
            if (signal.id == id) return &signal;
        return nullptr;
    }
};

inline const char* SignalTypeName(uint8_t encoding) {
    switch (encoding) {
    case 2: return "I32";
    case 3: return "U32";
    case 4: return "F32";
    default: return "未知";
    }
}

// On failure the current catalog remains usable.
bool LoadSignalCatalog(const std::filesystem::path& path, SignalCatalog& destination, std::string& error);
}
