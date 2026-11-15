/**
 * @file generated_update.h
 * @brief 生成预览、三方合并与可恢复的批量写入；不以来源标记授予覆盖权限。
 */
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace xtoolbox::cmakeforge
{
    enum class GenerationResolution { Automatic, KeepEdits, UseGenerated };

    struct GeneratedFileUpdate
    {
        std::string relative_path;
        std::string generated;
        // Recognized previous template, used only for conservative first migration.
        std::string legacy_template;
        bool initialize_only = false;
        bool existed = false;
        bool keep_absent = false;
        bool can_keep_edits = false;
        std::string kept_edits;
        std::string before;
        std::string after;
        std::string conflict;
        GenerationResolution resolution = GenerationResolution::Automatic;
    };

    struct GenerationPlan
    {
        std::filesystem::path project_root;
        std::vector<GeneratedFileUpdate> files;
        bool state_existed = false;
        std::string state_before;
        std::string legacy_state_before;
        bool legacy_state_existed = false;
        std::string error;
    };

    // Preparation is read-only, including when a conflict or pending journal exists.
    bool PrepareGeneratedUpdates(GenerationPlan& plan);
    bool CommitGeneratedUpdates(GenerationPlan& plan, std::string& error);
    // Recovery verifies every destination before restoring the previous transaction.
    bool RecoverGeneratedUpdates(const std::filesystem::path& root, std::string& error);
    std::filesystem::path GenerationCacheDirectory(const std::filesystem::path& root);
    bool HasPendingGeneratedUpdates(const std::filesystem::path& root);
    struct GeneratedDeletionPlan
    {
        std::filesystem::path project_root;
        std::vector<GeneratedFileUpdate> files;
        std::vector<std::string> checked_paths;
        bool prepared = false;
        std::string error;
    };
    // Fixed, non-recursive scope. Modified contents are included; preparation never deletes.
    bool PrepareGeneratedDeletion(const std::filesystem::path& root, GeneratedDeletionPlan& plan);
    bool DeleteGeneratedConfiguration(GeneratedDeletionPlan& plan, bool confirmed, std::string& error);
    std::string ManagedBlock(const std::string& name, const std::string& content);
}
