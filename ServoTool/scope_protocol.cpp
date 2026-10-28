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
    for (size_t i = 0; i + 9 <= input.size(); ++i) {
        if (input[i] != 0xa5 || input[i+1] != 0x5a || input[i+2] != (command | 0x80) || input[i+3] != sequence) continue;
        const size_t length = size_t(input[i+4]) | (size_t(input[i+5]) << 8);
        if (length < 1 || length > 504 || i + length + 8 > input.size()) continue;
        if (Crc(input.data()+i,length+6) != (uint16_t(input[i+length+6]) | uint16_t(input[i+length+7]) << 8)) continue;
        result.status = input[i+6];
        result.body.assign(input.begin()+i+7,input.begin()+i+6+length);
        input.erase(input.begin(),input.begin()+i+length+8);
        Require(result.status <= 7 && (result.status == 0 || length == 1),"示波器状态负载不合法");
        return true;
    }
    if (input.size() > 1024) input.erase(input.begin(),input.end()-511);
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
    Require(d.pointBytes == (n+3)/4 + 4*n && d.tickNs == 1000000 && d.step >= 1 && d.step <= 255,"示波器点宽或时基错误");
    for (size_t i = 0; i < n; ++i) {
        const auto encoding = b[30+4*i];
        Require(encoding >= 2 && encoding <= 4 && b[31+4*i] == 0,"示波器编码/保留位错误");
        d.channels.push_back({uint16_t(Le(b,28+4*i,2)),encoding});
    }
    return d;
}
Block DecodeBlock(const Description& d, const std::vector<uint8_t>& b) {
    Require(!d.channels.empty() && d.channels.size() <= 16 && d.step > 0 && d.pointBytes == (d.channels.size()+3)/4+4*d.channels.size(),"尚无有效描述");
    Require(b.size() >= 15 && (b[0] & ~3) == 0,"波形块头无效");
    const size_t count = size_t(Le(b,1,2));
    Require(count >= 1 && b.size() <= 503 && b.size() == 15 + count*d.pointBytes,"波形点数/长度错误");
    Require(Le(b,3,4) == d.acquisition,"采集编号改变，必须重新开始采集");
    const auto first = Le(b,7,8);
    Require(first <= std::numeric_limits<uint64_t>::max() - (count-1)*d.step,"采样时间溢出");
    Block block; block.last = (b[0] & 2) != 0;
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
