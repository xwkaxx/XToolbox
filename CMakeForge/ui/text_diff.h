#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace xtoolbox::cmakeforge
{
    // Display-only model. Offsets always refer to the original, unmodified bytes.
    struct DiffLine
    {
        std::size_t begin = 0;
        std::size_t end = 0;
        std::size_t next = 0;
    };

    struct DiffRow
    {
        int left = -1;
        int right = -1;
        bool changed = false;
        std::size_t left_begin = 0, left_end = 0;
        std::size_t right_begin = 0, right_end = 0;
    };

    struct TextDiff
    {
        std::vector<DiffLine> lines[2];
        std::vector<DiffRow> rows;
        std::vector<int> changes;
        bool simplified = false;
    };

    struct DiffVisibleRow
    {
        int row = 0;
        int hidden_count = 0;
    };

    TextDiff CompareText(const std::string& left, const std::string& right);
    std::vector<DiffVisibleRow> MakeDiffVisibleRows(const TextDiff& diff, bool full,
        const std::vector<int>& expanded);
}
