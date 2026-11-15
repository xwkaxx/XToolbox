#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace servo_tool {
// Scope's current firmware uses one slave at address 1, 8N1, without flow control.
// Baud selection is local to the host; no firmware baud negotiation is performed.
struct ConnectionConfig {
    int baudRate = 115200;
    int responseMarginMs = 180;
    int turnaroundMs = 2;

    bool IsValid() const {
        return baudRate >= 9600 && baudRate <= 3000000 &&
            responseMarginMs >= 50 && responseMarginMs <= 2000 &&
            turnaroundMs >= 2 && turnaroundMs <= 100;
    }
    int WireTimeMs(size_t bytes) const {
        if (!IsValid()) return 0;
        // 8N1: one start, eight data and one stop bit, rounded up.
        return int((uint64_t(bytes)*10000 + uint64_t(baudRate)-1)/uint64_t(baudRate));
    }
    int FrameGapMs() const {
        if (!IsValid()) return 0;
        // At least 3.5 characters, and retain a 2 ms minimum for shared RS485.
        return std::max(turnaroundMs,(35000+baudRate-1)/baudRate);
    }
    int ResponseTimeoutMs(size_t requestBytes, size_t maxResponseBytes) const {
        if (!IsValid()) return 0;
        return WireTimeMs(requestBytes+maxResponseBytes)+FrameGapMs()+responseMarginMs;
    }
};
constexpr uint32_t ScopeExampleTickNs = 1000000;
constexpr int ScopeSampleBufferBytes = 2048;
constexpr int ScopeReadRequestBytes = 8;
constexpr int ScopeReadResponseOverhead = 24;
constexpr int ScopeMaxResponseBytes = 512;

constexpr int ScopePointBytes(int channels) {
    if (channels < 1 || channels > 16) return 0;
    return (channels + 3) / 4 + 4 * channels;
}

struct ScopeTransferLimits {
    int pointBytes = 0;
    int pointsPerRead = 0;
    int bufferPoints = 0;

    // Each full data block requires one READ. This is wire load before idle time and retries.
    double WireBytesPerSecond(uint32_t stepTicks, uint32_t tickNs) const {
        if (pointsPerRead == 0 || stepTicks == 0 || tickNs == 0) return 0;
        const double bytesPerPoint = pointBytes +
            double(ScopeReadRequestBytes + ScopeReadResponseOverhead) / pointsPerRead;
        return bytesPerPoint * 1e9 / (double(stepTicks) * tickNs);
    }
};

constexpr ScopeTransferLimits ScopeLimitsForPointBytes(int pointBytes) {
    constexpr int sampleBudget = ScopeMaxResponseBytes - ScopeReadResponseOverhead;
    if (pointBytes <= 0 || pointBytes > sampleBudget) return {};
    return {pointBytes, sampleBudget / pointBytes, ScopeSampleBufferBytes / pointBytes};
}

inline double ScopeWireBytesPerSecond(int channels, int divider) {
    if (divider < 1 || divider > 255) return 0;
    return ScopeLimitsForPointBytes(ScopePointBytes(channels)).WireBytesPerSecond(divider, ScopeExampleTickNs);
}
}
