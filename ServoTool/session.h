#pragma once
#include "scope_protocol.h"
#include "signal_catalog.h"
#include "connection_config.h"
#include <deque>
#include <memory>
#include <string>

namespace servo_tool {
struct CaptureConfig {
    std::vector<uint16_t> signals{1,2,3,0x20};
    uint8_t divider = 10;
    std::shared_ptr<const SignalCatalog> catalog;
};
enum class State { Disconnected, Connecting, Idle, Starting, Sampling, Draining, Error };
struct WaveformColumn { std::string name, unit; };
struct Snapshot {
    ConnectionConfig connection;
    State state = State::Disconnected;
    std::string message = "未连接";
    scope::Description description;
    std::deque<scope::Point> points;
    // External tables supply their own labels instead of device signal IDs.
    std::vector<WaveformColumn> fileColumns;
    // Retain the project that described these samples even when the UI switches projects.
    std::shared_ptr<const SignalCatalog> catalog;
    const char* ChannelName(size_t index) const {
        if (!fileColumns.empty()) return fileColumns[index].name.c_str();
        if (catalog) {
            const auto* signal = catalog->Find(description.channels[index].signal);
            return signal ? signal->name.c_str() : "未知信号";
        }
        const auto* signal = scope::FindSignal(description.channels[index].signal);
        return signal ? signal->name : "未知信号";
    }
    const char* ChannelUnit(size_t index) const {
        if (!fileColumns.empty()) return fileColumns[index].unit.c_str();
        if (catalog) {
            const auto* signal = catalog->Find(description.channels[index].signal);
            return signal ? signal->unit.c_str() : "raw";
        }
        const auto* signal = scope::FindSignal(description.channels[index].signal);
        return signal ? signal->unit : "raw";
    }
    uint64_t received = 0, evicted = 0, gaps = 0, retries = 0;
    uint64_t dataBlocks = 0;
    uint16_t lastBlockPoints = 0;
    uint64_t originTick = 0;
    uint32_t dropped = 0;
    uint16_t buffered = 0;
    std::deque<std::string> logs;
};
// One worker owns the serial handle and all transactions. UI only posts commands.
class Session {
public:
    Session(); ~Session();
    void Connect(const std::string& port, ConnectionConfig config = {});
    void Disconnect();
    bool Start(CaptureConfig config);
    void Stop();
    Snapshot Get() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
