#include "scope_protocol.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace servo_tool::scope {
const std::array<Signal, 13>& Signals() {
    static const std::array<Signal, 13> signals{{
        {0x0001,"A 相电流","A",4}, {0x0002,"B 相电流","A",4}, {0x0003,"C 相电流","A",4},
        {0x0010,"d 电流给定","A",4}, {0x0011,"d 电流反馈","A",4},
        {0x0012,"q 电流给定","A",4}, {0x0013,"q 电流反馈","A",4},
        {0x0020,"母线电压","V",4}, {0x0030,"机械速度反馈","rad/s",4},
        {0x0031,"输入速度指令","rad/s",4}, {0x0040,"方向修正单圈计数","count",3},
        {0x0100,"伺服使能状态","raw",3}, {0x0101,"使能故障位图","raw",3}
    }};
    return signals;
}
const Signal* FindSignal(uint16_t id) { for (const auto& s : Signals()) if (s.id == id) return &s; return nullptr; }
namespace {
uint64_t Le(const std::vector<uint8_t>& b, size_t offset, size_t count) {
    if (offset + count > b.size()) throw std::runtime_error("示波器负载被截断");
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= uint64_t(b[offset+i]) << (8*i);
    return value;
}
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

size_t PointBytes(size_t channels) { return (channels + 3) / 4 + 4 * channels; }

// Called with at least nine bytes. Recognize the shape of V3 responses before
// trusting the length of an incomplete or CRC-damaged frame in a noisy stream.
bool PlausibleResponse(const uint8_t* frame, size_t available, size_t length) {
    if (frame[6] != 0) return frame[6] <= 7 && length == 1;
    if (frame[2] == 0x81) {
        const size_t channels = frame[8];
        return frame[7] == 3 && channels >= 1 && channels <= 16 && length == 29 + 4 * channels;
    }
    if (frame[2] != 0x82) return true;
    // Even the narrowest READ point (5 bytes) limits the count to 97 per frame.
    // Its low byte is present already, so a false prefix seldom delays recovery.
    const size_t count = frame[8];
    if ((frame[7] & ~3) != 0 || count == 0 || (available >= 10 && frame[9] != 0)) return false;
    for (size_t channels = 1; channels <= 16; ++channels)
        if (length == 16 + count * PointBytes(channels)) return true;
    return false;
}
}
uint16_t Crc(const uint8_t* p, size_t size) {
    uint16_t crc = 0xffff;
    while (size--) { crc ^= *p++; for (int bit = 0; bit < 8; ++bit) crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0xa001 : 0)); }
    return crc;
}
std::vector<uint8_t> Request(uint8_t command, uint8_t sequence) {
    std::vector<uint8_t> bytes{0xa5,0x5a,command,sequence,0,0};
    const auto crc = Crc(bytes.data(),bytes.size());
    bytes.push_back(uint8_t(crc)); bytes.push_back(uint8_t(crc >> 8)); return bytes;
}
bool Extract(std::vector<uint8_t>& input, uint8_t command, uint8_t sequence, Frame& result) {
    const uint8_t expectedCommand = command | 0x80;
    size_t i = 0;
    for (; i + 9 <= input.size(); ++i) {
        if (input[i] != 0xa5 || input[i+1] != 0x5a) continue;
        const uint8_t responseCommand = input[i+2];
        if (responseCommand != expectedCommand && responseCommand != 0x81 && responseCommand != 0x82) continue;
        const size_t length = size_t(input[i+4]) | (size_t(input[i+5]) << 8);
        if (length < 1 || length > 504) continue;

        const size_t frameSize = length + 8;
        const uint8_t status = input[i+6];
        const bool validStatus = status <= 7 && (status == 0 || length == 1);
        const size_t available = input.size() - i;
        if (available < frameSize) {
            if (!PlausibleResponse(input.data()+i,available,length)) continue;
            // Raw samples can contain a complete, CRC-valid frame. Keep the whole candidate
            // until its CRC arrives, including delayed responses to earlier transactions.
            break;
        }
        const size_t crcOffset = i + frameSize - 2;
        const uint16_t receivedCrc = uint16_t(input[crcOffset]) | (uint16_t(input[crcOffset+1]) << 8);
        const bool crcValid = Crc(input.data()+i,frameSize-2) == receivedCrc;
        if (crcValid && responseCommand == expectedCommand && input[i+3] == sequence) {
            Require(validStatus,"示波器状态负载不合法");
            result.status = status;
            result.body.assign(input.begin()+i+7,input.begin()+crcOffset);
            input.erase(input.begin(),input.begin()+i+frameSize);
            return true;
        }
        // A damaged block will be retried by the caller. Never acknowledge a payload
        // fragment of that block (or of a stale valid frame) as a separate response.
        if (crcValid || PlausibleResponse(input.data()+i,available,length)) i += frameSize - 1;
    }
    // Keep only a plausible partial frame (at most 511 bytes) or the end of a split header.
    input.erase(input.begin(),input.begin()+i);
    return false;
}
Description DecodeDescription(const std::vector<uint8_t>& b) {
    Require(b.size() >= 28 && b[0] == 3,"不支持的示波器描述版本或长度");
    const size_t n = b[1];
    Require(n >= 1 && n <= 16 && b.size() == 28 + 4*n,"示波器描述通道数/长度错误");
    Description d;
    d.pointBytes = uint16_t(Le(b,2,2)); d.session = Le(b,4,8);
    d.acquisition = uint32_t(Le(b,12,4)); d.configVersion = uint32_t(Le(b,16,4));
    d.tickNs = uint32_t(Le(b,20,4)); d.step = uint32_t(Le(b,24,4));
    Require(d.session != 0 && d.acquisition != 0 && d.configVersion != 0,"示波器描述缺少有效的会话、采集或配置编号");
    Require(d.pointBytes == PointBytes(n) && d.tickNs == 1000000 && d.step >= 1 && d.step <= 255,"示波器点宽或时基错误");
    for (size_t i = 0; i < n; ++i) {
        const auto encoding = b[30+4*i];
        Require(encoding >= 2 && encoding <= 4 && b[31+4*i] == 0,"示波器编码/保留位错误");
        d.channels.push_back({uint16_t(Le(b,28+4*i,2)),encoding});
    }
    return d;
}
Block DecodeBlock(const Description& d, const std::vector<uint8_t>& b) {
    Require(!d.channels.empty() && d.channels.size() <= 16 && d.step > 0 && d.pointBytes == PointBytes(d.channels.size()),"尚无有效描述");
    Require(b.size() >= 15 && (b[0] & ~3) == 0,"波形块头无效");
    const size_t count = size_t(Le(b,1,2));
    Require(count >= 1 && b.size() <= 503 && b.size() == 15 + count*d.pointBytes,"波形点数/长度错误");
    Require(Le(b,3,4) == d.acquisition,"采集编号改变，必须重新开始采集");
    const auto first = Le(b,7,8);
    Require(first <= std::numeric_limits<uint64_t>::max() - (count-1)*d.step,"采样时间溢出");
    Block block; block.last = (b[0] & 2) != 0;
    block.points.reserve(count);
    const size_t quality = (d.channels.size()+3)/4;
    for (size_t p = 0; p < count; ++p) {
        Point point; point.tick = first + p*d.step; point.gap = p == 0 && (b[0] & 1);
        const size_t offset = 15 + p*d.pointBytes;
        for (size_t q = 0; q < quality; ++q) {
            const size_t bits = (d.channels.size()-4*q < 4) ? d.channels.size()-4*q : 4;
            Require((b[offset+q] & ~((1u << bits)-1)) == 0,"质量保留位非零");
        }
        for (size_t c = 0; c < d.channels.size(); ++c) {
            const uint32_t raw = uint32_t(Le(b,offset+quality+4*c,4));
            double value = 0;
            if (d.channels[c].encoding == 4) { float f; std::memcpy(&f,&raw,4); value = f; }
            else if (d.channels[c].encoding == 2) { int32_t v; std::memcpy(&v,&raw,4); value = v; }
            else value = raw;
            const bool valid = (b[offset+c/4] & (1 << (c%4))) && std::isfinite(value);
            point.values[c] = valid ? value : std::numeric_limits<double>::quiet_NaN();
            if (valid) point.valid |= uint16_t(1u << c);
        }
        block.points.push_back(point);
    }
    return block;
}
std::string StatusText(uint8_t status) {
    static const char* names[] = {"成功","不支持命令","负载长度错误","参数错误","忙","未就绪","暂无数据","内部错误"};
    return status < 8 ? names[status] : "未知状态";
}
}
