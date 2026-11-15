/**
 * @file jsonc_merge.h
 * @brief JSON/JSONC 字段级三方合并，保留当前文档未改动部分的原始文本。
 */
#pragma once
#include <string>

namespace xtoolbox::cmakeforge
{
    bool NormalizeJsonConfiguration(const std::string& current, std::string& json, std::string& error);
    bool MergeJsonConfiguration(const std::string& baseline, const std::string& current,
        const std::string& generated, bool allow_comments, std::string& merged, std::string& error,
        bool keep_developer_edits = false);
}
