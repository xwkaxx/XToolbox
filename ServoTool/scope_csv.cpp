#include "scope_csv.h"
#include "session.h"
#include "signal_catalog.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace servo_tool {
namespace {
constexpr size_t metadataColumns = 6;
constexpr size_t maxChannels = 16;
constexpr size_t maxPoints = 30000;
constexpr size_t maxFileBytes = 16 * 1024 * 1024;
using Fields = std::array<std::string_view, metadataColumns + maxChannels>;

std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

}

bool ReadDelimitedFields(std::string_view line, char delimiter, std::vector<std::string>& fields) {
    fields.clear();
    for (;;) {
        if (fields.size() >= metadataColumns + maxChannels) return false;
        auto& field = fields.emplace_back();
        if (!line.empty() && line.front() == '"') {
            line.remove_prefix(1);
            for (;;) {
                const auto quote = line.find('"');
                if (quote == line.npos) return false;
                field.append(line.substr(0, quote));
                line.remove_prefix(quote + 1);
                if (line.empty() || line.front() != '"') break;
                field.push_back('"');
                line.remove_prefix(1);
            }
            while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
            if (!line.empty() && line.front() != delimiter) return false;
        } else {
            const auto end = line.find(delimiter);
            const auto cell = Trim(line.substr(0, end));
            if (cell.find('"') != cell.npos) return false;
            field.assign(cell);
            line.remove_prefix(end == line.npos ? line.size() : end);
        }
        if (line.empty()) return true;
        line.remove_prefix(1);
    }
}

void WriteDelimitedCell(std::ostream& out, const std::string& text, char delimiter) {
    if (Trim(text).size() == text.size() && text.find(delimiter) == text.npos && text.find('"') == text.npos) {
        out << text;
        return;
    }
    out << '"';
    for (char c : text) { if (c == '"') out << '"'; out << c; }
    out << '"';
}

