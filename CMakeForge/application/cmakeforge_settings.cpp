/**
 * @file cmakeforge_settings.cpp
 * @brief 用户偏好序列化、旧版本兼容与安全替换。
 * 原路径和格式保持兼容，迁移后自动恢复已有 CMakeForge 配置。
 */
#include "cmakeforge_settings.h"

#include <Windows.h>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <utility>

namespace xtoolbox::cmakeforge
{
    namespace
    {
        // Keep user-specific settings outside both the source tree and generated target
        // projects: %LOCALAPPDATA%/XToolbox/CMakeForge/settings.ini.
        std::filesystem::path GetSettingsFile()
        {
            const DWORD required = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
            if (required == 0)
                return {};

            std::wstring local_app_data(required, L'\0');
            const DWORD written = GetEnvironmentVariableW(
                L"LOCALAPPDATA",
                local_app_data.data(),
                required);
            if (written == 0 || written >= required)
                return {};

            local_app_data.resize(written);
            return std::filesystem::path(local_app_data) /
                   "XToolbox" / "CMakeForge" / "settings.ini";
        }
    }

    bool LoadCMakeForgeSettings(CMakeForgeSettings& settings)
    {
        const std::filesystem::path settings_file = GetSettingsFile();
        if (settings_file.empty())
            return false;

        std::ifstream input(settings_file, std::ios::binary);
        // The settings file is created lazily on the first edit.
        if (!input)
        {
            std::error_code error;
            const bool exists = std::filesystem::exists(settings_file, error);
            return !exists && !error;
        }

        int version = 0;
        CMakeForgeSettings loaded;
        // New fields are appended to the file and guarded by their version so
        // settings written by earlier XToolbox releases remain usable.
        if (!(input >> version) || (version < 1 || version > 14) ||
            !(input >> std::quoted(loaded.project_root)) ||
            !(input >> std::quoted(loaded.project_name)) ||
            !(input >> loaded.processor_index))
        {
            return false;
        }

        if (version >= 2 &&
            (!(input >> loaded.float_abi_index) ||
             !(input >> loaded.fpu_type_index)))
        {
            return false;
        }

        if (!(input >> std::quoted(loaded.cpu_flags)) ||
            !(input >> std::quoted(loaded.preprocessor_definitions)))
        {
            return false;
        }

        if (version >= 3 && !(input >> loaded.generate_vscode_files))
            return false;

        if (version >= 4 && !(input >> loaded.vscode_debug_server_index))
            return false;

        if (version >= 5 && !(input >> std::quoted(loaded.jlink_device)))
            return false;

        if (version >= 6 &&
            (!(input >> std::quoted(loaded.stlink_server_path)) ||
             !(input >> std::quoted(loaded.stm32cubeprogrammer_path))))
        {
            return false;
        }

        if (version >= 7 && !(input >> loaded.vscode_intellisense_provider_index))
            return false;

        if (version >= 8 && !(input >> std::quoted(loaded.arm_gcc_path)))
            return false;

        if (version >= 9 && !(input >> loaded.clangd_inlay_hints))
            return false;

        if (version >= 10 &&
            !(input >> std::quoted(loaded.jlink_server_path)))
        {
            return false;
        }

        if (version >= 11 && !(input >> loaded.clangd_header_insertion))
            return false;

        if (version >= 12 && !(input >> loaded.clangd_argument_placeholders))
            return false;

        if (version >= 13 &&
            (!(input >> loaded.build_system_index) ||
             loaded.build_system_index < 0 || loaded.build_system_index > 1))
        {
            return false;
        }

        if (version >= 14)
        {
            if (!(input >> loaded.toolchain_kind_index) ||
                loaded.toolchain_kind_index < 0 || loaded.toolchain_kind_index > 2)
                return false;
            for (auto& path : loaded.toolchain_paths)
            {
                if (!(input >> std::quoted(path)))
                    return false;
            }
        }
        else
        {
            // Preserve the previously selected clangd compiler as the Arm installation.
            loaded.toolchain_paths[0] = loaded.arm_gcc_path;
        }

        // Replace the caller's state only after the entire file is known to be valid.
        settings = std::move(loaded);
        return true;
    }

    bool SaveCMakeForgeSettings(const CMakeForgeSettings& settings)
    {
        const std::filesystem::path settings_file = GetSettingsFile();
        if (settings_file.empty())
            return false;

        std::error_code error;
        std::filesystem::create_directories(settings_file.parent_path(), error);
        if (error)
            return false;

        // Only replace the previous file after close succeeds. A failed write must
        // not erase the user's last valid configuration; separate processes use
        // separate temporary files because both old and migrated apps may be open.
        auto temporary = settings_file;
        temporary += L".tmp." + std::to_wstring(GetCurrentProcessId());
        std::ofstream output(
            temporary,
            std::ios::binary | std::ios::out | std::ios::trunc);
        if (!output)
            return false;

        // std::quoted preserves whitespace, quotes and the newlines contained in the
        // multi-line preprocessor-definition field without a separate dependency.
        output << 14 << '\n'
               << std::quoted(settings.project_root) << '\n'
               << std::quoted(settings.project_name) << '\n'
               << settings.processor_index << '\n'
               << settings.float_abi_index << '\n'
               << settings.fpu_type_index << '\n'
               << std::quoted(settings.cpu_flags) << '\n'
               << std::quoted(settings.preprocessor_definitions) << '\n'
               << settings.generate_vscode_files << '\n'
               << settings.vscode_debug_server_index << '\n'
               << std::quoted(settings.jlink_device) << '\n'
               << std::quoted(settings.stlink_server_path) << '\n'
               << std::quoted(settings.stm32cubeprogrammer_path) << '\n'
               << settings.vscode_intellisense_provider_index << '\n'
               << std::quoted(settings.arm_gcc_path) << '\n'
               << settings.clangd_inlay_hints << '\n'
               << std::quoted(settings.jlink_server_path) << '\n'
               << settings.clangd_header_insertion << '\n'
               << settings.clangd_argument_placeholders << '\n'
               << settings.build_system_index << '\n'
               << settings.toolchain_kind_index << '\n';
        for (const auto& path : settings.toolchain_paths)
            output << std::quoted(path) << '\n';
        output.close();
        const bool saved = output && MoveFileExW(temporary.c_str(), settings_file.c_str(),
                                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!saved)
            std::filesystem::remove(temporary, error);
        return saved;
    }
}
