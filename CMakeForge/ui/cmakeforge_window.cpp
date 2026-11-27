/**
 * @file cmakeforge_window.cpp
 * @brief CMakeForge 完整工作流界面与运行时交互状态。
 * 组合工程扫描、工具链选择和调试配置，持久化与生成逻辑由独立模块提供。
 */
#include "cmakeforge_window.h"
#include "text_diff_view.h"
#include "../application/cmakeforge_settings.h"
#include "../generation/environment_scaffold.h"
#include "../platform/file_dialog.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace xtoolbox::cmakeforge
{
    namespace
    {
        // Display names and compiler flags share the same index. Append new processors
        // to both arrays to preserve indices already stored in settings.ini.
        constexpr const char* ProcessorNames[] = {
            "Cortex-M0",
            "Cortex-M0+",
            "Cortex-M3",
            "Cortex-M4",
            "Cortex-M7",
            "Cortex-M23",
            "Cortex-M33",
            "Cortex-M55",
            "Cortex-M85",
            "Cortex-M1",
            "Cortex-M35P",
            "Cortex-R4",
            "Cortex-R4F",
            "Cortex-R5",
            "Cortex-R7",
            "Cortex-R8",
            "Cortex-R52",
            "Cortex-R52+",
            "Cortex-A5",
            "Cortex-A7",
            "Cortex-A8",
            "Cortex-A9",
            "Cortex-A15",
            "Cortex-A17",
            "Cortex-A32",
            "Cortex-A35",
            "Cortex-A53",
            "Cortex-A55",
            "Cortex-A72",
            "Cortex-A73"
        };

        constexpr const char* ProcessorFlags[] = {
            "-mcpu=cortex-m0 -mthumb",
            "-mcpu=cortex-m0plus -mthumb",
            "-mcpu=cortex-m3 -mthumb",
            "-mcpu=cortex-m4 -mthumb",
            "-mcpu=cortex-m7 -mthumb",
            "-mcpu=cortex-m23 -mthumb",
            "-mcpu=cortex-m33 -mthumb",
            "-mcpu=cortex-m55 -mthumb",
            "-mcpu=cortex-m85 -mthumb",
            "-mcpu=cortex-m1 -mthumb",
            "-mcpu=cortex-m35p -mthumb",
            "-mcpu=cortex-r4 -mthumb",
            "-mcpu=cortex-r4f -mthumb",
            "-mcpu=cortex-r5 -mthumb",
            "-mcpu=cortex-r7 -mthumb",
            "-mcpu=cortex-r8 -mthumb",
            "-mcpu=cortex-r52 -mthumb",
            "-mcpu=cortex-r52plus -mthumb",
            "-mcpu=cortex-a5 -mthumb",
            "-mcpu=cortex-a7 -mthumb",
            "-mcpu=cortex-a8 -mthumb",
            "-mcpu=cortex-a9 -mthumb",
            "-mcpu=cortex-a15 -mthumb",
            "-mcpu=cortex-a17 -mthumb",
            "-mcpu=cortex-a32 -mthumb",
            "-mcpu=cortex-a35 -mthumb",
            "-mcpu=cortex-a53 -mthumb",
            "-mcpu=cortex-a55 -mthumb",
            "-mcpu=cortex-a72 -mthumb",
            "-mcpu=cortex-a73 -mthumb"
        };

        static_assert(
            IM_ARRAYSIZE(ProcessorNames) == IM_ARRAYSIZE(ProcessorFlags),
            "Every processor display name must have a matching compiler flag.");

        // Float ABI controls the calling convention. An explicit FPU type is meaningful
        // only for softfp and hard; soft performs floating-point work in software.
        constexpr const char* FloatAbiNames[] = {
            "软件浮点 (soft)",
            "软调用约定 + 硬件指令 (softfp)",
            "硬浮点调用约定 (hard)"
        };

        constexpr const char* FloatAbiFlags[] = {
            "-mfloat-abi=soft",
            "-mfloat-abi=softfp",
            "-mfloat-abi=hard"
        };

        constexpr const char* FpuTypes[] = {
            "auto",
            "fpv4-sp-d16",
            "fpv5-sp-d16",
            "fpv5-d16",
            "fp-armv8",
            "crypto-neon-fp-armv8",
            "neon",
            "neon-fp-armv8",
            "neon-fp16",
            "neon-vfpv3",
            "neon-vfpv4",
            "vfp",
            "vfp3",
            "vfpv2",
            "vfpv3",
            "vfpv3-d16",
            "vfpv3-d16-fp16",
            "vfpv3-fp16",
            "vfpv3xd",
            "vfpv3xd-fp16",
            "vfpv4",
            "vfpv4-d16"
        };

        constexpr const char* ToolchainNames[] = {
            "Arm GNU Toolchain",
            "xPack ARM GCC",
            "自定义路径"
        };

        constexpr const char* BuildSystemNames[] = {
            "Ninja",
            "Make (mingw32-make)"
        };

        constexpr const char* VsCodeDebugServerNames[] = {
            "OpenOCD",
            "ST-LINK GDB Server",
            "SEGGER J-Link",
            "pyOCD"
        };

        constexpr const char* VsCodeIntelliSenseProviderNames[] = {
            "Microsoft C/C++ (cpptools)",
            "clangd"
        };

        // ImGui's combo API expects a pointer/count pair, including for an empty list.
        struct FpuTypeList
        {
            const char* const* names = nullptr;
            int count = 0;
        };

        bool ProcessorSupportsFpu(int processor_index)
        {
            // These cores have no hardware floating-point unit. Cortex-R4F is exposed as
            // a separate processor choice from Cortex-R4 to make that distinction clear.
            switch (processor_index)
            {
            case 0:  // Cortex-M0
            case 1:  // Cortex-M0+
            case 2:  // Cortex-M3
            case 5:  // Cortex-M23
            case 9:  // Cortex-M1
            case 11: // Cortex-R4 (use Cortex-R4F when an FPU is present)
                return false;
            default:
                return true;
            }
        }

        FpuTypeList GetFpuTypes(int processor_index)
        {
            if (!ProcessorSupportsFpu(processor_index))
                return {};
            return { FpuTypes, IM_ARRAYSIZE(FpuTypes) };
        }

        // Runtime state for the window. scan_root is populated only after scan_root_text
        // has passed validation, preventing generation against a partial typed path.
        struct ReviewWindowState
        {
            bool maximized = false;
            bool resize_pending = false;
            ImVec2 restore_pos;
            ImVec2 restore_size;
            ImVec2 target_pos;
            ImVec2 target_size;
        };

        void DrawReviewMaximizeButton(ReviewWindowState& state)
        {
            // ImGui owns this title bar, including when a platform window is created.
            // Use its title-bar hit testing instead of adding a second native frame.
            ImGuiWindow* window = ImGui::GetCurrentWindow();
            const auto& style = ImGui::GetStyle();
            const float size = ImGui::GetFontSize();
            const ImRect title = window->TitleBarRect();
            const ImVec2 pos(title.Max.x - style.FramePadding.x - size * 2 - style.ItemInnerSpacing.x,
                title.Min.y + style.FramePadding.y);
            const ImRect bounds(pos, ImVec2(pos.x + size, pos.y + size));
            const ImGuiID id = window->GetID("##review-maximize");
            const auto different = [](ImVec2 a, ImVec2 b)
            {
                return std::abs(a.x - b.x) > 2.0f || std::abs(a.y - b.y) > 2.0f;
            };
            if (state.maximized && (different(window->Pos, state.target_pos) ||
                different(window->Size, state.target_size))) state.maximized = false;

            ImGui::PushClipRect(title.Min, title.Max, false);
            bool hovered = false, held = false;
            bool pressed = false;
            if (ImGui::ItemAdd(bounds, id)) pressed = ImGui::ButtonBehavior(bounds, id, &hovered, &held);
            if (hovered || held)
                window->DrawList->AddRectFilled(bounds.Min, bounds.Max,
                    ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered));
            ImGui::RenderNavCursor(bounds, id, ImGuiNavRenderCursorFlags_Compact);
            const auto color = ImGui::GetColorU32(ImGuiCol_Text);
            const float inset = size * 0.22f;
            ImVec2 top(pos.x + inset, pos.y + inset);
            ImVec2 bottom(pos.x + size - inset, pos.y + size - inset);
            if (state.maximized)
            {
                const float offset = size * 0.16f;
                window->DrawList->AddRect(ImVec2(top.x + offset, top.y), ImVec2(bottom.x, bottom.y - offset), color);
                top.y += offset;
                bottom.x -= offset;
                window->DrawList->AddRectFilled(top, bottom, ImGui::GetColorU32(ImGuiCol_TitleBgActive));
            }
            window->DrawList->AddRect(top, bottom, color);
            ImGui::PopClipRect();
            if (hovered) ImGui::SetTooltip(state.maximized ? "还原窗口" : "最大化窗口");
            if (!pressed) return;

            if (state.maximized)
            {
                state.target_pos = state.restore_pos;
                state.target_size = state.restore_size;
            }
            else
            {
                state.restore_pos = window->Pos;
                state.restore_size = window->Size;
                const auto& monitors = ImGui::GetPlatformIO().Monitors;
                const int monitor = window->Viewport->PlatformMonitor;
                if (monitor >= 0 && monitor < monitors.Size)
                {
                    state.target_pos = monitors[monitor].WorkPos;
                    state.target_size = monitors[monitor].WorkSize;
                }
                else
                {
                    state.target_pos = ImGui::GetMainViewport()->WorkPos;
                    state.target_size = ImGui::GetMainViewport()->WorkSize;
                }
            }
            state.maximized = !state.maximized;
            state.resize_pending = true;
        }

        struct ProjectLocation
        {
            std::filesystem::path scan_root;
            int build_system_index = 0;
            std::filesystem::path debug_settings_root;
            bool generate_debug_info = true;
            bool debug_info_changed = false;
            std::string debug_settings_error;
            std::string scan_root_text;
            std::string project_name;
            // Remember the last valid directory across incomplete path edits.
            std::filesystem::path project_name_root;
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
            std::string stlink_discovery_message;
            std::string arm_gcc_path;
            int toolchain_kind_index = 0;
            std::string toolchain_paths[3];
            std::string toolchain_version;
            std::string toolchain_validation_key;
            std::string toolchain_error;
            ResolvedArmToolchain resolved_toolchain;
            std::string arm_gcc_discovery_message;
            std::string validation_error;
            std::string generation_message;
            bool generation_succeeded = false;
            EnvironmentGenerationResult generation_preview;
            int preview_file = 0;
            int preview_scroll_file = -1;
            TextDiffView preview_diff;
            ReviewWindowState review_window;
            GeneratedDeletionPlan deletion_preview;
            bool confirm_deletion = false;
            bool dialog_failed = false;
            bool jlink_dialog_failed = false;
        };

        void DrawGenerationReview(ProjectLocation& location)
        {
            // Use ImGui's normal platform-window behavior, as in XToolbox. Do not
            // pin the viewport or position: dragging outside creates a native window.
            ImGui::SetNextWindowSize(ImVec2(1180, 860), ImGuiCond_FirstUseEver);
            auto& window_state = location.review_window;
            if (window_state.resize_pending)
            {
                ImGui::SetNextWindowPos(window_state.target_pos);
                ImGui::SetNextWindowSize(window_state.target_size);
                window_state.resize_pending = false;
            }
            ImGui::SetNextWindowSizeConstraints(ImVec2(680, 520),
                ImVec2((std::numeric_limits<float>::max)(), (std::numeric_limits<float>::max)()));
            // ImGui's close button also handles Alt+F4 on a detached viewport.
            // Closing the preview never enters the ApplyEnvironment path.
            bool open = true;
            if (!ImGui::BeginPopupModal("检查生成变更", &open, ImGuiWindowFlags_NoSavedSettings)) return;
            DrawReviewMaximizeButton(window_state);
            auto& preview = location.generation_preview;
            // Keep explanations/choices scrollable while apply/cancel remain visible.
            ImGui::BeginChild("review-content", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2.5f));
            auto& diff_view = location.preview_diff;
            const auto continue_toolbar = [](const char* label)
            {
                const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                const float width = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2 +
                    ImGui::GetStyle().ItemSpacing.x;
                if (ImGui::GetItemRectMax().x + width < right) ImGui::SameLine();
            };
            if (!diff_view.enlarge)
            {
                ImGui::TextWrapped("生成位置：%s", preview.plan.project_root.u8string().c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("保留原文件中的手写内容，更新其余生成内容。\n存在重叠时可选择保留手写修改；无法安全识别的内容需要先手工检查。");
            }
            if (ImGui::Button(diff_view.enlarge ? "恢复文件列表" : "展开对比区域"))
                diff_view.enlarge = !diff_view.enlarge;
            const auto is_unresolved = [](const GeneratedFileUpdate& file)
            {
                return (!file.conflict.empty() && file.resolution == GenerationResolution::Automatic) ||
                    (file.resolution == GenerationResolution::KeepEdits && !file.can_keep_edits);
            };
            const auto pending_count = [&]()
            {
                return static_cast<int>(std::count_if(preview.plan.files.begin(), preview.plan.files.end(), is_unresolved));
            };
            const int pending = pending_count();
            continue_toolbar("未解决冲突：000 个");
            ImGui::Text("未解决冲突：%d 个", pending);
            continue_toolbar("定位下一个冲突");
            ImGui::BeginDisabled(pending == 0);
            if (ImGui::Button("定位下一个冲突"))
            {
                for (std::size_t step = 1; step <= preview.plan.files.size(); ++step)
                {
                    const auto index = (static_cast<std::size_t>(location.preview_file) + step) % preview.plan.files.size();
                    if (is_unresolved(preview.plan.files[index]))
                    {
                        location.preview_file = static_cast<int>(index);
                        location.preview_scroll_file = location.preview_file;
                        break;
                    }
                }
            }
            continue_toolbar("合并并保留所有可识别的手写修改");
            if (ImGui::Button("合并并保留所有可识别的手写修改"))
            {
                for (auto& file : preview.plan.files)
                    if (is_unresolved(file) && file.can_keep_edits) file.resolution = GenerationResolution::KeepEdits;
            }
            ImGui::EndDisabled();
            if (!diff_view.enlarge)
            {
                const float list_height = (std::clamp)(diff_view.list_height, 60.0f,
                    (std::max)(60.0f, ImGui::GetContentRegionAvail().y * 0.4f));
                ImGui::BeginChild("file-list", ImVec2(0, list_height), ImGuiChildFlags_Borders);
                for (std::size_t i = 0; i < preview.plan.files.size(); ++i)
                {
                    auto& file = preview.plan.files[i];
                    ImGui::PushID(static_cast<int>(i));
                    const char* status = file.resolution == GenerationResolution::KeepEdits ? "合并并保留手写" :
                        (file.resolution == GenerationResolution::UseGenerated ? "重新生成" :
                        (!file.conflict.empty() ? "待处理冲突" :
                        (file.keep_absent ? "保留删除" : (!file.existed ? "新增" :
                            (file.before == file.after ? "保留" : "更新")))));
                    const std::string label = std::string("[") + status + "] " + file.relative_path;
                    if (ImGui::Selectable(label.c_str(), location.preview_file == static_cast<int>(i)))
                        location.preview_file = static_cast<int>(i);
                    if (location.preview_scroll_file == static_cast<int>(i))
                    {
                        ImGui::SetScrollHereY(0.5f);
                        location.preview_scroll_file = -1;
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::InvisibleButton("##diff-list-splitter", ImVec2(ImGui::GetContentRegionAvail().x, 6.0f));
                if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                if (ImGui::IsItemActive()) diff_view.list_height = (std::max)(60.0f, list_height + ImGui::GetIO().MouseDelta.y);
                ImGui::GetWindowDrawList()->AddLine(ImGui::GetItemRectMin(),
                    ImVec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y), ImGui::GetColorU32(ImGuiCol_Border));
            }
            if (!preview.plan.files.empty())
            {
                auto& file = preview.plan.files[static_cast<std::size_t>(location.preview_file)];
                ImGui::TextWrapped("当前文件：%s", file.relative_path.c_str());
                if (!file.conflict.empty()) ImGui::TextWrapped("冲突原因：%s", file.conflict.c_str());
                if (!file.initialize_only)
                {
                    int resolution = static_cast<int>(file.resolution);
                    const char* choices = file.existed ?
                        "自动合并（有冲突时停止）\0合并更新，冲突处保留手写修改\0" :
                        "自动合并（有冲突时停止）\0保留文件删除状态\0重新生成已删除文件\0";
                    if (ImGui::Combo("处理方式", &resolution, choices))
                    {
                        file.resolution = static_cast<GenerationResolution>(resolution);
                    }
                }
                if (file.resolution == GenerationResolution::KeepEdits && !file.can_keep_edits)
                    ImGui::TextWrapped("此文件结构无法安全合并，请先在编辑器中修复；不会退回整文件保留或覆盖。");
                std::string proposed = file.resolution == GenerationResolution::KeepEdits ?
                    (file.can_keep_edits ? file.kept_edits : file.before) :
                    (file.resolution == GenerationResolution::UseGenerated || !file.conflict.empty() ? file.generated : file.after);
                const char* right_label = "准备写入的内容（右）";
                if (is_unresolved(file)) right_label = file.resolution == GenerationResolution::KeepEdits ?
                    "当前内容：尚无法安全合并（右）" : "生成候选：冲突尚未解决（右）";
                else if ((file.keep_absent && file.resolution == GenerationResolution::Automatic) ||
                    (!file.existed && file.resolution == GenerationResolution::KeepEdits))
                    right_label = "保留删除状态：不写入此文件（右）";
                DrawTextDiff(diff_view, preview.plan.project_root.u8string() + "/" + file.relative_path,
                    file.before, proposed, right_label);
            }
            ImGui::EndChild();
            // Recompute after this frame's choices, so the apply button reflects them immediately.
            const int remaining = pending_count();
            if (remaining > 0)
                ImGui::TextWrapped("暂不能应用：还有 %d 个文件未选择冲突处理方式，可点击上方定位或保留按钮。", remaining);
            ImGui::BeginDisabled(remaining > 0);
            if (ImGui::Button("应用已检查的变更"))
            {
                location.generation_succeeded = ApplyEnvironment(preview);
                if (preview.succeeded)
                {
                    location.debug_info_changed = false;
                    LoadProjectDebugInfo(location.scan_root, location.generate_debug_info, location.debug_settings_error);
                    location.generation_message = "生成完成：扫描到 " + std::to_string(preview.source_files) +
                        " 个源文件、" + std::to_string(preview.include_directories) + " 个头文件目录；新建 " +
                        std::to_string(preview.created_files) + "，更新 " + std::to_string(preview.updated_files) +
                        "，保留 " + std::to_string(preview.preserved_files) + " 个文件。 " + preview.warning_message;
                }
                else location.generation_message = "生成未完成：" + preview.error_message;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("取消，不写入")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        void DrawDeletionReview(ProjectLocation& location)
        {
            ImGui::SetNextWindowSize(ImVec2(780, 580), ImGuiCond_FirstUseEver);
            if (!ImGui::BeginPopupModal("确认删除生成配置", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
            const auto& plan = location.deletion_preview;
            ImGui::TextWrapped("删除位置：%s", plan.project_root.u8string().c_str());
            ImGui::TextWrapped("将删除下列全部配置，包括其中的手工修改，以及两份 user-*.cmake 扩展文件。此操作不检查生成标记，也不保留文件里的自定义内容。");
            ImGui::TextWrapped("只删除列出的文件，不递归删除目录；源码、链接脚本、自建 CMake 文件、CMakeUserPresets.json 和扫描排除规则不在删除范围内。");
            const float list_height = (std::max)(80.0f,
                ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f);
            ImGui::BeginChild("delete-file-list", ImVec2(0, list_height), ImGuiChildFlags_Borders);
            for (const auto& file : plan.files)
                if (file.relative_path.rfind("@cache/", 0) != 0) ImGui::TextUnformatted(file.relative_path.c_str());
            ImGui::TextDisabled("同时清除本机保存的该工程生成记录。");
            if (plan.files.empty()) ImGui::TextUnformatted("未发现可删除的生成配置。");
            ImGui::EndChild();
            ImGui::Checkbox("我确认删除上述文件，包括文件内的手工修改", &location.confirm_deletion);
            if (ImGui::Button("取消，不删除")) ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            ImGui::BeginDisabled(!location.confirm_deletion || plan.files.empty());
            if (ImGui::Button("确认删除上述全部配置"))
            {
                std::string error;
                const auto count = plan.files.size();
                location.generation_succeeded = DeleteGeneratedConfiguration(location.deletion_preview,
                    location.confirm_deletion, error);
                location.generation_message = location.generation_succeeded ?
                    "已删除 " + std::to_string(count) + " 个生成配置文件，可重新扫描生成。" : "删除未完成：" + error;
                location.generation_preview = {};
                LoadProjectDebugInfo(location.scan_root, location.generate_debug_info, location.debug_settings_error);
                location.debug_info_changed = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        void UpdateCpuFlags(ProjectLocation& location)
        {
            // Rebuild the complete flag string whenever a structured selection changes.
            // The visible text field remains editable for platform-specific extra flags.
            location.cpu_flags = ProcessorFlags[location.processor_index];
            if (!ProcessorSupportsFpu(location.processor_index))
            {
                location.float_abi_index = 0;
                location.fpu_type_index = 0;
                return;
            }

            const FpuTypeList fpu_types = GetFpuTypes(location.processor_index);
            if (location.fpu_type_index < 0 || location.fpu_type_index >= fpu_types.count)
                location.fpu_type_index = 0;

            location.cpu_flags += " ";
            location.cpu_flags += FloatAbiFlags[location.float_abi_index];
            if (location.float_abi_index != 0)
            {
                const std::string selected_type = fpu_types.names[location.fpu_type_index];
                if (selected_type.rfind("auto", 0) != 0)
                    location.cpu_flags += " -mfpu=" + selected_type;
            }
        }

        // ImGui strings are UTF-8 while std::filesystem::path is native UTF-16 on Windows.
        std::filesystem::path FromUtf8(const std::string& text)
        {
            return std::filesystem::u8path(text);
        }

        std::string ToUtf8(const std::filesystem::path& path)
        {
            return path.u8string();
        }

        std::wstring ReadRegistryString(HKEY key, const wchar_t* value_name)
        {
            DWORD type = 0;
            DWORD byte_count = 0;
            if (RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &byte_count) != ERROR_SUCCESS ||
                (type != REG_SZ && type != REG_EXPAND_SZ) || byte_count < sizeof(wchar_t))
            {
                return {};
            }

            std::wstring value(byte_count / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(
                    key,
                    value_name,
                    nullptr,
                    &type,
                    reinterpret_cast<BYTE*>(value.data()),
                    &byte_count) != ERROR_SUCCESS)
            {
                return {};
            }
            while (!value.empty() && value.back() == L'\0')
                value.pop_back();
            if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"')
                value = value.substr(1, value.size() - 2);
            return value;
        }

        void CollectStInstallRoots(
            HKEY registry_root,
            REGSAM registry_view,
            std::set<std::filesystem::path>& roots)
        {
            constexpr const wchar_t* UninstallKey =
                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
            HKEY uninstall_key = nullptr;
            if (RegOpenKeyExW(
                    registry_root,
                    UninstallKey,
                    0,
                    KEY_READ | registry_view,
                    &uninstall_key) != ERROR_SUCCESS)
            {
                return;
            }

            DWORD index = 0;
            wchar_t subkey_name[512]{};
            while (true)
            {
                DWORD subkey_length = static_cast<DWORD>(
                    sizeof(subkey_name) / sizeof(subkey_name[0]));
                const LSTATUS status = RegEnumKeyExW(
                    uninstall_key,
                    index++,
                    subkey_name,
                    &subkey_length,
                    nullptr,
                    nullptr,
                    nullptr,
                    nullptr);
                if (status == ERROR_NO_MORE_ITEMS)
                    break;
                if (status != ERROR_SUCCESS)
                    continue;

                HKEY application_key = nullptr;
                if (RegOpenKeyExW(uninstall_key, subkey_name, 0, KEY_READ, &application_key) != ERROR_SUCCESS)
                    continue;
                const std::wstring display_name = ReadRegistryString(application_key, L"DisplayName");
                const bool is_st_tool =
                    display_name.find(L"STM32CubeIDE") != std::wstring::npos ||
                    display_name.find(L"STM32CubeProgrammer") != std::wstring::npos;
                if (is_st_tool)
                {
                    const std::wstring install_location =
                        ReadRegistryString(application_key, L"InstallLocation");
                    if (!install_location.empty())
                        roots.emplace(install_location);
                }
                RegCloseKey(application_key);
            }
            RegCloseKey(uninstall_key);
        }

        std::filesystem::path FindNewestTool(
            const std::set<std::filesystem::path>& roots,
            const std::filesystem::path& file_name)
        {
            std::filesystem::path newest;
            std::filesystem::file_time_type newest_time{};
            for (const std::filesystem::path& root : roots)
            {
                std::error_code error;
                if (!std::filesystem::is_directory(root, error))
                    continue;

                std::filesystem::recursive_directory_iterator iterator(
                    root,
                    std::filesystem::directory_options::skip_permission_denied,
                    error);
                const std::filesystem::recursive_directory_iterator end;
                while (!error && iterator != end)
                {
                    if (iterator->is_regular_file(error) &&
                        _wcsicmp(iterator->path().filename().c_str(), file_name.c_str()) == 0)
                    {
                        const auto modified = iterator->last_write_time(error);
                        if (!error && (newest.empty() || modified > newest_time))
                        {
                            newest = iterator->path();
                            newest_time = modified;
                        }
                    }
                    error.clear();
                    iterator.increment(error);
                }
            }
            return newest;
        }

        std::filesystem::path FindToolOnPath(const wchar_t* executable_name)
        {
            const DWORD required = SearchPathW(
                nullptr, executable_name, nullptr, 0, nullptr, nullptr);
            if (required == 0)
                return {};

            std::wstring buffer(required + 1, L'\0');
            const DWORD written = SearchPathW(
                nullptr,
                executable_name,
                nullptr,
                static_cast<DWORD>(buffer.size()),
                buffer.data(),
                nullptr);
            if (written == 0 || written >= buffer.size())
                return {};
            buffer.resize(written);
            return std::filesystem::path(buffer);
        }

        std::string ReadCompilerVersion(const std::string& compiler)
        {
            // Invoke the selected executable directly, never via a command shell.
            SECURITY_ATTRIBUTES attributes{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
            HANDLE read_pipe = nullptr;
            HANDLE write_pipe = nullptr;
            if (!CreatePipe(&read_pipe, &write_pipe, &attributes, 0))
                return "无法读取编译器版本。";
            SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
            HANDLE null_input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = write_pipe;
            startup.hStdError = write_pipe;
            startup.hStdInput = null_input;
            PROCESS_INFORMATION process{};
            const auto executable = FromUtf8(compiler).wstring();
            std::wstring command = L"\"" + executable + L"\" --version";
            const BOOL started = CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr,
                TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
            CloseHandle(write_pipe);
            if (null_input != INVALID_HANDLE_VALUE)
                CloseHandle(null_input);
            if (!started)
            {
                CloseHandle(read_pipe);
                return "编译器无法启动，请检查安装和依赖。";
            }
            std::string output;
            const ULONGLONG deadline = GetTickCount64() + 3000;
            DWORD exit_code = STILL_ACTIVE;
            while (GetTickCount64() < deadline)
            {
                DWORD available = 0;
                if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0)
                {
                    char buffer[1024];
                    DWORD count = 0;
                    if (ReadFile(read_pipe, buffer, (std::min)(available, DWORD(sizeof(buffer))), &count, nullptr))
                        output.append(buffer, count);
                }
                GetExitCodeProcess(process.hProcess, &exit_code);
                if (exit_code != STILL_ACTIVE && available == 0)
                    break;
                WaitForSingleObject(process.hProcess, 10);
            }
            if (exit_code == STILL_ACTIVE)
            {
                TerminateProcess(process.hProcess, 1);
                output = "读取编译器版本超时。";
            }
            else if (exit_code != 0 || output.empty())
                output = "编译器未返回有效版本信息。";
            CloseHandle(read_pipe);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            const auto newline = output.find_first_of("\r\n");
            return output.substr(0, newline);
        }

        void AutoDiscoverArmGcc(ProjectLocation& location)
        {
            if (location.toolchain_kind_index == 2)
                return;
            auto is_xpack = [](const std::filesystem::path& path) {
                std::wstring text = path.wstring();
                std::transform(text.begin(), text.end(), text.begin(), towlower);
                return text.find(L"xpack") != std::wstring::npos;
            };
            std::filesystem::path compiler = FindToolOnPath(L"arm-none-eabi-gcc.exe");
            if (!compiler.empty() && is_xpack(compiler) != (location.toolchain_kind_index == 1))
                compiler.clear();
            if (compiler.empty())
            {
                std::set<std::filesystem::path> roots;
                if (location.toolchain_kind_index == 1)
                {
                    for (const auto* variable : { L"LOCALAPPDATA", L"APPDATA", L"USERPROFILE" })
                    {
                        wchar_t value[32768]{};
                        const DWORD length = GetEnvironmentVariableW(variable, value, 32768);
                        if (length > 0 && length < 32768)
                        {
                            roots.insert(std::filesystem::path(value) / "xPacks");
                            roots.insert(std::filesystem::path(value) / ".local/xPacks");
                            roots.insert(std::filesystem::path(value) / ".xpack");
                        }
                    }
                }
                else
                {
                    roots = {
                        L"C:\\Program Files\\Arm GNU Toolchain arm-none-eabi",
                        L"C:\\Program Files (x86)\\Arm GNU Toolchain arm-none-eabi",
                        L"C:\\ST", L"C:\\Program Files\\STMicroelectronics",
                        L"C:\\Program Files (x86)\\STMicroelectronics"
                    };
                    CollectStInstallRoots(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, roots);
                    CollectStInstallRoots(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, roots);
                    CollectStInstallRoots(HKEY_CURRENT_USER, 0, roots);
                }
                compiler = FindNewestTool(roots, L"arm-none-eabi-gcc.exe");
            }
            if (!compiler.empty())
            {
                location.arm_gcc_path = ToUtf8(compiler.lexically_normal());
                location.toolchain_version = ReadCompilerVersion(location.arm_gcc_path);
                location.arm_gcc_discovery_message = "已找到编译器，请核对版本和路径。";
            }
            else
            {
                location.arm_gcc_discovery_message = "未找到所选工具链，请选择安装目录或 GCC 可执行文件。";
            }
        }

        bool IsArmGccValid(const ProjectLocation& location)
        {
            ResolvedArmToolchain toolchain;
            std::string error;
            return ResolveArmToolchain(location.arm_gcc_path,
                static_cast<ArmToolchainKind>(location.toolchain_kind_index),
                location.generate_vscode_files, toolchain, error);
        }

        std::string BuildClangdQueryDriver(const ProjectLocation& location)
        {
            ResolvedArmToolchain toolchain;
            std::string error;
            if (!ResolveArmToolchain(location.arm_gcc_path,
                    static_cast<ArmToolchainKind>(location.toolchain_kind_index),
                    location.generate_vscode_files, toolchain, error))
                return {};
            return toolchain.query_driver;
        }

        void AutoDiscoverStLinkTools(ProjectLocation& location)
        {
            // Registry discovery supports installations on non-system drives, while the
            // conventional roots cover portable or incomplete installer registrations.
            std::set<std::filesystem::path> roots = {
                L"C:\\ST",
                L"C:\\Program Files\\STMicroelectronics",
                L"C:\\Program Files (x86)\\STMicroelectronics"
            };
            CollectStInstallRoots(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, roots);
            CollectStInstallRoots(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, roots);
            CollectStInstallRoots(HKEY_CURRENT_USER, 0, roots);

            const std::filesystem::path server =
                FindNewestTool(roots, L"ST-LINK_gdbserver.exe");
            const std::filesystem::path programmer =
                FindNewestTool(roots, L"STM32_Programmer_CLI.exe");
            if (!server.empty())
                location.stlink_server_path = ToUtf8(server.lexically_normal());
            if (!programmer.empty())
                location.stm32cubeprogrammer_path =
                    ToUtf8(programmer.parent_path().lexically_normal());

            if (!server.empty() && !programmer.empty())
                location.stlink_discovery_message = "已自动找到 ST-LINK 调试工具。";
            else
                location.stlink_discovery_message = "未能完整找到工具，请手动填写安装路径。";
        }

        bool IsStLinkServerValid(const ProjectLocation& location)
        {
            if (location.stlink_server_path.empty())
                return false;
            std::error_code error;
            return std::filesystem::is_regular_file(
                FromUtf8(location.stlink_server_path), error) && !error;
        }

        bool IsJLinkServerValid(const ProjectLocation& location)
        {
            if (location.jlink_server_path.empty())
                return true;

            const std::filesystem::path server =
                FromUtf8(location.jlink_server_path);
            std::error_code error;
            return std::filesystem::is_regular_file(server, error) && !error &&
                _wcsicmp(server.filename().c_str(), L"JLinkGDBServerCL.exe") == 0;
        }

        bool IsCubeProgrammerValid(const ProjectLocation& location)
        {
            if (location.stm32cubeprogrammer_path.empty())
                return false;
            std::error_code error;
            return std::filesystem::is_regular_file(
                FromUtf8(location.stm32cubeprogrammer_path) / "STM32_Programmer_CLI.exe",
                error) && !error;
        }

        void UpdateProjectLocation(ProjectLocation& location, bool restore_saved_name = false)
        {
            // Derived state is cleared first so an invalid edit cannot leave a stale,
            // previously valid directory available to the Generate button.
            location.scan_root.clear();
            location.validation_error.clear();
            location.generation_message.clear();
            location.generation_succeeded = false;
            location.dialog_failed = false;

            if (location.scan_root_text.empty())
                return;

            try
            {
                const std::filesystem::path candidate = FromUtf8(location.scan_root_text);
                if (!candidate.is_absolute())
                {
                    location.validation_error = "请输入绝对路径。";
                    return;
                }

                std::error_code error;
                if (!std::filesystem::is_directory(candidate, error) || error)
                {
                    location.validation_error = "目录不存在或无法访问。";
                    return;
                }

                location.scan_root = candidate.lexically_normal();
                while (location.scan_root.filename().empty() && location.scan_root.has_relative_path())
                    location.scan_root = location.scan_root.parent_path();
                const bool same_directory = !location.project_name_root.empty() &&
                    (_wcsicmp(location.scan_root.c_str(), location.project_name_root.c_str()) == 0 ||
                        std::filesystem::equivalent(location.scan_root, location.project_name_root, error));
                if ((!same_directory && !restore_saved_name) || location.project_name.empty())
                {
                    location.project_name = ToUtf8(location.scan_root.filename());
                    if (location.project_name.empty()) location.project_name = "EmbeddedProject";
                }
                if (!same_directory)
                {
                    EnvironmentGenerationOptions imported;
                    imported.cpu_flags = "-mcpu=cortex-m4 -mthumb";
                    if (!LoadExistingProjectOptions(location.scan_root, imported, location.validation_error))
                    {
                        location.validation_error = "读取所选工程配置失败：" + location.validation_error;
                        return;
                    }
                    location.cpu_flags = imported.cpu_flags;
                    location.preprocessor_definitions = imported.preprocessor_definitions;
                    location.processor_index = 3;
                    for (int i = 0; i < IM_ARRAYSIZE(ProcessorFlags); ++i)
                    {
                        const std::string flag = std::string(ProcessorFlags[i]).substr(0, std::string(ProcessorFlags[i]).find(' '));
                        if ((location.cpu_flags + ' ').find(flag + ' ') != std::string::npos) location.processor_index = i;
                    }
                    location.float_abi_index = 0;
                    for (int i = 0; i < IM_ARRAYSIZE(FloatAbiFlags); ++i)
                        if ((location.cpu_flags + ' ').find(std::string(FloatAbiFlags[i]) + ' ') != std::string::npos) location.float_abi_index = i;
                    location.fpu_type_index = 0;
                    const auto fpu = GetFpuTypes(location.processor_index);
                    for (int i = 0; i < fpu.count; ++i)
                        if ((location.cpu_flags + ' ').find(std::string("-mfpu=") + fpu.names[i] + ' ') != std::string::npos) location.fpu_type_index = i;
                    location.build_system_index = static_cast<int>(imported.build_system);
                    location.vscode_intellisense_provider_index = static_cast<int>(imported.vscode_intellisense_provider);
                    location.clangd_inlay_hints = imported.clangd_inlay_hints;
                    location.clangd_header_insertion = imported.clangd_header_insertion;
                    location.clangd_argument_placeholders = imported.clangd_argument_placeholders;
                    location.vscode_debug_server_index = static_cast<int>(imported.vscode_debug_server);
                    location.jlink_device = imported.jlink_device;
                    if (!imported.jlink_server_path.empty()) location.jlink_server_path = imported.jlink_server_path;
                    if (!imported.stlink_server_path.empty()) location.stlink_server_path = imported.stlink_server_path;
                    if (!imported.stm32cubeprogrammer_path.empty()) location.stm32cubeprogrammer_path = imported.stm32cubeprogrammer_path;
                    if (!imported.arm_gcc_path.empty()) location.arm_gcc_path = imported.arm_gcc_path;
                    location.toolchain_validation_key.clear();
                }
                location.project_name_root = location.scan_root;
            }
            catch (const std::exception&)
            {
                location.validation_error = "路径格式无效。";
            }
        }

        void SaveSettings(const ProjectLocation& location)
        {
            // Keep persistence data independent from ImGui-specific runtime fields such
            // as transient validation and generation messages.
            CMakeForgeSettings settings;
            settings.project_root = location.scan_root_text;
            settings.project_name = location.project_name;
            settings.build_system_index = location.build_system_index;
            settings.processor_index = location.processor_index;
            settings.float_abi_index = location.float_abi_index;
            settings.fpu_type_index = location.fpu_type_index;
            settings.cpu_flags = location.cpu_flags;
            settings.preprocessor_definitions = location.preprocessor_definitions;
            settings.generate_vscode_files = location.generate_vscode_files;
            settings.vscode_intellisense_provider_index =
                location.vscode_intellisense_provider_index;
            settings.clangd_inlay_hints = location.clangd_inlay_hints;
            settings.clangd_header_insertion = location.clangd_header_insertion;
            settings.clangd_argument_placeholders = location.clangd_argument_placeholders;
            settings.vscode_debug_server_index = location.vscode_debug_server_index;
            settings.jlink_device = location.jlink_device;
            settings.jlink_server_path = location.jlink_server_path;
            settings.stlink_server_path = location.stlink_server_path;
            settings.stm32cubeprogrammer_path = location.stm32cubeprogrammer_path;
            settings.arm_gcc_path = location.arm_gcc_path;
            settings.toolchain_kind_index = location.toolchain_kind_index;
            for (int i = 0; i < 3; ++i)
                settings.toolchain_paths[i] = i == location.toolchain_kind_index
                    ? location.arm_gcc_path : location.toolchain_paths[i];
            SaveCMakeForgeSettings(settings);
        }

        ProjectLocation LoadInitialLocation()
        {
            ProjectLocation location;
            CMakeForgeSettings settings;
            if (!LoadCMakeForgeSettings(settings))
                return location;

            location.scan_root_text = std::move(settings.project_root);
            location.project_name = std::move(settings.project_name);
            if (settings.build_system_index >= 0 &&
                settings.build_system_index < IM_ARRAYSIZE(BuildSystemNames))
            {
                location.build_system_index = settings.build_system_index;
            }
            // Validate every persisted index before it is used to address a static list.
            if (settings.processor_index >= 0 &&
                settings.processor_index < IM_ARRAYSIZE(ProcessorNames))
            {
                location.processor_index = settings.processor_index;
            }
            if (settings.float_abi_index >= 0 &&
                settings.float_abi_index < IM_ARRAYSIZE(FloatAbiNames))
            {
                location.float_abi_index = settings.float_abi_index;
            }
            location.fpu_type_index = settings.fpu_type_index;
            const FpuTypeList fpu_types = GetFpuTypes(location.processor_index);
            if (location.fpu_type_index < 0 || location.fpu_type_index >= fpu_types.count)
                location.fpu_type_index = 0;
            location.cpu_flags = std::move(settings.cpu_flags);
            location.preprocessor_definitions =
                std::move(settings.preprocessor_definitions);
            location.generate_vscode_files = settings.generate_vscode_files;
            if (settings.vscode_intellisense_provider_index >= 0 &&
                settings.vscode_intellisense_provider_index <
                    IM_ARRAYSIZE(VsCodeIntelliSenseProviderNames))
            {
                location.vscode_intellisense_provider_index =
                    settings.vscode_intellisense_provider_index;
            }
            location.clangd_inlay_hints = settings.clangd_inlay_hints;
            location.clangd_header_insertion = settings.clangd_header_insertion;
            location.clangd_argument_placeholders = settings.clangd_argument_placeholders;
            if (settings.vscode_debug_server_index >= 0 &&
                settings.vscode_debug_server_index < IM_ARRAYSIZE(VsCodeDebugServerNames))
            {
                location.vscode_debug_server_index = settings.vscode_debug_server_index;
            }
            location.jlink_device = std::move(settings.jlink_device);
            location.jlink_server_path = std::move(settings.jlink_server_path);
            location.stlink_server_path = std::move(settings.stlink_server_path);
            location.stm32cubeprogrammer_path =
                std::move(settings.stm32cubeprogrammer_path);
            location.toolchain_kind_index = settings.toolchain_kind_index;
            for (int i = 0; i < 3; ++i)
                location.toolchain_paths[i] = std::move(settings.toolchain_paths[i]);
            location.arm_gcc_path = location.toolchain_paths[location.toolchain_kind_index];
            UpdateProjectLocation(location, true);
            if (location.vscode_debug_server_index == 1 &&
                (!IsStLinkServerValid(location) || !IsCubeProgrammerValid(location)))
            {
                AutoDiscoverStLinkTools(location);
                SaveSettings(location);
            }
            if (location.arm_gcc_path.empty() && location.toolchain_kind_index != 2)
            {
                AutoDiscoverArmGcc(location);
                SaveSettings(location);
            }
            return location;
        }
    }

    void ShowCMakeForge(bool* is_open, bool standalone)
    {
        static ProjectLocation location = LoadInitialLocation();

        ImGuiWindowFlags flags = ImGuiWindowFlags_None;
        if (standalone)
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);
            ImGui::SetNextWindowViewport(viewport->ID);
            flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
        }
        else
            ImGui::SetNextWindowSize(ImVec2(720.0f, 480.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("CMakeForge", is_open, flags))
        {
            ImGui::TextUnformatted("CMake 项目目录");
            ImGui::TextDisabled("后续扫描仅限于所选目录及其子目录。");
            ImGui::Spacing();

            // Reserve exactly enough horizontal space for the native Browse button.
            const float browse_button_width =
                ImGui::CalcTextSize("浏览...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SetNextItemWidth(-browse_button_width - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::InputTextWithHint(
                    "##cmake_project_directory",
                    "输入文件夹绝对路径",
                    &location.scan_root_text))
            {
                UpdateProjectLocation(location);
                if (location.validation_error.empty())
                    SaveSettings(location);
            }

            ImGui::SameLine();
            if (ImGui::Button("浏览..."))
            {
                const platform::FolderDialogResult result = platform::SelectFolder(
                    ImGui::GetWindowViewport()->PlatformHandleRaw);
                location.dialog_failed = result.status == platform::FolderDialogStatus::Failed;
                if (result.status == platform::FolderDialogStatus::Selected)
                {
                    location.scan_root_text = ToUtf8(result.path.lexically_normal());
                    UpdateProjectLocation(location);
                    SaveSettings(location);
                }
            }

            if (!location.scan_root_text.empty())
            {
                if (ImGui::Button("清除"))
                {
                    location = {};
                    SaveSettings(location);
                }
            }

            if (location.dialog_failed)
                ImGui::TextColored(ImVec4(0.75f, 0.12f, 0.12f, 1.0f), "无法打开文件夹选择窗口。");
            if (!location.validation_error.empty())
                ImGui::TextColored(
                    ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                    "%s",
                    location.validation_error.c_str());

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextUnformatted("扫描根目录");
            if (location.scan_root.empty())
                ImGui::TextDisabled("尚未选择");
            else
            {
                const std::string normalized_scan_root = ToUtf8(location.scan_root);
                ImGui::TextWrapped("%s", normalized_scan_root.c_str());
            }

            ImGui::Spacing();
            ImGui::TextUnformatted("生成设置");
            ImGui::TextUnformatted("项目名称");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint(
                    "##cmake_project_name",
                    "默认使用所选文件夹名称",
                    &location.project_name))
            {
                SaveSettings(location);
            }

            ImGui::TextUnformatted("处理器内核");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo(
                    "##cmake_processor",
                    &location.processor_index,
                    ProcessorNames,
                    IM_ARRAYSIZE(ProcessorNames)))
            {
                UpdateCpuFlags(location);
                SaveSettings(location);
            }

            if (ProcessorSupportsFpu(location.processor_index))
            {
                // Hardware floating-point controls are hidden for cores that cannot
                // use them, avoiding compiler flags that are invalid by construction.
                ImGui::TextUnformatted("Float ABI");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo(
                        "##cmake_float_abi",
                        &location.float_abi_index,
                        FloatAbiNames,
                        IM_ARRAYSIZE(FloatAbiNames)))
                {
                    UpdateCpuFlags(location);
                    SaveSettings(location);
                }

                const FpuTypeList fpu_types = GetFpuTypes(location.processor_index);
                ImGui::BeginDisabled(location.float_abi_index == 0);
                ImGui::TextUnformatted("FPU Type");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo(
                        "##cmake_fpu_type",
                        &location.fpu_type_index,
                        fpu_types.names,
                        fpu_types.count))
                {
                    UpdateCpuFlags(location);
                    SaveSettings(location);
                }
                ImGui::EndDisabled();
            }

            ImGui::TextUnformatted("处理器参数（可继续调整）");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint(
                    "##cmake_cpu_flags",
                    "例如：-mcpu=cortex-m4 -mthumb",
                    &location.cpu_flags))
            {
                SaveSettings(location);
            }

            ImGui::TextUnformatted("编译工具链");
            ImGui::SetNextItemWidth(-1.0f);
            const int previous_toolchain = location.toolchain_kind_index;
            if (ImGui::Combo("##arm_toolchain_kind", &location.toolchain_kind_index,
                    ToolchainNames, IM_ARRAYSIZE(ToolchainNames)))
            {
                location.toolchain_paths[previous_toolchain] = location.arm_gcc_path;
                location.arm_gcc_path = location.toolchain_paths[location.toolchain_kind_index];
                location.toolchain_version.clear();
                location.arm_gcc_discovery_message.clear();
                if (location.arm_gcc_path.empty() && location.toolchain_kind_index != 2)
                    AutoDiscoverArmGcc(location);
                SaveSettings(location);
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint("##arm_toolchain_path",
                    "安装目录、bin 目录或 arm-none-eabi-gcc.exe 完整路径", &location.arm_gcc_path))
            {
                location.toolchain_version.clear();
                location.arm_gcc_discovery_message.clear();
                SaveSettings(location);
            }
            if (ImGui::Button("选择工具链目录"))
            {
                const auto selected = platform::SelectFolder(ImGui::GetWindowViewport()->PlatformHandleRaw);
                if (selected.status == platform::FolderDialogStatus::Selected)
                {
                    location.arm_gcc_path = ToUtf8(selected.path);
                    location.toolchain_version.clear();
                    SaveSettings(location);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("选择 GCC 文件"))
            {
                const auto selected = platform::SelectExecutableFile(
                    ImGui::GetWindowViewport()->PlatformHandleRaw, L"选择 arm-none-eabi-gcc.exe");
                if (selected.status == platform::FileDialogStatus::Selected)
                {
                    location.arm_gcc_path = ToUtf8(selected.path);
                    location.toolchain_version.clear();
                    SaveSettings(location);
                }
            }
            if (location.toolchain_kind_index != 2)
            {
                if (ImGui::Button("自动查找工具链"))
                {
                    AutoDiscoverArmGcc(location);
                    SaveSettings(location);
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("检查工具和版本"))
            {
                location.toolchain_validation_key.clear();
                ResolvedArmToolchain toolchain;
                std::string error;
                if (ResolveArmToolchain(location.arm_gcc_path,
                        static_cast<ArmToolchainKind>(location.toolchain_kind_index),
                        location.generate_vscode_files, toolchain, error))
                    location.toolchain_version = ReadCompilerVersion(toolchain.gcc_path);
            }
            const std::string validation_key = location.arm_gcc_path + "|" +
                std::to_string(location.toolchain_kind_index) + "|" +
                std::to_string(location.generate_vscode_files);
            if (validation_key != location.toolchain_validation_key)
            {
                location.toolchain_validation_key = validation_key;
                ResolveArmToolchain(location.arm_gcc_path,
                    static_cast<ArmToolchainKind>(location.toolchain_kind_index),
                    location.generate_vscode_files, location.resolved_toolchain, location.toolchain_error);
            }
            if (!location.arm_gcc_discovery_message.empty())
                ImGui::TextWrapped("%s", location.arm_gcc_discovery_message.c_str());
            if (!location.toolchain_version.empty())
                ImGui::TextWrapped("%s", location.toolchain_version.c_str());
            if (!location.toolchain_error.empty())
                ImGui::TextWrapped("工具链不可用：%s", location.toolchain_error.c_str());
            ImGui::TextWrapped("编译、GDB 和 clangd 统一使用此安装。切换工具链后重新生成；若配置提示缓存不兼容，请清理对应预设的中间目录后重新配置。");

            ImGui::TextUnformatted("构建工具");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##cmake_build_system", &location.build_system_index,
                    BuildSystemNames, IM_ARRAYSIZE(BuildSystemNames)))
            {
                SaveSettings(location);
            }
            ImGui::TextWrapped(location.build_system_index == 0
                ? "CMake → Ninja → ARM 编译、链接。需要 ninja 位于 PATH。"
                : "CMake → Make → ARM 编译、链接。需要 mingw32-make 位于 PATH。");
            ImGui::TextWrapped("固件：build/<预设名>；中间文件：build/.cache/<预设名>。切换 Ninja/Make 后需清理对应中间目录再配置，保留固件和手写配置。");

            // The debug choice belongs to the target project, not the last global UI session.
            if (location.debug_settings_root != location.scan_root)
            {
                location.debug_settings_root = location.scan_root;
                location.generate_debug_info = true;
                location.debug_info_changed = false;
                location.debug_settings_error.clear();
                if (!location.scan_root.empty())
                {
                    LoadProjectDebugInfo(location.scan_root, location.generate_debug_info,
                        location.debug_settings_error);
                }
            }
            if (ImGui::Checkbox("生成调试信息（所有优化等级，-g3）", &location.generate_debug_info))
            {
                location.debug_info_changed = true;
            }
            ImGui::TextWrapped("默认开启，用于源码定位；关闭后使用 -g0。选择保存在工具链 CMake 文件中，重新生成时保留。");
            ImGui::TextWrapped("CMAKEFORGE_DEBUG_INFO 可通过 CMake 用户预设或 -D 单独覆盖此默认值。");
            if (!location.debug_settings_error.empty())
            {
                ImGui::TextWrapped("%s", location.debug_settings_error.c_str());
            }

            ImGui::TextUnformatted("预定义宏（每行一个）");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextMultiline(
                    "##cmake_preprocessor_definitions",
                    &location.preprocessor_definitions,
                    ImVec2(-1.0f, ImGui::GetTextLineHeight() * 4.5f)))
            {
                SaveSettings(location);
            }
            ImGui::TextDisabled("示例：USE_HAL_DRIVER 或 STM32G431xx");

            if (ImGui::Checkbox(
                    "生成 VS Code 配置（.vscode）",
                    &location.generate_vscode_files))
            {
                SaveSettings(location);
            }
            if (location.generate_vscode_files)
            {
                ImGui::Indent();
                ImGui::TextUnformatted("IntelliSense 提供程序");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo(
                        "##vscode_intellisense_provider",
                        &location.vscode_intellisense_provider_index,
                        VsCodeIntelliSenseProviderNames,
                        IM_ARRAYSIZE(VsCodeIntelliSenseProviderNames)))
                {
                    if (location.vscode_intellisense_provider_index == 1 &&
                        !IsArmGccValid(location))
                    {
                        AutoDiscoverArmGcc(location);
                    }
                    SaveSettings(location);
                }
                if (location.vscode_intellisense_provider_index == 1)
                {
                    ImGui::TextDisabled("clangd 将跟随 CMake Tools 当前选择的构建预设。");
                    ImGui::TextDisabled("补全和内联提示配置将写入项目根目录的 .clangd。");
                    ImGui::TextDisabled("clangd 查询路径使用上方选择的编译工具链。");
                    if (ImGui::Checkbox(
                            "显示 clangd 内联提示（参数名和推导类型）",
                            &location.clangd_inlay_hints))
                    {
                        SaveSettings(location);
                    }
                    if (ImGui::Checkbox(
                            "自动补全头文件（clangd 自动添加 #include）",
                            &location.clangd_header_insertion))
                    {
                        SaveSettings(location);
                    }
                    if (ImGui::Checkbox(
                            "函数补全填入参数占位符（类型和名称）",
                            &location.clangd_argument_placeholders))
                    {
                        SaveSettings(location);
                    }
                    ImGui::TextDisabled("默认关闭：补全为 foo()，参数由你填写。");
                }
                else
                    ImGui::TextDisabled("cpptools 将通过 CMake Tools 获取编译参数。");
                ImGui::TextDisabled("扩展的启用或禁用仍需在 VS Code 中手动控制。");

                ImGui::TextUnformatted("调试启动器");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo(
                        "##vscode_debug_server",
                        &location.vscode_debug_server_index,
                        VsCodeDebugServerNames,
                        IM_ARRAYSIZE(VsCodeDebugServerNames)))
                {
                    if (location.vscode_debug_server_index == 1 &&
                        (!IsStLinkServerValid(location) || !IsCubeProgrammerValid(location)))
                    {
                        AutoDiscoverStLinkTools(location);
                    }
                    SaveSettings(location);
                }
                if (location.vscode_debug_server_index == 1)
                {
                    ImGui::TextUnformatted("ST-LINK GDB Server（必填）");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputTextWithHint(
                            "##stlink_server_path",
                            "ST-LINK_gdbserver.exe 的完整路径",
                            &location.stlink_server_path))
                    {
                        location.stlink_discovery_message.clear();
                        SaveSettings(location);
                    }

                    ImGui::TextUnformatted("STM32CubeProgrammer（必填）");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputTextWithHint(
                            "##stm32cubeprogrammer_path",
                            "包含 STM32_Programmer_CLI.exe 的 bin 文件夹",
                            &location.stm32cubeprogrammer_path))
                    {
                        location.stlink_discovery_message.clear();
                        SaveSettings(location);
                    }

                    if (ImGui::Button("自动查找 ST-LINK 工具"))
                    {
                        AutoDiscoverStLinkTools(location);
                        SaveSettings(location);
                    }
                    if (!location.stlink_discovery_message.empty())
                        ImGui::TextDisabled("%s", location.stlink_discovery_message.c_str());
                    if (!IsStLinkServerValid(location))
                        ImGui::TextColored(
                            ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                            "找不到有效的 ST-LINK_gdbserver.exe。");
                    if (!IsCubeProgrammerValid(location))
                        ImGui::TextColored(
                            ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                            "所选目录中找不到 STM32_Programmer_CLI.exe。");
                }
                if (location.vscode_debug_server_index == 2)
                {
                    ImGui::TextUnformatted("J-Link 设备型号（必填）");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputTextWithHint(
                            "##jlink_device",
                            "例如：STM32G431CB",
                            &location.jlink_device))
                    {
                        SaveSettings(location);
                    }
                    if (location.jlink_device.empty())
                    {
                        ImGui::TextColored(
                            ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                            "J-Link 启动配置需要 SEGGER Device Identifier。");
                    }

                    ImGui::TextUnformatted("J-Link GDB Server（可选）");
                    ImGui::SetNextItemWidth(
                        -browse_button_width - ImGui::GetStyle().ItemSpacing.x);
                    if (ImGui::InputTextWithHint(
                            "##jlink_server_path",
                            "留空时使用系统 PATH 或 Cortex-Debug 配置",
                            &location.jlink_server_path))
                    {
                        location.jlink_dialog_failed = false;
                        SaveSettings(location);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("浏览...##jlink_server"))
                    {
                        const platform::FileDialogResult result =
                            platform::SelectExecutableFile(
                                ImGui::GetWindowViewport()->PlatformHandleRaw,
                                L"Select J-Link GDB Server");
                        location.jlink_dialog_failed =
                            result.status == platform::FileDialogStatus::Failed;
                        if (result.status == platform::FileDialogStatus::Selected)
                        {
                            location.jlink_server_path =
                                ToUtf8(result.path.lexically_normal());
                            SaveSettings(location);
                        }
                    }
                    if (location.jlink_dialog_failed)
                    {
                        ImGui::TextColored(
                            ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                            "无法打开文件选择窗口。");
                    }
                    if (!location.jlink_server_path.empty() &&
                        !IsJLinkServerValid(location))
                    {
                        ImGui::TextColored(
                            ImVec4(0.75f, 0.12f, 0.12f, 1.0f),
                            "请选择有效的 JLinkGDBServerCL.exe，或清空此路径。");
                    }
                }
                ImGui::TextDisabled("生成对应的 Cortex-Debug launch.json 配置。");
                ImGui::Unindent();
            }

            ImGui::Spacing();
            // Keep the output preview compact by default; users can expand it when
            // they need to inspect the exact generated directory structure.
            if (ImGui::TreeNodeEx(
                    "将生成的 CMake 环境",
                    ImGuiTreeNodeFlags_SpanAvailWidth))
            {
                ImGui::TextDisabled("CMakeLists.txt");
                ImGui::TextDisabled("CMakePresets.json");
                ImGui::TextDisabled("cmake/");
                ImGui::TextDisabled("  gcc-arm-none-eabi.cmake");
                ImGui::TextDisabled("  embedded/");
                ImGui::TextDisabled("    CMakeLists.txt");
                if (location.generate_vscode_files)
                {
                    if (location.vscode_intellisense_provider_index == 1)
                        ImGui::TextDisabled(".clangd");
                    ImGui::TextDisabled(".vscode/");
                    ImGui::TextDisabled("  launch.json");
                    ImGui::TextDisabled("  settings.json");
                }
                ImGui::TreePop();
            }

            ImGui::Spacing();
            const bool missing_jlink_device =
                location.generate_vscode_files &&
                location.vscode_debug_server_index == 2 &&
                location.jlink_device.empty();
            const bool invalid_stlink_tools =
                location.generate_vscode_files &&
                location.vscode_debug_server_index == 1 &&
                (!IsStLinkServerValid(location) || !IsCubeProgrammerValid(location));
            const bool invalid_jlink_server =
                location.generate_vscode_files &&
                location.vscode_debug_server_index == 2 &&
                !IsJLinkServerValid(location);
            ImGui::BeginDisabled(
                location.scan_root.empty() || !location.debug_settings_error.empty() || missing_jlink_device ||
                invalid_stlink_tools || invalid_jlink_server ||
                !location.toolchain_error.empty());
            if (ImGui::Button("扫描并生成 CMake 环境"))
            {
                // Persist first so a generation failure never discards the user's
                // platform selections or preprocessor definitions.
                SaveSettings(location);
                EnvironmentGenerationOptions options;
                options.toolchain_kind = static_cast<ArmToolchainKind>(location.toolchain_kind_index);
                options.arm_gcc_path = location.arm_gcc_path;
                options.build_system = static_cast<BuildSystem>(location.build_system_index);
                if (location.debug_info_changed)
                {
                    options.generate_debug_info = location.generate_debug_info;
                }
                options.project_name = location.project_name;
                options.cpu_flags = location.cpu_flags;
                options.preprocessor_definitions = location.preprocessor_definitions;
                options.generate_vscode_files = location.generate_vscode_files;
                options.vscode_intellisense_provider =
                    static_cast<VsCodeIntelliSenseProvider>(
                        location.vscode_intellisense_provider_index);
                options.clangd_query_driver = BuildClangdQueryDriver(location);
                options.clangd_inlay_hints = location.clangd_inlay_hints;
                options.clangd_header_insertion = location.clangd_header_insertion;
                options.clangd_argument_placeholders = location.clangd_argument_placeholders;
                options.vscode_debug_server = static_cast<VsCodeDebugServer>(
                    location.vscode_debug_server_index);
                options.jlink_device = location.jlink_device;
                options.jlink_server_path = location.jlink_server_path;
                options.stlink_server_path = location.stlink_server_path;
                options.stm32cubeprogrammer_path =
                    location.stm32cubeprogrammer_path;
                options.preview_only = true;
                location.generation_preview = GenerateEnvironment(location.scan_root, options);
                location.generation_message.clear();
                location.generation_succeeded = false;
                if (location.generation_preview.succeeded)
                {
                    location.preview_file = 0;
                    location.preview_scroll_file = -1;
                    ImGui::OpenPopup("检查生成变更");
                }
                else location.generation_message = "无法准备生成：" + location.generation_preview.error_message;
            }
            ImGui::EndDisabled();

            ImGui::SameLine();
            ImGui::BeginDisabled(location.scan_root.empty() || !location.validation_error.empty());
            if (ImGui::Button("删除生成配置..."))
            {
                location.confirm_deletion = false;
                if (PrepareGeneratedDeletion(location.scan_root, location.deletion_preview))
                    ImGui::OpenPopup("确认删除生成配置");
                else
                {
                    location.generation_succeeded = false;
                    location.generation_message = "无法准备删除：" + location.deletion_preview.error;
                }
            }
            ImGui::EndDisabled();
            DrawDeletionReview(location);
            DrawGenerationReview(location);
            if (!location.scan_root.empty() && HasPendingGeneratedUpdates(location.scan_root))
            {
                ImGui::TextWrapped("检测到中断的写入。恢复操作会核对文件内容；如果文件又被修改，将停止恢复并保留现场。");
                if (ImGui::Button("恢复到上次生成前"))
                {
                    std::string error;
                    location.generation_succeeded = RecoverGeneratedUpdates(location.scan_root, error);
                    location.generation_message = location.generation_succeeded ? "已恢复，请重新扫描。" : "恢复未完成：" + error;
                    if (location.generation_succeeded)
                        LoadProjectDebugInfo(location.scan_root, location.generate_debug_info, location.debug_settings_error);
                }
            }

            if (!location.generation_message.empty())
            {
                const ImVec4 message_color = location.generation_succeeded
                    ? ImVec4(0.12f, 0.45f, 0.25f, 1.0f)
                    : ImVec4(0.75f, 0.12f, 0.12f, 1.0f);
                ImGui::TextColored(
                    message_color,
                    "%s",
                    location.generation_message.c_str());
            }

            ImGui::Spacing();
            ImGui::TextDisabled("重新生成前预览差异；保留开发者修改，遇到冲突整批停止写入。");
        }

        ImGui::End();
    }
}
