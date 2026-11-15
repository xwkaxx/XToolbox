#pragma once
#include "scope_appearance.h"
namespace servo_tool {
// Call after loading the main font, before ImGui::NewFrame().
void InitializeScopeAppearance();
const ScopeAppearance& CurrentScopeAppearance();
void OpenScopeAppearanceSettings();
void DrawScopeAppearanceSettings();
void PushScopePlotFont(); // caller must ImGui::PopFont() after EndPlot()
const std::string& ScopeAppearanceNotice();
}
