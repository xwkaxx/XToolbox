#include "session.h"
#include "../SerialTool/communication/serial_port.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <optional>
#include <cstdio>

namespace servo_tool {
namespace {
using Clock = std::chrono::steady_clock;
void Word(std::vector<uint8_t>& b, uint16_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
uint16_t Be(const std::vector<uint8_t>& b, size_t i) { return uint16_t((uint16_t(b[i]) << 8) | b[i+1]); }
void AddCrc(std::vector<uint8_t>& b) { const auto crc = scope::Crc(b.data(),b.size()); b.push_back(uint8_t(crc)); b.push_back(uint8_t(crc >> 8)); }
struct Cancelled {};
uint8_t ExpectedEncoding(const CaptureConfig& config, uint16_t id) {
    if (config.catalog) {
        const auto* signal = config.catalog->Find(id);
        return signal ? signal->encoding : 0;
    }
    // Older direct callers use the original GD32 signal table.
    const auto* signal = scope::FindSignal(id);
    return signal ? signal->encoding : 0;
}
std::string Utf8(const std::wstring& text) {
    if(text.empty())return {};
    const int n=WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    std::string result(size_t(n),'\0');
    if(n)WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),result.data(),n,nullptr,nullptr);
    return result;
}
}
struct Session::Impl {
    mutable std::mutex mutex;
    std::condition_variable wakeup;
    Snapshot published, data;
    std::optional<CaptureConfig> pending;
    std::atomic<bool> disconnect{false}, stop{false};
    std::thread worker;
    SerialPort port;
    uint8_t sequence = 0;
    Clock::time_point lastWire{}, nextRead{}, nextStatus{};
    Clock::time_point lastPublished{};
    bool streamStarted = false;
    void Publish(bool force = false) {
        if (!force && Clock::now()-lastPublished < std::chrono::milliseconds(50)) return;
        std::lock_guard<std::mutex> lock(mutex); published = data; lastPublished = Clock::now();
    }
    void Note(const std::string& text) { data.message = text; data.logs.push_back(text); if (data.logs.size() > 100) data.logs.pop_front(); Publish(true); }
    void CheckCancel() { if (stop || disconnect) throw Cancelled{}; }
    void Send(const std::vector<uint8_t>& bytes) {
        std::this_thread::sleep_until(lastWire + std::chrono::milliseconds(data.connection.FrameGapMs()));
        size_t sent = 0;
        if (!port.Write(bytes.data(),bytes.size(),sent) || sent != bytes.size()) throw std::runtime_error("串口发送失败，事务结果未知");
        lastWire = Clock::now();
    }
    void Receive(std::vector<uint8_t>& bytes) {
        uint8_t buffer[512]; size_t n = 0;
        if (!port.Read(buffer,sizeof(buffer),n)) throw std::runtime_error("串口读取失败");
        if (n) { lastWire = Clock::now(); bytes.insert(bytes.end(),buffer,buffer+n); }
    }
    void DrainInput() {
        const auto end = Clock::now() + std::chrono::milliseconds(data.connection.ResponseTimeoutMs(8,512));
        while (Clock::now() < end) { std::vector<uint8_t> ignored; Receive(ignored); }
    }
    std::vector<uint16_t> Modbus(uint8_t fn, uint16_t address, const std::vector<uint16_t>& values, uint16_t count) {
        std::vector<uint8_t> tx{1,fn}; Word(tx,address);
        Word(tx,fn == 6 ? values.at(0) : count);
        if (fn == 16) { tx.push_back(uint8_t(2*count)); for (auto v : values) Word(tx,v); }
        AddCrc(tx); Send(tx);
        std::vector<uint8_t> rx;
        const size_t responseBytes=fn==3 ? size_t(count)*2+5 : 8;
        const auto end = Clock::now() + std::chrono::milliseconds(data.connection.ResponseTimeoutMs(tx.size(),responseBytes));
        while (Clock::now() < end) {
            Receive(rx);
            for (size_t i = 0; i+5 <= rx.size(); ++i) {
                if (rx[i] != 1 || (rx[i+1] != fn && rx[i+1] != (fn|0x80))) continue;
                const bool exception = (rx[i+1] & 0x80) != 0;
                const size_t length = exception ? 5 : fn == 3 ? size_t(rx[i+2])+5 : 8;
                if (length > 255 || i+length > rx.size()) continue;
                if (scope::Crc(rx.data()+i,length-2) != (uint16_t(rx[i+length-2]) | uint16_t(rx[i+length-1]) << 8)) continue;
                if (exception) throw std::runtime_error("示波器 Modbus 异常码 " + std::to_string(rx[i+2]) + "，请检查固件是否支持 Scope");
                if (fn == 3) {
                    if (rx[i+2] != 2*count) continue;
                    std::vector<uint16_t> words;
                    for (size_t k = 0; k < count; ++k) words.push_back(Be(rx,i+3+2*k));
                    return words;
                }
                if (Be(rx,i+2) == address && Be(rx,i+4) == (fn == 6 ? values[0] : count)) return {};
            }
            if (rx.size() > 1024) rx.erase(rx.begin(),rx.end()-255);
        }
        throw std::runtime_error("Modbus 响应超时；请核对两端波特率和接线，未自动重发写命令，请重连");
    }
    bool Command(uint16_t command) {
        Modbus(6,0x2102,{command},1);
        const auto words = Modbus(3,0x2103,{},2);
        // STOP on a freshly reset board leaves it disabled (0). A stopped record is frozen (3).
        const bool validState = command == 2 ? words[1] == 2 : (words[1] == 0 || words[1] == 3);
        if (command == 1 && words[0] == 3 && validState) return false; // APPLY rejected, device is stopped.
        if (words[0] != 2 || !validState)
            throw std::runtime_error("Scope 命令未确认：结果 " + std::to_string(words[0]) + "，状态 " + std::to_string(words[1]));
        return true;
    }
    uint16_t ReadDiagnostics() {
        const auto words = Modbus(3,0x2104,{},4);
        data.buffered = words[1];  // Includes the block awaiting the next READ sequence.
        data.dropped = (uint32_t(words[2]) << 16) | words[3];
        return words[0];
    }
    scope::Frame Exchange(uint8_t command) {
        // Only READ is safely repeatable. Sequence advances after semantic validation/storage.
        const int attempts = command == 2 ? 3 : 1;
        const auto tx = scope::Request(command,sequence);
        for (int attempt = 0; attempt < attempts; ++attempt) {
            if (attempt) { ++data.retries; Publish(); }
            Send(tx);
            std::vector<uint8_t> rx;
            const auto end = Clock::now() + std::chrono::milliseconds(data.connection.ResponseTimeoutMs(tx.size(),command==2?512:101));
            while (Clock::now() < end) {
                Receive(rx); scope::Frame frame;
                if (scope::Extract(rx,command,sequence,frame)) return frame;
            }
        }
        throw std::runtime_error(command == 2 ? "READ 响应超时或 CRC 错误，原序号重试已用尽" :
            "DESCRIBE 响应超时或 CRC 错误，未取得本轮采集描述");
    }
    void StartCapture(const CaptureConfig& cfg) {
        data.state = State::Starting; Note("正在停止旧记录并配置采集");
        Command(3); streamStarted = false; CheckCancel();
        Modbus(16,0x2100,{uint16_t(cfg.signals.size()),cfg.divider},2); CheckCancel();
        Modbus(16,0x2110,cfg.signals,uint16_t(cfg.signals.size())); CheckCancel();
        if (!Command(1)) {
            data.state = State::Idle;
            Note("设备拒绝采集配置 (BAD_CONFIG)。请核对所选信号是否已在固件中绑定，或改选已支持的信号后重新开始。");
            return;
        }
        CheckCancel();
        Command(2); streamStarted = true;
        // Once START is confirmed, even a pending STOP needs the new description to drain this record.
        sequence = 0;
        const auto frame = Exchange(1);
        if (frame.status) throw std::runtime_error("DESCRIBE：" + scope::StatusText(frame.status));
        auto description = scope::DecodeDescription(frame.body);
        std::string mismatch;
        if (description.channels.size() != cfg.signals.size() || description.step != cfg.divider) {
            mismatch = "设备描述的通道数或采样分频与请求不符";
        } else {
            for (size_t i = 0; i < cfg.signals.size(); ++i) {
                const auto& channel = description.channels[i];
                const auto expected = ExpectedEncoding(cfg, cfg.signals[i]);
                if (channel.signal == cfg.signals[i] && channel.encoding == expected) continue;
                char detail[160];
                std::snprintf(detail, sizeof(detail), "CH%zu 配置为 0x%04X %s，设备返回 0x%04X %s",
                    i + 1, unsigned(cfg.signals[i]), SignalTypeName(expected),
                    unsigned(channel.signal), SignalTypeName(channel.encoding));
                mismatch = detail;
                break;
            }
        }
        if (!mismatch.empty()) {
            Note(mismatch);
            Command(3);
            streamStarted = false;
            data.state = State::Idle;
            Note(mismatch + "。本轮采集已停止，请核对项目配置。");
            return;
        }
        data.catalog = cfg.catalog;
        data.description = std::move(description); data.points.clear();
        data.dataBlocks = 0;
        data.lastBlockPoints = 0;
        data.originTick = 0;
        data.received = data.evicted = data.gaps = data.retries = 0; data.dropped = data.buffered = 0;
        sequence = 1; nextRead = nextStatus = Clock::now();
        data.state = State::Sampling; Note("连续采集中");
    }
    void ReadCapture() {
        const auto frame = Exchange(2);
        if (frame.status == 4) {
            // The device binds its first reader until START. BUSY supplies no new block to acknowledge.
            if (data.state == State::Sampling) {
                Command(3);
                streamStarted = false;
            }
            if (ReadDiagnostics() != 3)
                throw std::runtime_error("READ 遇到读者冲突，设备冻结状态未确认");
            streamStarted = false;
            data.state = State::Idle;
            Note("本轮波形由其他读者占用，采样已停止。本机无法排空，设备剩余 " +
                std::to_string(data.buffered) + " 点。结束其他读取后，点击开始采集可建立新记录。");
            return;
        }
        if (frame.status == 6) {
            ++sequence; // NO_DATA is cached by the firmware too.
            if (data.state == State::Draining) {
                if (ReadDiagnostics() != 3 || data.buffered != 0) throw std::runtime_error("停止排空后状态不一致，请重新连接");
                data.state = State::Idle; Note("采集已停止，最后一包已确认，缓存已排空");
            }
        } else {
            if (frame.status) throw std::runtime_error("READ：" + scope::StatusText(frame.status));
            auto block = scope::DecodeBlock(data.description,frame.body);
            if (!data.received) data.originTick = block.points.front().tick;
            if (!data.points.empty()) {
                const auto previous = data.points.back().tick;
                if (block.points.front().tick <= previous) throw std::runtime_error("设备时间倒退或重复包；请重新开始采集");
                if (block.points.front().tick-previous != data.description.step) block.points.front().gap = true;
            }
            for (const auto& point : block.points) {
                if (point.gap) ++data.gaps;
                data.points.push_back(point); ++data.received;
                if (data.points.size() > 30000) { data.points.pop_front(); ++data.evicted; }
            }
            ++sequence; // Accept only after the complete block has been stored.
            ++data.dataBlocks;
            data.lastBlockPoints = static_cast<uint16_t>(block.points.size());
            // LAST does not consume the final block: continue until next-sequence NO_DATA.
        }
        // After data, Send() already enforces the RS485 turnaround time. On an empty
        // read allow samples to accumulate, bounded by the time needed to fill one packet.
        nextRead = Clock::now();
        if (frame.status == 6 && data.state == State::Sampling) {
            const auto& desc = data.description;
            const auto period = std::chrono::nanoseconds(int64_t(desc.tickNs) * desc.step);
            const auto latencyTarget = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::milliseconds(20));
            const auto limits = ScopeLimitsForPointBytes(desc.pointBytes);
            nextRead += std::min(period * limits.pointsPerRead, std::max(period, latencyTarget));
        }
    }
    void Run(std::string name, ConnectionConfig connection) {
        data = {}; data.connection=connection; data.state = State::Connecting;
        Note("正在连接 "+name+" / "+std::to_string(connection.baudRate)+" bps，清理旧事务并停止旧采样");
        streamStarted = false; sequence = 0;
        try {
            SerialConfig config; config.port_name.assign(name.begin(),name.end());
            config.baud_rate=DWORD(connection.baudRate);
            if (!port.Open(config)) throw std::runtime_error("无法打开串口或应用波特率："+Utf8(port.GetLastErrorMessage()));
            DrainInput(); Command(3);
            data.state = State::Idle; Note("已连接："+std::to_string(connection.baudRate)+" / 8N1 / 站号 1；旧采样已停止");
            while (!disconnect) {
                if (stop.exchange(false)) {
                    Command(3); streamStarted = false;
                    if (!data.description.channels.empty() && (data.state == State::Sampling || data.state == State::Draining)) {
                        data.state = State::Draining; nextRead = Clock::now(); Note("已停止采样，正在排空缓存");
                    } else { data.state = State::Idle; Note("采样已停止"); }
                }
                std::optional<CaptureConfig> cfg;
                { std::lock_guard<std::mutex> lock(mutex); cfg.swap(pending); }
                if (cfg) {
                    try { StartCapture(*cfg); }
                    catch (const Cancelled&) { stop = true; continue; }
                    if (stop || disconnect) continue;
                }
                if (data.state == State::Sampling || data.state == State::Draining) {
                    if (Clock::now() >= nextStatus) {
                        const auto deviceState = ReadDiagnostics();
                        if (deviceState != 2 && deviceState != 3) throw std::runtime_error("设备示波器状态改变，请重新连接");
                        if (deviceState == 3 && data.state == State::Sampling) {
                            streamStarted = false; data.state = State::Draining; nextRead = Clock::now();
                        }
                        nextStatus = Clock::now() + std::chrono::seconds(1);
                    } else if (Clock::now() >= nextRead) ReadCapture();
                }
                Publish();
                std::unique_lock<std::mutex> lock(mutex);
                const auto commandPending = [this] { return disconnect || stop || pending.has_value(); };
                if (data.state == State::Sampling || data.state == State::Draining)
                    wakeup.wait_until(lock, std::min(nextRead, nextStatus), commandPending);
                else
                    wakeup.wait(lock, commandPending);
            }
            Command(3); streamStarted = false;
            data.state = State::Disconnected; Note("已断开；已确认停止采样，主机保留已接收曲线");
        } catch (const std::exception& e) {
            const std::string reason = e.what();
            // An uncertain response must never be assigned to a subsequent transaction.
            // Close and require a fresh connection/STOP/START/DESCRIBE handshake.
            data.state = State::Error;
            Note(reason + std::string(streamStarted ? "；设备采样停止未确认" : "；请重连核对设备状态"));
        }
        port.Close();
        { std::lock_guard<std::mutex> lock(mutex); pending.reset(); }
        Publish(true);
    }
};
Session::Session() : impl(std::make_unique<Impl>()) {}
Session::~Session() { Disconnect(); if (impl->worker.joinable()) impl->worker.join(); }
void Session::Connect(const std::string& port, ConnectionConfig config) {
    const auto state = Get().state;
    if (state != State::Disconnected && state != State::Error) return;
    if (impl->worker.joinable()) impl->worker.join();
    if(port.empty() || !config.IsValid()) {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->published.state=State::Error;
        impl->published.message="串口配置无效：波特率 9600～3000000，响应余量 50～2000 ms，收发间隔 2～100 ms";
        return;
    }
    impl->disconnect = false; impl->stop = false;
    { std::lock_guard<std::mutex> lock(impl->mutex); impl->published.connection=config; impl->published.state = State::Connecting; }
    impl->worker = std::thread([this,port,config] { impl->Run(port,config); });
}
void Session::Disconnect() {
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->disconnect = true;
    impl->wakeup.notify_one();
}
bool Session::Start(CaptureConfig cfg) {
    if (cfg.signals.empty() || cfg.signals.size() > 16 || !cfg.divider) return false;
    for (auto id : cfg.signals) {
        const auto encoding = ExpectedEncoding(cfg, id);
        if (encoding < 2 || encoding > 4) return false;
    }
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->published.state != State::Idle || impl->pending || impl->disconnect || impl->stop) return false;
    impl->pending = std::move(cfg); impl->published.state = State::Starting;
    impl->wakeup.notify_one();
    return true;
}
void Session::Stop() {
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->pending.reset(); impl->stop = true;
    impl->wakeup.notify_one();
}
Snapshot Session::Get() const { std::lock_guard<std::mutex> lock(impl->mutex); return impl->published; }
}
