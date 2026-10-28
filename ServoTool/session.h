#pragma once
#include "scope_protocol.h"
#include <deque>
#include <memory>
#include <string>

namespace servo_tool {
struct CaptureConfig { std::vector<uint16_t> signals{1,2,3,0x20}; uint8_t divider = 10; };
enum class State { Disconnected, Connecting, Idle, Starting, Sampling, Draining, Error };
struct Snapshot {
    State state = State::Disconnected;
    std::string message = "未连接";
    scope::Description description;
    std::deque<scope::Point> points;
    uint64_t received = 0, evicted = 0, gaps = 0, retries = 0;
    uint64_t originTick = 0;
    uint32_t dropped = 0;
    uint16_t buffered = 0;
    std::deque<std::string> logs;
};
// One worker owns the serial handle and all transactions. UI only posts commands.
class Session {
public:
    Session(); ~Session();
    void Connect(const std::string& port);
    void Disconnect();
    bool Start(CaptureConfig config);
    void Stop();
    Snapshot Get() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
