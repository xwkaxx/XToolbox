/**
 * @file environment_scaffold.h
 * @brief ARM 工程扫描、工具链解析和 CMake/VS Code 环境生成接口。
 * 与窗口和渲染分离；字符串路径采用 UTF-8，文件系统路径保留原生编码。
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

namespace xtoolbox::cmakeforge
{
    enum class ArmToolchainKind
    {
        ArmGnu,
        XPack,
        Custom
    };

    struct ResolvedArmToolchain
    {
        std::string gcc_path;
        std::string bin_directory;
        std::string cache_key;
        std::string query_driver;
    };

    // Accept an installation root, bin directory, or arm-none-eabi-gcc.exe.
    // Resolve all companion tools in the same installation; never fall back to PATH.
    bool ResolveArmToolchain(
        const std::string& path, ArmToolchainKind kind, bool require_debugger,
        ResolvedArmToolchain& toolchain, std::string& error_message);

    enum class BuildSystem
    {
        Ninja,
        Make
    };

    enum class VsCodeDebugServer
    {
        OpenOcd,
        StLink,
        JLink,
        PyOcd
    };

    enum class VsCodeIntelliSenseProvider
    {
        MicrosoftCppTools,
        Clangd
    };

    // Platform-dependent values that cannot be inferred reliably from source files.
    struct EnvironmentGenerationOptions
    {
        std::string project_name;
        BuildSystem build_system = BuildSystem::Ninja;
        ArmToolchainKind toolchain_kind = ArmToolchainKind::ArmGnu;
        // Empty is retained for legacy programmatic callers; the UI requires a selection.
        std::string arm_gcc_path;
        std::string cpu_flags;
        std::string preprocessor_definitions;
        // No value preserves this project's saved choice; a new project defaults to on.
        std::optional<bool> generate_debug_info;
        bool generate_vscode_files = true;
        VsCodeIntelliSenseProvider vscode_intellisense_provider =
            VsCodeIntelliSenseProvider::MicrosoftCppTools;
        std::string clangd_query_driver;
        bool clangd_inlay_hints = true;
        bool clangd_header_insertion = false;
        bool clangd_argument_placeholders = false;
        VsCodeDebugServer vscode_debug_server = VsCodeDebugServer::OpenOcd;
        std::string jlink_device;
        std::string jlink_server_path;
        std::string stlink_server_path;
        std::string stm32cubeprogrammer_path;
    };

    // Summarizes both discovery and output so the UI can present useful feedback.
    struct EnvironmentGenerationResult
    {
        bool succeeded = false;
        std::size_t source_files = 0;
        std::size_t include_directories = 0;
        std::size_t created_files = 0;
        std::size_t updated_files = 0;
        std::filesystem::path linker_script;
        std::string warning_message;
        std::string error_message;
    };

    // Reads the debug choice from the generated toolchain (legacy sidecar fallback).
    // Missing settings default to enabled;
    // invalid or unreadable settings fail without silently replacing the choice.
    bool LoadProjectDebugInfo(
        const std::filesystem::path& project_root,
        bool& enabled,
        std::string& error_message);

    // Scans the project and writes the root CMakeLists, presets, ARM toolchain and
    // embedded target file, plus optional VS Code and root .clangd configurations.
    // Non-empty files not owned by CMakeForge are protected.
    EnvironmentGenerationResult GenerateEnvironment(
        const std::filesystem::path& project_root,
        const EnvironmentGenerationOptions& options);
}
