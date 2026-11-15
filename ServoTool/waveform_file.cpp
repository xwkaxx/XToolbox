#include "waveform_file.h"
#include "scope_csv.h"
#include "session.h"
#include <Windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

namespace servo_tool {
namespace {
constexpr size_t maxPoints = 30000;
constexpr size_t maxChannels = 16;
constexpr size_t maxFileBytes = 16 * 1024 * 1024;

std::string_view Trim(std::string_view text) {
    auto first = text.find_first_not_of(" \r\t");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \r\t") - first + 1);
}

bool RowError(size_t row, const std::string& reason, std::string& error) {
    error = "第 " + std::to_string(row) + " 行：" + reason;
    return false;
}

std::string_view NextLine(std::string_view& text) {
    const auto end = text.find('\n');
    auto line = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    return line;
}

char DetectDelimiter(std::string_view header) {
    bool quoted = false;
    for (char c : header) {
        if (c == '"') quoted = !quoted;
        if (!quoted && (c == ',' || c == '\t' || c == ';')) return c;
    }
    return '\0';
}

int TimeUnitPower(std::string label) {
    for (char& c : label) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    auto unit = Trim(label);
    for (std::string_view name : {"time_from_latest", "timestamp", "time", "相对时间", "采样时间", "时间", "t"}) {
        if (unit.substr(0, name.size()) != name) continue;
        unit.remove_prefix(name.size());
        break;
    }
    const auto first = unit.find_first_not_of(" _/[(");
    if (first == unit.npos) return 9;
    unit = unit.substr(first, unit.find_last_not_of(" ])") - first + 1);
    if (unit == "s" || unit == "sec" || unit == "秒") return 9;
    if (unit == "ms" || unit == "毫秒") return 6;
    if (unit == "us" || unit == "µs" || unit == "μs" || unit == "微秒") return 3;
    if (unit == "ns" || unit == "纳秒") return 0;
    return -1;
}

struct Timestamp {
    uint64_t magnitude = 0;
    bool negative = false;
};

// Parse the decimal timestamp directly into nanoseconds. Subtracting two doubles
// first would lose closely spaced samples when the file uses Unix epoch seconds.
bool ParseTimestamp(std::string_view value, int unitPower, Timestamp& stamp) {
    if (value.empty() || value.size() > 128) return false;
    const bool negative = value.front() == '-';
    if (negative || value.front() == '+') value.remove_prefix(1);
    auto expAt = value.find_first_of("eE");
    int exponent = 0;
    if (expAt != value.npos) {
        auto exp = value.substr(expAt + 1);
        if (!exp.empty() && exp.front() == '+') {
            exp.remove_prefix(1);
            if (!exp.empty() && exp.front() == '-') return false;
        }
        if (exp.empty()) return false;
        const auto end = exp.data() + exp.size();
        const auto result = std::from_chars(exp.data(), end, exponent);
        if (result.ec != std::errc{} || result.ptr != end || exponent < -1000 || exponent > 1000) return false;
        value = value.substr(0, expAt);
    }
    std::string digits;
    int integralDigits = 0;
    bool decimal = false;
    for (char c : value) {
        if (c == '.' && !decimal) { decimal = true; continue; }
        if (c < '0' || c > '9') return false;
        digits.push_back(c);
        if (!decimal) ++integralDigits;
    }
    if (digits.empty()) return false;
    const int integerEnd = integralDigits + unitPower + exponent;
    uint64_t ns = 0;
    const auto first = digits.find_first_not_of('0');
    if (first != digits.npos && integerEnd > static_cast<int>(first)) {
        if (integerEnd - static_cast<int>(first) > 20) return false;
        if (integerEnd > static_cast<int>(digits.size())) digits.resize(integerEnd, '0');
        auto parsed = std::from_chars(digits.data() + first, digits.data() + integerEnd, ns);
        if (parsed.ec != std::errc{}) return false;
    }
    if (integerEnd >= 0 && integerEnd < static_cast<int>(digits.size()) && digits[integerEnd] >= '5') {
        if (ns == UINT64_MAX) return false;
        ++ns;
    }
    stamp = {ns, negative && ns != 0};
    return true;
}

bool ElapsedNs(Timestamp first, Timestamp now, uint64_t& elapsed) {
    if (first.negative != now.negative) {
        if (now.negative || first.magnitude > UINT64_MAX - now.magnitude) return false;
        elapsed = first.magnitude + now.magnitude;
    } else {
        if (first.negative) std::swap(first, now);
        if (now.magnitude < first.magnitude) return false;
        elapsed = now.magnitude - first.magnitude;
    }
    return true;
}

bool ParseValue(std::string_view value, double& number) {
    if (!value.empty() && value.front() == '+') {
        value.remove_prefix(1);
        if (!value.empty() && value.front() == '-') return false;
    }
    if (value.empty()) return false;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(number);
}

bool ParseTable(std::string_view text, Snapshot& destination, std::string& error) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    auto rows = text;
    const auto header = NextLine(rows);
    const char delimiter = DetectDelimiter(header);
    std::vector<std::string> fields;
    if (!delimiter || !ReadDelimitedFields(header, delimiter, fields))
        return RowError(1, "需要 UTF-8 波形表格。第一列为时间，其余列为通道名称。", error);
    if (fields[0] == "session") return ParseScopeCsv(text, destination, error);
    const int unitPower = TimeUnitPower(fields[0]);
    if (unitPower < 0 || fields[0].empty()) return RowError(1, "时间列请用 时间[s]、time[ms] 或 time[us] 等表头。", error);
    if (fields.size() < 2 || fields.size() > 1 + maxChannels)
        return RowError(1, "时间列后需要 1～16 个通道。", error);
    if (header.find('\0') != header.npos || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        header.data(), static_cast<int>(header.size()), nullptr, 0))
        return RowError(1, "表头必须使用 UTF-8 编码。", error);

