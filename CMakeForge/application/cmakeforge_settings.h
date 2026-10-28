/**
 * @file cmakeforge_settings.h
 * @brief CMakeForge 的可持久化界面偏好与兼容加载边界。
 * 保留原工具的 LocalAppData 路径和 v1–v14 格式，不依赖 ImGui。
 */
#pragma once

#include <string>

namespace xtoolbox::cmakeforge
{
    // Serializable UI state restored when CMakeForge is opened in a later session.
    struct CMakeForgeSettings
    {
        std::string project_root;
        std::string project_name;
        int build_system_index = 0;
        int processor_index = 3;
        int float_abi_index = 0;
        int fpu_type_index = 0;
        std::string cpu_flags = "-mcpu=cortex-m4 -mthumb";
        std::string preprocessor_definitions;
        bool generate_vscode_files = true;
        int vscode_intellisense_provider_index = 0;
        bool clangd_inlay_hints = true;
        bool clangd_header_insertion = false;
        bool clangd_argument_placeholders = false;
        int vscode_debug_server_index = 0;
        std::string jlink_device;
        std::string jlink_server_path;
        std::string stlink_server_path;
        std::string stm32cubeprogrammer_path;
        std::string arm_gcc_path;
        int toolchain_kind_index = 0;
        std::string toolchain_paths[3];
    };

    // Loads the last saved settings from LocalAppData. A missing file means that the
    // user has not configured CMakeForge yet and is therefore not an error.
    bool LoadCMakeForgeSettings(CMakeForgeSettings& settings);

    // Saves settings under the current user's local application-data directory so
    // rebuilds and changes to the process working directory do not lose them.
    // Writes a temporary file before replacing the previous settings; main thread only.
    bool SaveCMakeForgeSettings(const CMakeForgeSettings& settings);
}
