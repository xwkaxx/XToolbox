#pragma once

#include "text_diff.h"

namespace xtoolbox::cmakeforge
{
    struct TextDiffView
    {
        std::string key;
        std::string text[2];
        TextDiff diff;
        std::vector<DiffVisibleRow> visible;
        std::vector<int> expanded;
        bool initialized = false;
        bool full = false;
        bool synchronized = true;
        bool enlarge = false;
        float list_height = 100.0f;
        float scroll[2] = {};
        float applied_scroll[2] = {-1.0f, -1.0f};
        float width[2] = {};
        float font_size = 0;
        int change = 0;
        int jump = -1;
        int selection_side = -1;
        std::size_t anchor = 0, caret = 0;
        bool selecting = false;
        bool reset_horizontal = false;
    };

    // Pure preview: takes const input and owns its selection/copy/display state.
    void DrawTextDiff(TextDiffView& view, const std::string& key,
        const std::string& before, const std::string& proposed, const char* right_label);
}