    Snapshot record;
    record.description.tickNs = 1;
    const size_t channels = fields.size() - 1;
    record.description.channels.resize(channels);
    for (size_t c = 1; c <= channels; ++c) {
        auto name = Trim(fields[c]);
        std::string_view unit;
        const auto bracket = name.rfind('[');
        if (bracket != name.npos && name.back() == ']') {
            unit = Trim(name.substr(bracket + 1, name.size() - bracket - 2));
            name = Trim(name.substr(0, bracket));
        }
        if (name.empty() || name.size() + unit.size() > 512)
            return RowError(1, "通道名称不能为空，名称与单位合计最多 512 字节。", error);
        record.fileColumns.push_back({std::string(name), std::string(unit)});
    }

    Timestamp first;
    bool gap = false;
    for (size_t row = 2; !rows.empty(); ++row) {
        const auto line = NextLine(rows);
        if (Trim(line).empty()) { gap = true; continue; }
        if (!ReadDelimitedFields(line, delimiter, fields) || fields.size() != channels + 1)
            return RowError(row, "数据列数或引号与表头不符。无效的通道值可以留空。", error);
        // Excel may serialize a blank separator row as just its column delimiters.
        if (std::all_of(fields.begin(), fields.end(), [](const std::string& cell) { return Trim(cell).empty(); })) {
            gap = true;
            continue;
        }
        if (record.points.size() >= maxPoints) return RowError(row, "最多支持 30000 个采样点。", error);
        Timestamp stamp;
        if (!ParseTimestamp(Trim(fields[0]), unitPower, stamp))
            return RowError(row, "时间值无效或超出范围。", error);
        if (record.points.empty()) first = stamp;
        scope::Point point;
        if (!ElapsedNs(first, stamp, point.tick) || (!record.points.empty() && point.tick <= record.points.back().tick))
            return RowError(row, "采样时间须按先后顺序严格递增，最小可分辨间隔为 1 ns。", error);
        point.values.fill(std::numeric_limits<double>::quiet_NaN());
        for (size_t c = 0; c < channels; ++c) {
            const auto value = Trim(fields[c + 1]);
            if (value.empty()) continue;
            if (!ParseValue(value, point.values[c]))
                return RowError(row, "CH" + std::to_string(c + 1) + " 需要有限数值或空单元格。", error);
            point.valid |= static_cast<uint16_t>(1u << c);
        }
        point.gap = gap;
        if (gap) ++record.gaps;
        gap = false;
        record.points.push_back(point);
    }
    if (record.points.empty()) { error = "波形表格没有采样点。"; return false; }
    record.received = record.points.size();
    destination = std::move(record);
    return true;
}

}

bool LoadWaveform(const std::filesystem::path& path, Snapshot& destination, std::string& error) {
    error.clear();
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) { error = "无法打开波形文件。"; return false; }
    const std::streamoff bytes = input.tellg();
    if (bytes < 0 || bytes > static_cast<std::streamoff>(maxFileBytes)) {
        error = "无法读取波形文件大小或文件超过 16 MiB。"; return false;
    }
    std::string text(static_cast<size_t>(bytes), '\0');
    input.seekg(0);
    if (!input.read(text.data(), bytes) || input.peek() != std::ifstream::traits_type::eof()) {
        error = "读取波形失败，文件可能已更改。"; return false;
    }
    return ParseTable(text, destination, error);
}

bool SaveWaveformTable(const std::filesystem::path& path, const Snapshot& source, std::string& error) {
    error.clear();
    const size_t channels = source.description.channels.size();
    if (source.points.empty() || source.points.size() > maxPoints || !channels || channels > maxChannels
        || !source.description.tickNs || (!source.fileColumns.empty() && source.fileColumns.size() != channels)) {
        error = "当前波形没有可保存的有效记录。"; return false;
    }
    const char delimiter = _wcsicmp(path.extension().c_str(), L".csv") == 0 ? ',' : '\t';
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "\xEF\xBB\xBF" << "time[s]";
    for (size_t c = 0; c < channels; ++c) {
        const std::string name = source.ChannelName(c), unit = source.ChannelUnit(c);
        out << delimiter;
        WriteDelimitedCell(out, unit.empty() && (name.empty() || name.back() != ']') ? name : name + "[" + unit + "]", delimiter);
    }
    out << "\r\n" << std::setprecision(std::numeric_limits<double>::max_digits10);
    const uint64_t latest = source.points.back().tick;
    for (const auto& point : source.points) {
        if (point.gap) out << "\r\n";
        const uint64_t ticks = latest - point.tick;
        if (point.tick > latest || ticks > UINT64_MAX / source.description.tickNs) {
            error = "波形时间跨度超过表格支持范围。"; return false;
        }
        const uint64_t ns = ticks * source.description.tickNs;
        if (ns) out << '-';
        out << ns / 1000000000u;
        if (ns % 1000000000u) out << '.' << std::setw(9) << std::setfill('0') << ns % 1000000000u;
        for (size_t c = 0; c < channels; ++c) {
            out << delimiter;
            if (point.valid & (1u << c)) out << point.values[c];
        }
        out << "\r\n";
    }
    if (!out.good() || out.tellp() > static_cast<std::streamoff>(maxFileBytes)) {
        error = "写入波形表格失败，或输出超过 16 MiB。"; return false;
    }
    return WriteWaveformBytes(path, out.str(), error);
}
}
