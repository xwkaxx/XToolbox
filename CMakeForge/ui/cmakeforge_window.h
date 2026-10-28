/**
 * @file cmakeforge_window.h
 * @brief CMakeForge 窗口绘制接口。
 * 提供独立窗口和嵌入窗口的统一业务入口。
 */
#pragma once

namespace xtoolbox::cmakeforge
{
    // Draws the complete CMakeForge workflow. The caller owns the visibility flag so
    // ImGui's title-bar close button and the application's reopen control stay in sync.
    void ShowCMakeForge(bool* is_open, bool standalone = false);
}
