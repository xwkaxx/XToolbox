#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include <string>

namespace servo_tool::scope {
struct Signal { uint16_t id; const char* name; const char* unit; uint8_t encoding; };
const std::array<Signal, 13>& Signals();
const Signal* FindSignal(uint16_t id);
uint16_t Crc(const uint8_t* data, size_t size);
std::vector<uint8_t> Request(uint8_t command, uint8_t sequence);
struct Frame { uint8_t status = 0; std::vector<uint8_t> body; };
// Scans bounded input, accepting only complete, CRC-valid matching responses.
bool Extract(std::vector<uint8_t>& input, uint8_t command, uint8_t sequence, Frame& result);
struct Channel { uint16_t signal = 0; uint8_t encoding = 0; };
struct Description {
    uint64_t session = 0;
    uint32_t acquisition = 0, configVersion = 0, tickNs = 0, step = 0;
    uint16_t pointBytes = 0;
    std::vector<Channel> channels;
};
struct Point {
    uint64_t tick = 0;
    uint16_t valid = 0;
    bool gap = false;
    std::array<double, 16> values{};
};
struct Block { bool last = false; std::vector<Point> points; };
Description DecodeDescription(const std::vector<uint8_t>& body);
Block DecodeBlock(const Description& description, const std::vector<uint8_t>& body);
std::string StatusText(uint8_t status);
}
