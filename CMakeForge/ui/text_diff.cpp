#include "text_diff.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace xtoolbox::cmakeforge
{
    namespace
    {
        std::vector<DiffLine> SplitLines(const std::string& text)
        {
            std::vector<DiffLine> lines;
            std::size_t begin = 0;
            while (begin < text.size())
            {
                const auto lf = text.find('\n', begin);
                const auto next = lf == std::string::npos ? text.size() : lf + 1;
                auto end = lf == std::string::npos ? text.size() : lf;
                if (end > begin && text[end - 1] == '\r') --end;
                lines.push_back({begin, end, next});
                begin = next;
            }
            return lines;
        }

        bool Continuation(unsigned char c) { return (c & 0xc0) == 0x80; }

        void Highlight(DiffRow& row, const TextDiff& diff, const std::string& left, const std::string& right)
        {
            const auto& a = diff.lines[0][row.left];
            const auto& b = diff.lines[1][row.right];
            const std::string_view x(left.data() + a.begin, a.end - a.begin);
            const std::string_view y(right.data() + b.begin, b.end - b.begin);
            std::size_t prefix = 0;
            while (prefix < x.size() && prefix < y.size() && x[prefix] == y[prefix]) ++prefix;
            while (prefix > 0 && ((prefix < x.size() && Continuation(x[prefix])) ||
                (prefix < y.size() && Continuation(y[prefix])))) --prefix;
            std::size_t suffix = 0;
            while (suffix < x.size() - prefix && suffix < y.size() - prefix &&
                x[x.size() - suffix - 1] == y[y.size() - suffix - 1]) ++suffix;
            while (suffix > 0 && (Continuation(x[x.size() - suffix]) || Continuation(y[y.size() - suffix]))) --suffix;
            row.left_begin = row.right_begin = prefix;
            row.left_end = x.size() - suffix;
            row.right_end = y.size() - suffix;
        }
    }

    TextDiff CompareText(const std::string& left, const std::string& right)
    {
        TextDiff result;
        result.lines[0] = SplitLines(left);
        result.lines[1] = SplitLines(right);
        const int n = static_cast<int>(result.lines[0].size());
        const int m = static_cast<int>(result.lines[1].size());
        const auto equal = [&](int a, int b)
        {
            const auto& x = result.lines[0][a];
            const auto& y = result.lines[1][b];
            return std::string_view(left.data() + x.begin, x.next - x.begin) ==
                std::string_view(right.data() + y.begin, y.next - y.begin);
        };
        int prefix = 0, suffix = 0;
        while (prefix < n && prefix < m && equal(prefix, prefix)) ++prefix;
        while (suffix < n - prefix && suffix < m - prefix && equal(n - suffix - 1, m - suffix - 1)) ++suffix;
        for (int i = 0; i < prefix; ++i) result.rows.push_back({i, i, false});

        // Bound both time and memory for unrelated large inputs. A coarse block is
        // still a faithful comparison; it never affects generation or merging.
        const int a_count = n - prefix - suffix, b_count = m - prefix - suffix;
        constexpr std::size_t max_cells = 4 * 1024 * 1024;
        const auto cells = (static_cast<std::size_t>(a_count) + 1) * (static_cast<std::size_t>(b_count) + 1);
        std::vector<std::pair<int, int>> matches;
        if (cells <= max_cells && a_count && b_count)
        {
            const std::size_t stride = static_cast<std::size_t>(b_count) + 1;
            std::vector<int> lcs(cells);
            for (int i = a_count - 1; i >= 0; --i)
                for (int j = b_count - 1; j >= 0; --j)
                    lcs[i * stride + j] = equal(prefix + i, prefix + j) ?
                        1 + lcs[(i + 1) * stride + j + 1] :
                        (std::max)(lcs[(i + 1) * stride + j], lcs[i * stride + j + 1]);
            int i = 0, j = 0;
            while (i < a_count && j < b_count)
            {
                if (equal(prefix + i, prefix + j)) { matches.emplace_back(prefix + i++, prefix + j++); }
                else if (lcs[(i + 1) * stride + j] >= lcs[i * stride + j + 1]) ++i;
                else ++j;
            }
        }
        else result.simplified = a_count > 0 && b_count > 0 && cells > max_cells;
        matches.emplace_back(n - suffix, m - suffix);
        int a = prefix, b = prefix;
        for (const auto& match : matches)
        {
            while (a < match.first || b < match.second)
            {
                DiffRow row;
                row.changed = true;
                if (a < match.first) row.left = a++;
                if (b < match.second) row.right = b++;
                if (row.left >= 0 && row.right >= 0) Highlight(row, result, left, right);
                result.rows.push_back(row);
            }
            if (a < n - suffix && b < m - suffix) result.rows.push_back({a++, b++, false});
        }
        for (int i = 0; i < suffix; ++i) result.rows.push_back({n - suffix + i, m - suffix + i, false});
        for (int i = 0; i < static_cast<int>(result.rows.size()); ++i)
            if (result.rows[i].changed && (i == 0 || !result.rows[i - 1].changed)) result.changes.push_back(i);
        return result;
    }

    std::vector<DiffVisibleRow> MakeDiffVisibleRows(const TextDiff& diff, bool full,
        const std::vector<int>& expanded)
    {
        std::vector<DiffVisibleRow> visible;
        const int count = static_cast<int>(diff.rows.size());
        for (int i = 0; i < count;)
        {
            if (full || diff.rows[i].changed) { visible.push_back({i++, 0}); continue; }
            const int start = i;
            while (i < count && !diff.rows[i].changed) ++i;
            const int keep_before = start > 0 ? (std::min)(3, i - start) : 0;
            const int keep_after = i < count ? (std::min)(3, i - start - keep_before) : 0;
            const int hidden = i - start - keep_before - keep_after;
            if (hidden < 2 || std::find(expanded.begin(), expanded.end(), start) != expanded.end())
                for (int j = start; j < i; ++j) visible.push_back({j, 0});
            else
            {
                for (int j = start; j < start + keep_before; ++j) visible.push_back({j, 0});
                visible.push_back({start + keep_before, hidden});
                for (int j = i - keep_after; j < i; ++j) visible.push_back({j, 0});
            }
        }
        return visible;
    }
}