namespace {
// Numeric samples and legacy column headers do not require CSV unescaping.
// Accept optional surrounding quotes, and keep an empty final channel field.
size_t SplitRecord(std::string_view line, Fields& fields) {
    size_t count = 0;
    for (;;) {
        if (count == fields.size()) return count + 1;
        const auto comma = line.find(',');
        auto field = Trim(line.substr(0, comma));
        if (field.size() >= 2 && field.front() == '"' && field.back() == '"')
            field = field.substr(1, field.size() - 2);
        fields[count++] = field;
        if (comma == line.npos) return count;
        line.remove_prefix(comma + 1);
    }
}

template<typename T>
bool ParseNumber(std::string_view field, T& value) {
    if (field.empty()) return false;
    const char* end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool FailLine(size_t line, const std::string& reason, std::string& error) {
    error = "第 " + std::to_string(line) + " 行：" + reason;
    return false;
}

bool FitsEncoding(double value, uint8_t encoding) {
    if (!std::isfinite(value)) return false;
    if (encoding == 4) return std::abs(value) <= std::numeric_limits<float>::max();
    if (encoding == 3) return std::trunc(value) == value && value >= 0 && value <= UINT32_MAX;
    if (encoding == 2) return std::trunc(value) == value && value >= INT32_MIN && value <= INT32_MAX;
    return false;
}

bool ParseHeader(const Fields& fields, size_t count, scope::Description& description, std::string& error) {
    constexpr std::array<std::string_view, metadataColumns> required{
        "session", "acquisition", "tick", "time_from_latest_s", "gap", "valid_mask"
    };
    if (count <= required.size() || count > fields.size() ||
        !std::equal(required.begin(), required.end(), fields.begin()))
        return FailLine(1, "需要 ServoTool 导出的波形表头和 1～16 个通道。", error);

    const bool embedded = fields[metadataColumns] == "CH1";
    for (size_t i = metadataColumns; i < count; ++i) {
        const auto column = "CH" + std::to_string(i - metadataColumns + 1);
        if (embedded) {
            if (fields[i] != column) return FailLine(1, "通道列应按 CH1 至 CH16 顺序编号。", error);
            description.channels.emplace_back(); // The following #channel-v1 records supply the wire descriptors.
            continue;
        }
        const auto& catalog = scope::Signals();
        const auto signal = std::find_if(catalog.begin(), catalog.end(), [&](const scope::Signal& entry) {
            return fields[i] == column + "_" + entry.name + "[" + entry.unit + "]";
        });
        if (signal == catalog.end())
            return FailLine(1, column + " 通道序号、信号名称或单位与导出格式不符。", error);
        description.channels.push_back({signal->id, signal->encoding});
    }
    // V3 exports use a 1 ms device tick. The CSV does not include the configured divider.
    description.tickNs = ScopeExampleTickNs;
    description.pointBytes = static_cast<uint16_t>(ScopePointBytes(static_cast<int>(description.channels.size())));
    return true;
}

bool ValidLabel(const std::string& text, bool allowEmpty) {
    if (text.empty()) return allowEmpty;
    if (text.size() > 256 || (!allowEmpty && Trim(text).empty()) ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) != 0;
}

bool ParseChannel(std::string_view line, size_t row, size_t index, size_t channelCount, SignalCatalog& catalog,
                  scope::Channel& channel, std::string& error) {
    std::vector<std::string> fields;
    size_t number = 0;
    uint16_t id = 0;
    if (!ReadDelimitedFields(line, ',', fields) || fields.size() != metadataColumns + channelCount ||
        std::any_of(fields.begin() + metadataColumns, fields.end(), [](const std::string& s) { return !s.empty(); }) ||
        fields[0] != "#channel-v1" ||
        !ParseNumber(fields[1], number) || number != index + 1 || !ParseNumber(fields[2], id) || id == 0)
        return FailLine(row, "需要按通道顺序排列的 #channel-v1 描述和有效的信号 ID。", error);
    uint8_t encoding = 2;
    while (encoding <= 4 && fields[3] != SignalTypeName(encoding)) ++encoding;
    if (encoding > 4 || !ValidLabel(fields[4], false) || !ValidLabel(fields[5], true))
        return FailLine(row, "通道名称、单位或数据类型无效。", error);
    if (const auto* existing = catalog.Find(id)) {
        if (existing->encoding != encoding || existing->name != fields[4] || existing->unit != fields[5])
            return FailLine(row, "同一信号 ID 的通道描述不一致。", error);
    } else {
        catalog.signals.push_back({id, std::move(fields[4]), std::move(fields[5]), encoding});
    }
    channel = {id, encoding};
    return true;
}

bool ParseSample(const Fields& fields, size_t row, Snapshot& record, double& seconds, std::string& error) {
    auto& description = record.description;
    uint64_t session = 0;
    uint32_t acquisition = 0;
    if (!ParseNumber(fields[0], session) || !session || !ParseNumber(fields[1], acquisition) || !acquisition)
        return FailLine(row, "会话编号和采集编号必须是非零整数。", error);
    if (record.points.empty()) {
        description.session = session;
        description.acquisition = acquisition;
    } else if (session != description.session || acquisition != description.acquisition) {
        return FailLine(row, "同一波形文件内的会话编号和采集编号必须一致。", error);
    }

    scope::Point point;
    if (!ParseNumber(fields[2], point.tick) || (!record.points.empty() && point.tick <= record.points.back().tick))
        return FailLine(row, "tick 必须是严格递增的无符号 64 位整数。", error);
    if (!ParseNumber(fields[3], seconds) || !std::isfinite(seconds) || seconds > 0)
        return FailLine(row, "相对最新采样的时间必须是零或负的有限秒数。", error);
    if (fields[4] != "0" && fields[4] != "1")
        return FailLine(row, "gap 必须是 0 或 1。", error);
    point.gap = fields[4] == "1";
    const size_t channelCount = description.channels.size();
    if (!ParseNumber(fields[5], point.valid) || (uint32_t(point.valid) >> channelCount) != 0)
        return FailLine(row, "valid_mask 超出所选通道范围。", error);
    point.values.fill(std::numeric_limits<double>::quiet_NaN());
    for (size_t i = 0; i < channelCount; ++i) {
        const auto field = fields[metadataColumns + i];
        if ((point.valid & (1u << i)) == 0) {
            if (!field.empty()) return FailLine(row, "CH" + std::to_string(i + 1) + " 标为无效，数值列应留空。", error);
            continue;
        }
        double value;
        if (!ParseNumber(field, value) || !std::isfinite(value))
            return FailLine(row, "CH" + std::to_string(i + 1) + " 缺少有效数值。", error);
        if (!FitsEncoding(value, description.channels[i].encoding))
            return FailLine(row, "CH" + std::to_string(i + 1) + " 的数值不符合信号类型。", error);
        point.values[i] = value;
    }
    record.points.push_back(point);
    if (point.gap) ++record.gaps;
    return true;
}
}

bool ParseScopeCsv(std::string_view remaining, Snapshot& destination, std::string& error) {
    error.clear();
    if (remaining.size() > maxFileBytes) { error = "CSV 文件超过 16 MiB。"; return false; }
    if (remaining.substr(0, 3) == "\xEF\xBB\xBF") remaining.remove_prefix(3);
    Snapshot record;
    Fields fields;
    std::shared_ptr<SignalCatalog> embedded;
    size_t nextChannel = 0;
    struct TimeField { size_t row; double seconds; };
    std::vector<TimeField> times;
    size_t row = 0;
    while (!remaining.empty()) {
        ++row;
        const auto newline = remaining.find('\n');
        const auto line = Trim(remaining.substr(0, newline));
        remaining.remove_prefix(newline == remaining.npos ? remaining.size() : newline + 1);
        if (row > 1 && line.empty()) continue;
        if (embedded && nextChannel < record.description.channels.size()) {
            auto& channels = record.description.channels;
            if (!ParseChannel(line, row, nextChannel, channels.size(), *embedded, channels[nextChannel], error)) return false;
            ++nextChannel;
            continue;
        }
        const size_t count = SplitRecord(line, fields);
        if (row == 1) {
            if (!ParseHeader(fields, count, record.description, error)) return false;
            if (fields[metadataColumns] == "CH1") {
                embedded = std::make_shared<SignalCatalog>();
                embedded->name = "文件内的信号定义";
            }
            continue;
        }
        if (count != metadataColumns + record.description.channels.size())
            return FailLine(row, "数据列数与表头不符。", error);
        if (record.points.size() == maxPoints)
            return FailLine(row, "单份记录最多支持 30000 个采样点。", error);
        double seconds;
        if (!ParseSample(fields, row, record, seconds, error)) return false;
        times.push_back({row, seconds});
    }
    if (record.points.empty()) { error = "CSV 文件中没有可导入的采样点。"; return false; }
    if (times.back().seconds != 0) return FailLine(times.back().row, "最新采样点的相对时间应为 0。", error);
    const uint64_t latest = record.points.back().tick;
    for (size_t i = 0; i < times.size(); ++i) {
        const double expected = -static_cast<double>(latest - record.points[i].tick) * record.description.tickNs / 1e9;
        const double tolerance = std::max(1e-9, std::abs(expected) * 1e-14);
        if (std::abs(times[i].seconds - expected) > tolerance)
            return FailLine(times[i].row, "相对时间与设备 tick 不一致。", error);
    }
    record.originTick = record.points.front().tick;
    record.received = record.points.size();
    record.catalog = std::move(embedded);
    destination = std::move(record);
    return true;
}

bool SaveScopeCsv(const std::filesystem::path& path, const Snapshot& record, std::string& error) {
    error.clear();
    const auto& desc = record.description;
    if (record.points.empty() || record.points.size() > maxPoints || desc.channels.empty() || desc.channels.size() > maxChannels) {
        error = "请先选择包含 1～16 通道、1～30000 个采样点的波形记录。";
        return false;
    }
    if (!record.fileColumns.empty() || !desc.session || !desc.acquisition || desc.tickNs != ScopeExampleTickNs) {
        error = "波形缺少有效的设备会话、采集编号或 V3 时基。";
        return false;
    }
    bool embedChannels = false;
    for (size_t i = 0; i < desc.channels.size(); ++i) {
        const auto& channel = desc.channels[i];
        const auto* legacy = scope::FindSignal(channel.signal);
        if (!record.catalog && legacy && legacy->encoding == channel.encoding) continue;
        const auto* selected = record.catalog ? record.catalog->Find(channel.signal) : nullptr;
        if (!selected || selected->encoding != channel.encoding)
            return FailLine(1, "CH" + std::to_string(i + 1) + " 的信号或编码与采集时的目录不符。", error);
        if (!legacy || selected->encoding != legacy->encoding ||
            selected->name != legacy->name || selected->unit != legacy->unit)
            embedChannels = true;
    }
    std::ostringstream csv;
    csv.imbue(std::locale::classic());
    csv << "\xEF\xBB\xBF" << "session,acquisition,tick,time_from_latest_s,gap,valid_mask";
    for (size_t i = 0; i < desc.channels.size(); ++i) {
        csv << ",CH" << i + 1;
        if (!embedChannels) csv << '_' << record.ChannelName(i) << '[' << record.ChannelUnit(i) << ']';
    }
    if (embedChannels) {
        for (size_t i = 0; i < desc.channels.size(); ++i) {
            const auto& channel = desc.channels[i];
            csv << "\n#channel-v1," << i + 1 << ',' << channel.signal << ',' << SignalTypeName(channel.encoding) << ',';
            WriteDelimitedCell(csv, record.ChannelName(i), ',');
            csv << ',';
            WriteDelimitedCell(csv, record.ChannelUnit(i), ',');
            csv << std::string(desc.channels.size(), ','); // Keep every CSV row the same width.
        }
    }
    csv << '\n' << std::setprecision(17);
    const uint64_t latest = record.points.back().tick;
    for (size_t i = 0; i < record.points.size(); ++i) {
        const auto& point = record.points[i];
        if (point.tick > latest || (i && point.tick <= record.points[i - 1].tick))
            return FailLine(i + 2, "采样点 tick 必须严格递增。", error);
        if ((uint32_t(point.valid) >> desc.channels.size()) != 0)
            return FailLine(i + 2, "有效位超出通道范围。", error);
        const double seconds = point.tick == latest ? 0.0 : -double(latest - point.tick) * desc.tickNs / 1e9;
        csv << desc.session << ',' << desc.acquisition << ',' << point.tick << ','
            << seconds << ',' << point.gap << ',' << point.valid;
        for (size_t c = 0; c < desc.channels.size(); ++c) {
            csv << ',';
            if (point.valid & (1u << c)) {
                if (!FitsEncoding(point.values[c], desc.channels[c].encoding))
                    return FailLine(i + 2, "CH" + std::to_string(c + 1) + " 的数值不符合信号类型。", error);
                csv << point.values[c];
            }
        }
        csv << '\n';
    }
    if (!csv) { error = "生成 CSV 失败。"; return false; }
    return WriteWaveformBytes(path, csv.str(), error);
}

bool WriteWaveformBytes(const std::filesystem::path& path, const std::string& bytes, std::string& error) {
    error.clear();
    if (bytes.size() > maxFileBytes) { error = "波形文件超过 16 MiB。"; return false; }
    // Create a new sibling file and replace the destination only after a complete write.
    std::filesystem::path temporary;
    HANDLE handle = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        temporary = path.parent_path() / (L".servotool-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(attempt) + L".tmp");
        if (temporary == path) continue;
        handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (handle == INVALID_HANDLE_VALUE) { error = "无法创建波形临时文件，请检查保存目录和权限。"; return false; }
    DWORD written = 0;
    const bool complete = WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
        && written == bytes.size();
    const bool closed = CloseHandle(handle) != FALSE;
    if (complete && closed && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary.c_str());
    error = "波形保存失败，请检查文件占用、权限或磁盘空间。";
    return false;
}
}
