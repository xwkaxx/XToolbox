#pragma once
#include "imgui.h"
#include <array>
#include <filesystem>
#include <string>

namespace servo_tool {
enum class ScopeColor {
    Background, Frame, XBackground, XGrid, XText, YBackground, YGrid, YText,
    LegendBackground, LegendText, CursorA, CursorB, Crosshair, Count
};
struct ScopeAppearance {
    std::array<ImVec4,static_cast<size_t>(ScopeColor::Count)> colors;
    int font = 0; // bundled Source Han Sans, SimSun, Microsoft YaHei
    int fontSize = 18; // logical pixels; ImGui applies the monitor DPI scale
    ScopeAppearance();
    ImVec4& Color(ScopeColor color) { return colors[static_cast<size_t>(color)]; }
    const ImVec4& Color(ScopeColor color) const { return colors[static_cast<size_t>(color)]; }
    bool IsValid() const;
    static ScopeAppearance Light();
};
std::filesystem::path ScopeAppearancePath();
// A missing file uses defaults. A malformed file is reported and left intact.
bool LoadScopeAppearance(const std::filesystem::path& path, ScopeAppearance& appearance, std::string& error);
bool SaveScopeAppearance(const std::filesystem::path& path, const ScopeAppearance& appearance, std::string& error);
}
