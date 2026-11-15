#include "signal_catalog.h"
#include "../ThirdParty/nlohmann/json.hpp"
#include <algorithm>
#include <bitset>
#include <charconv>
#include <fstream>
#include <set>
#include <stdexcept>

namespace servo_tool {
namespace {
using Json = nlohmann::json;

uint16_t ReadId(const Json& value) {
    if (value.is_number_integer()) {
        const auto id = value.get<uint64_t>();
        if (id >= 1 && id <= UINT16_MAX) return static_cast<uint16_t>(id);
    } else if (value.is_string()) {
        const auto& text = value.get_ref<const std::string&>();
        if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
            uint16_t id = 0;
            const char* end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data() + 2, end, id, 16);
            if (parsed.ec == std::errc{} && parsed.ptr == end && id != 0) return id;
        }
    }
    throw std::runtime_error("信号 ID 须为 1～65535 的整数或带 0x 前缀的十六进制字符串。");
}

std::string ReadText(const Json& item, const char* key, bool allowEmpty = false) {
    const auto field = item.find(key);
    if (field != item.end() && field->is_string()) {
        const auto& s = field->get_ref<const std::string&>();
        if (s.size() <= 256 && (allowEmpty || s.find_first_not_of(' ') != s.npos)
            && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
            return s;
    }
    throw std::runtime_error(std::string("字段 ") + key + " 需为有效文本（不超过 256 字节）。");
}

uint8_t ReadType(const Json& item) {
    const auto type = ReadText(item, "type");
    for (uint8_t encoding = 2; encoding <= 4; ++encoding)
        if (type == SignalTypeName(encoding)) return encoding;
    throw std::runtime_error("未知数据类型 " + type + "，支持 I32、U32、F32。");
}
}

bool LoadSignalCatalog(const std::filesystem::path& path, SignalCatalog& destination, std::string& error) {
    std::string context;
    try {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input) throw std::runtime_error("无法打开信号配置文件。");
        const std::streamoff size = input.tellg();
        if (size <= 0 || size > 1024 * 1024) throw std::runtime_error("配置文件为空或超过 1 MiB。");
        std::string bytes(static_cast<size_t>(size), '\0');
        input.seekg(0);
        if (!input.read(bytes.data(), size)) throw std::runtime_error("无法完整读取信号配置文件。");
        const auto json = Json::parse(bytes, [](int depth, Json::parse_event_t, Json&) {
            if (depth > 16) throw std::runtime_error("配置文件嵌套过深。");
            return true;
        });
        if (!json.is_object() || !json.contains("version") || !json["version"].is_number_integer()
            || json["version"] != 1) throw std::runtime_error("仅支持 version 为 1 的信号配置。");

        SignalCatalog catalog;
        catalog.name = ReadText(json, "name");
        const auto& signals = json.at("signals");
        if (!signals.is_array() || signals.empty() || signals.size() > 4096)
            throw std::runtime_error("signals 须包含 1～4096 个信号。");
        std::bitset<65536> ids;
        std::set<uint16_t> slots;
        for (const auto& item : signals) {
            context = "第 " + std::to_string(catalog.signals.size() + 1) + " 个信号";
            const auto id = ReadId(item.at("id"));
            if (ids.test(id)) throw std::runtime_error("信号 ID 重复。");
            ids.set(id);
            ProjectSignal signal{id, ReadText(item, "name"), ReadText(item, "unit", true), ReadType(item)};
            if (const auto slot = item.find("slot"); slot != item.end()) {
                if (!slot->is_number_unsigned() || *slot < 1 || *slot > UINT16_MAX)
                    throw std::runtime_error("目录编号 slot 须为 1～65535 的整数。");
                signal.slot = slot->get<uint16_t>();
                if (!slots.insert(signal.slot).second) throw std::runtime_error("目录编号 slot 重复。");
            }
            catalog.signals.push_back(std::move(signal));
        }
        context.clear();
        if (json.contains("presets")) {
            const auto& presets = json.at("presets");
            if (!presets.is_array() || presets.size() > 64)
                throw std::runtime_error("presets 须为最多包含 64 个预设的数组。");
            std::set<std::string> names;
            for (const auto& item : presets) {
                context = "第 " + std::to_string(catalog.presets.size() + 1) + " 个预设";
                SignalPreset preset;
                preset.name = ReadText(item, "name");
                if (!names.insert(preset.name).second) throw std::runtime_error("预设名称重复。");
                const auto& channels = item.at("signals");
                if (!channels.is_array() || channels.empty() || channels.size() > 16)
                    throw std::runtime_error("每个预设须包含 1～16 个通道。");
                for (const auto& channel : channels) {
                    const auto id = ReadId(channel);
                    if (!ids.test(id)) throw std::runtime_error("预设使用了信号列表中未定义的 ID。");
                    preset.signals.push_back(id);
                }
                catalog.presets.push_back(std::move(preset));
            }
        }
        destination = std::move(catalog);
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = context.empty() ? e.what() : context + "：" + e.what();
        return false;
    }
}
}
