#include "text_diff_view.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace xtoolbox::cmakeforge
{
    namespace
    {
        struct DisplayLine
        {
            std::string text;
            std::vector<std::size_t> bytes;
            std::vector<float> x;
        };

        DisplayLine LayoutLine(const std::string& source, const DiffLine& line)
        {
            DisplayLine display;
            float x = 0;
            int column = 0;
            for (std::size_t i = line.begin; i < line.end;)
            {
                display.bytes.push_back(i);
                display.x.push_back(x);
                auto next = i + 1;
                while (next < line.end && (static_cast<unsigned char>(source[next]) & 0xc0) == 0x80) ++next;
                const auto start = display.text.size();
                if (source[i] == '\t')
                {
                    const int spaces = 4 - column % 4;
                    display.text.append(static_cast<std::size_t>(spaces), ' ');
                    column += spaces;
                }
                else { display.text.append(source, i, next - i); ++column; }
                x += ImGui::CalcTextSize(display.text.data() + start, display.text.data() + display.text.size()).x;
                i = next;
            }
            display.bytes.push_back(line.end);
            display.x.push_back(x);
            return display;
        }

        float ByteX(const DisplayLine& display, std::size_t byte)
        {
            const auto it = std::lower_bound(display.bytes.begin(), display.bytes.end(), byte);
            return display.x[(std::min)(static_cast<std::size_t>(it - display.bytes.begin()), display.x.size() - 1)];
        }

        std::size_t HitByte(const DisplayLine& display, float x)
        {
            for (std::size_t i = 1; i < display.x.size(); ++i)
                if (x < (display.x[i - 1] + display.x[i]) * 0.5f) return display.bytes[i - 1];
            return display.bytes.back();
        }

        const char* Ending(const std::string& text, const DiffLine& line)
        {
            if (line.next == line.end) return "EOF";
            if (line.next - line.end == 2) return "CRLF";
            return text[line.end] == '\n' ? "LF" : "CR";
        }

        void CopySelection(const TextDiffView& view)
        {
            if (view.selection_side < 0 || view.anchor == view.caret) return;
            const auto begin = (std::min)(view.anchor, view.caret);
            const auto end = (std::max)(view.anchor, view.caret);
            ImGui::SetClipboardText(view.text[view.selection_side].substr(begin, end - begin).c_str());
        }

        void RebuildVisible(TextDiffView& view)
        {
            view.visible = MakeDiffVisibleRows(view.diff, view.full, view.expanded);
        }

        void ContinueToolbar(const char* label)
        {
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            const float next_width = ImGui::CalcTextSize(label).x + ImGui::GetFrameHeight() +
                ImGui::GetStyle().ItemSpacing.x * 2;
            if (ImGui::GetItemRectMax().x + next_width < right) ImGui::SameLine();
        }

        void DrawPane(TextDiffView& view, int side, float width, float height, int& expand)
        {
            ImGui::PushID(side);
            const float line_height = ImGui::GetTextLineHeightWithSpacing();
            const float gutter = ImGui::CalcTextSize("000000 + ").x;
            const float content_width = (std::max)(width - 20.0f, view.width[side] + gutter + 80.0f);
            if (view.jump >= 0)
            {
                const auto it = std::lower_bound(view.visible.begin(), view.visible.end(), view.jump,
                    [](const DiffVisibleRow& row, int target) { return row.row < target; });
                view.scroll[side] = (std::max)(0.0f,
                    static_cast<float>(it - view.visible.begin()) * line_height - 2 * line_height);
            }
            ImGui::SetNextWindowContentSize(ImVec2(content_width,
                static_cast<float>(view.visible.size()) * line_height));
            if (view.jump >= 0 || view.scroll[side] != view.applied_scroll[side] || view.reset_horizontal)
                ImGui::SetNextWindowScroll(ImVec2(view.reset_horizontal ? 0.0f : -1.0f, view.scroll[side]));
            ImGui::BeginChild("pane", ImVec2(width, height), ImGuiChildFlags_Borders,
                ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar | ImGuiWindowFlags_NoMove);
            const float old_scroll = view.scroll[side];
            view.scroll[side] = ImGui::GetScrollY();
            view.applied_scroll[side] = view.scroll[side];
            const bool focused = ImGui::IsWindowFocused();
            const auto mouse = ImGui::GetMousePos();
            const float selection_y = (std::clamp)(mouse.y,
                ImGui::GetWindowPos().y + ImGui::GetStyle().WindowPadding.y,
                ImGui::GetWindowPos().y + ImGui::GetWindowSize().y - ImGui::GetStyle().WindowPadding.y -
                    ImGui::GetStyle().ScrollbarSize - 1.0f);
            const float origin_x = ImGui::GetCursorScreenPos().x;
            const float origin_y = ImGui::GetCursorScreenPos().y;
            auto* draw = ImGui::GetWindowDrawList();
            const auto text_color = ImGui::GetColorU32(ImGuiCol_Text);
            const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const ImU32 line_color = side == 0 ? IM_COL32(220, 65, 65, 35) : IM_COL32(35, 165, 85, 35);
            const ImU32 word_color = side == 0 ? IM_COL32(220, 65, 65, 85) : IM_COL32(35, 165, 85, 85);
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(view.visible.size()), line_height);
            while (clipper.Step())
                for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
                {
                    const auto& visible = view.visible[index];
                    const float y = origin_y + static_cast<float>(index) * line_height;
                    ImGui::SetCursorScreenPos(ImVec2(origin_x, y));
                    ImGui::PushID(index);
                    if (visible.hidden_count)
                    {
                        char label[96];
                        std::snprintf(label, sizeof(label), "… %d 行相同内容（点击展开）", visible.hidden_count);
                        if (ImGui::Selectable(label, false, 0, ImVec2(content_width, line_height))) expand = visible.row;
                        ImGui::PopID();
                        continue;
                    }
                    const auto& row = view.diff.rows[visible.row];
                    const int number = side == 0 ? row.left : row.right;
                    if (row.changed)
                        draw->AddRectFilled(ImVec2(origin_x, y), ImVec2(origin_x + content_width, y + line_height), line_color);
                    if (!view.diff.changes.empty() && visible.row == view.diff.changes[view.change])
                        draw->AddRect(ImVec2(origin_x, y), ImVec2(origin_x + content_width, y + line_height),
                            ImGui::GetColorU32(ImGuiCol_ButtonHovered));
                    ImGui::InvisibleButton("line", ImVec2(content_width, line_height));
                    if (number >= 0)
                    {
                        const auto& line = view.diff.lines[side][number];
                        const auto display = LayoutLine(view.text[side], line);
                        const float text_x = origin_x + gutter;
                        char label[32];
                        std::snprintf(label, sizeof(label), "%6d %s", number + 1, row.changed ? (side == 0 ? "-" : "+") : " ");
                        draw->AddText(ImVec2(origin_x, y), muted, label);
                        if (row.changed && row.left >= 0 && row.right >= 0)
                        {
                            const auto begin = side == 0 ? row.left_begin : row.right_begin;
                            const auto end = side == 0 ? row.left_end : row.right_end;
                            if (end > begin) draw->AddRectFilled(ImVec2(text_x + ByteX(display, line.begin + begin), y),
                                ImVec2(text_x + ByteX(display, line.begin + end), y + line_height), word_color);
                        }
                        if (ImGui::IsItemClicked())
                        {
                            const auto hit = HitByte(display, mouse.x - text_x);
                            if (!ImGui::GetIO().KeyShift || view.selection_side != side) view.anchor = hit;
                            view.caret = hit;
                            view.selection_side = side;
                            view.selecting = true;
                        }
                        if (view.selecting && view.selection_side == side &&
                            ImGui::IsMouseDown(ImGuiMouseButton_Left) && selection_y >= y && selection_y < y + line_height)
                            view.caret = HitByte(display, mouse.x - text_x);
                        if (view.selection_side == side)
                        {
                            const auto begin = (std::max)(line.begin, (std::min)(view.anchor, view.caret));
                            const auto end = (std::min)(line.next, (std::max)(view.anchor, view.caret));
                            if (end > begin)
                                draw->AddRectFilled(ImVec2(text_x + ByteX(display, begin), y),
                                    ImVec2(text_x + ByteX(display, end) + (end > line.end ? 8.0f : 0.0f), y + line_height),
                                    ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
                        }
                        draw->AddText(ImVec2(text_x, y), text_color, display.text.c_str());
                        // EOL-only changes must not appear as identical colored lines.
                        if (row.changed)
                            draw->AddText(ImVec2(text_x + display.x.back() + 10, y), muted, Ending(view.text[side], line));
                    }
                    ImGui::PopID();
                }
            if (view.visible.empty()) ImGui::TextDisabled("空文件");
            if (focused && ImGui::GetIO().KeyCtrl)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_A))
                {
                    view.selection_side = side;
                    view.anchor = 0;
                    view.caret = view.text[side].size();
                }
                if (ImGui::IsKeyPressed(ImGuiKey_C)) CopySelection(view);
            }
            if (view.selecting && side == view.selection_side && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                const auto pos = ImGui::GetWindowPos();
                const auto size = ImGui::GetWindowSize();
                if (mouse.y < pos.y + 12) view.scroll[side] = (std::max)(0.0f, view.scroll[side] - line_height);
                if (mouse.y > pos.y + size.y - 24)
                    view.scroll[side] = (std::min)(ImGui::GetScrollMaxY(), view.scroll[side] + line_height);
            }
            if (view.synchronized && view.scroll[side] != old_scroll) view.scroll[1 - side] = view.scroll[side];
            ImGui::EndChild();
            ImGui::PopID();
        }
    }

    void DrawTextDiff(TextDiffView& view, const std::string& key,
        const std::string& before, const std::string& proposed, const char* right_label)
    {
        if (!view.initialized || view.key != key || view.text[0] != before || view.text[1] != proposed)
        {
            view.initialized = true;
            view.key = key;
            view.text[0] = before;
            view.text[1] = proposed;
            view.diff = CompareText(before, proposed);
            view.expanded.clear();
            view.change = 0;
            view.jump = view.diff.changes.empty() ? 0 : view.diff.changes.front();
            view.selection_side = -1;
            view.selecting = false;
            view.reset_horizontal = true;
            view.font_size = 0;
            RebuildVisible(view);
        }
        if (view.font_size != ImGui::GetFontSize())
        {
            view.font_size = ImGui::GetFontSize();
            for (int side = 0; side < 2; ++side)
            {
                view.width[side] = 0;
                for (const auto& line : view.diff.lines[side])
                    view.width[side] = (std::max)(view.width[side], LayoutLine(view.text[side], line).x.back());
            }
        }
        const int count = static_cast<int>(view.diff.changes.size());
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button("上一处差异"))
        {
            view.change = (view.change + count - 1) % count;
            view.jump = view.diff.changes[view.change];
        }
        ImGui::SameLine();
        if (ImGui::Button("下一处差异"))
        {
            view.change = (view.change + 1) % count;
            view.jump = view.diff.changes[view.change];
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("差异 %d / %d", count ? view.change + 1 : 0, count);
        ContinueToolbar("显示完整文件");
        if (ImGui::Checkbox("显示完整文件", &view.full))
        {
            RebuildVisible(view);
            view.jump = count ? view.diff.changes[view.change] : 0;
        }
        ContinueToolbar("同步滚动");
        if (ImGui::Checkbox("同步滚动", &view.synchronized) && view.synchronized) view.scroll[1] = view.scroll[0];
        ContinueToolbar("复制选中文本");
        ImGui::BeginDisabled(view.selection_side < 0 || view.anchor == view.caret);
        if (ImGui::Button("复制选中文本")) CopySelection(view);
        ImGui::EndDisabled();
        if (view.diff.simplified) ImGui::TextWrapped("差异范围较大，已简化为块对比；完整原文仍可查看和复制。");
        else if (!count) ImGui::TextDisabled("两侧内容完全相同。");
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        ImGui::BeginGroup();
        ImGui::TextUnformatted("当前文件（左）");
        ImGui::SameLine();
        if (ImGui::SmallButton("复制左侧全文")) ImGui::SetClipboardText(before.c_str());
        ImGui::EndGroup();
        ImGui::SameLine(width + ImGui::GetStyle().ItemSpacing.x);
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        if (ImGui::SmallButton("复制右侧全文")) ImGui::SetClipboardText(proposed.c_str());
        ImGui::SameLine();
        ImGui::TextWrapped("%s", right_label);
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        const float height = (std::max)(100.0f, ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ItemSpacing.y);
        int expand = -1;
        DrawPane(view, 0, width, height, expand);
        ImGui::SameLine();
        DrawPane(view, 1, width, height, expand);
        view.jump = -1;
        view.reset_horizontal = false;
        if (expand >= 0)
        {
            while (expand > 0 && !view.diff.rows[expand - 1].changed) --expand;
            view.expanded.push_back(expand);
            RebuildVisible(view);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) view.selecting = false;
    }
}
