#include "session.h"
#include "../SerialTool/communication/serial_port.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <optional>

namespace servo_tool {
namespace {
using Clock = std::chrono::steady_clock;
void Word(std::vector<uint8_t>& b, uint16_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
uint16_t Be(const std::vector<uint8_t>& b, size_t i) { return uint16_t((uint16_t(b[i]) << 8) | b[i+1]); }
void AddCrc(std::vector<uint8_t>& b) { const auto crc = scope::Crc(b.data(),b.size()); b.push_back(uint8_t(crc)); b.push_back(uint8_t(crc >> 8)); }
struct Cancelled {};
}
struct Session::Impl {
    mutable std::mutex mutex;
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
        std::this_thread::sleep_until(lastWire + std::chrono::milliseconds(2));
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
        const auto end = Clock::now() + std::chrono::milliseconds(180);
        while (Clock::now() < end) { std::vector<uint8_t> ignored; Receive(ignored); }
    }
    std::vector<uint16_t> Modbus(uint8_t fn, uint16_t address, const std::vector<uint16_t>& values, uint16_t count) {
        std::vector<uint8_t> tx{1,fn}; Word(tx,address);
        Word(tx,fn == 6 ? values.at(0) : count);
        if (fn == 16) { tx.push_back(uint8_t(2*count)); for (auto v : values) Word(tx,v); }
        AddCrc(tx); Send(tx);
        std::vector<uint8_t> rx;
        const auto end = Clock::now() + std::chrono::milliseconds(180);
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
        throw std::runtime_error("Modbus 响应超时；未自动重发写命令，请重连");
    }
    void Command(uint16_t command, uint16_t expectedState) {
        Modbus(6,0x2102,{command},1);
        const auto words = Modbus(3,0x2103,{},2);
        if (words[0] != 2 || (expectedState != 0xffff && words[1] != expectedState))
            throw std::runtime_error("Scope 命令未确认：结果 " + std::to_string(words[0]) + "，状态 " + std::to_string(words[1]));
    }
    scope::Frame Exchange(uint8_t command) {
        // Only READ is safely repeatable. Sequence advances after semantic validation/storage.
        const int attempts = command == 2 ? 3 : 1;
        const auto tx = scope::Request(command,sequence);
        for (int attempt = 0; attempt < attempts; ++attempt) {
            if (attempt) { ++data.retries; Publish(); }
            Send(tx);
            std::vector<uint8_t> rx;
            const auto end = Clock::now() + std::chrono::milliseconds(180);
            while (Clock::now() < end) {
                Receive(rx); scope::Frame frame;
                if (scope::Extract(rx,command,sequence,frame)) return frame;
            }
        }
        throw std::runtime_error("示波器响应超时或 CRC 错误；READ 已使用原序号重试，连接已中止");
    }
    void StartCapture(const CaptureConfig& cfg) {
        data.state = State::Starting; Note("正在停止旧记录并配置采集");
        Command(3,0xffff); streamStarted = false; CheckCancel();
        Modbus(16,0x2100,{uint16_t(cfg.signals.size()),cfg.divider},2); CheckCancel();
        Modbus(16,0x2110,cfg.signals,uint16_t(cfg.signals.size())); CheckCancel();
        Command(1,0xffff); CheckCancel();
        Command(2,2); streamStarted = true; CheckCancel();
        sequence = 0;
        const auto frame = Exchange(1);
        if (frame.status) throw std::runtime_error("DESCRIBE：" + scope::StatusText(frame.status));
        auto description = scope::DecodeDescription(frame.body);
        if (description.channels.size() != cfg.signals.size() || description.step != cfg.divider)
            throw std::runtime_error("设备描述与本次请求配置不符");
        for (size_t i = 0; i < cfg.signals.size(); ++i)
            if (description.channels[i].signal != cfg.signals[i] || description.channels[i].encoding != scope::FindSignal(cfg.signals[i])->encoding)
                throw std::runtime_error("设备描述与请求信号/编码不符");
        data.description = std::move(description); data.points.clear();
        data.received = data.evicted = data.gaps = data.retries = 0; data.dropped = data.buffered = 0;
        sequence = 1; nextRead = nextStatus = Clock::now();
        data.state = State::Sampling; Note("连续采集中");
    }
    void ReadCapture() {
        const auto frame = Exchange(2);
        if (frame.status == 6) {
            ++sequence; // NO_DATA is cached by the firmware too.
            if (data.state == State::Draining) {
                const auto diagnostic = Modbus(3,0x2104,{},4);
                data.buffered = diagnostic[1]; data.dropped = (uint32_t(diagnostic[2]) << 16) | diagnostic[3];
                if (diagnostic[0] != 3 || data.buffered != 0) throw std::runtime_error("停止排空后状态不一致，请重新连接");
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
            // LAST does not consume the final block: continue until next-sequence NO_DATA.
        }
        nextRead = Clock::now() + std::chrono::milliseconds(frame.status == 6 ? 20 : 2);
    }
    void Run(std::string name) {
        data = {}; data.state = State::Connecting; Note("正在连接，清理旧事务并停止旧采样");
        streamStarted = false; sequence = 0;
        try {
            SerialConfig config; config.port_name.assign(name.begin(),name.end());
            if (!port.Open(config)) throw std::runtime_error("无法打开串口，请检查端口是否被占用");
            DrainInput(); Command(3,0xffff);
            data.state = State::Idle; Note("已连接：115200 / 8N1 / 站号 1；旧采样已停止");
            while (!disconnect) {
                if (stop.exchange(false)) {
                    Command(3,0xffff); streamStarted = false;
                    if (!data.description.channels.empty() && (data.state == State::Sampling || data.state == State::Draining)) {
                        data.state = State::Draining; Note("已停止采样，正在排空缓存");
                    } else { data.state = State::Idle; Note("采样已停止"); }
                }
                std::optional<CaptureConfig> cfg;
                { std::lock_guard<std::mutex> lock(mutex); cfg.swap(pending); }
                if (cfg) {
                    try { StartCapture(*cfg); }
                    catch (const Cancelled&) { stop = true; continue; }
                }
                if (data.state == State::Sampling || data.state == State::Draining) {
                    if (Clock::now() >= nextStatus) {
                        const auto words = Modbus(3,0x2104,{},4);
                        data.buffered = words[1]; data.dropped = (uint32_t(words[2]) << 16) | words[3];
                        if (words[0] != 2 && words[0] != 3) throw std::runtime_error("设备示波器状态改变，请重新连接");
                        if (words[0] == 3 && data.state == State::Sampling) { streamStarted = false; data.state = State::Draining; }
                        nextStatus = Clock::now() + std::chrono::seconds(1);
                    } else if (Clock::now() >= nextRead) ReadCapture();
                }
                Publish(); std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            Command(3,0xffff); streamStarted = false;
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
void Session::Connect(const std::string& port) {
    const auto state = Get().state;
    if (state != State::Disconnected && state != State::Error) return;
    if (impl->worker.joinable()) impl->worker.join();
    impl->disconnect = false; impl->stop = false;
    { std::lock_guard<std::mutex> lock(impl->mutex); impl->published.state = State::Connecting; }
    impl->worker = std::thread([this,port] { impl->Run(port); });
}
void Session::Disconnect() { impl->disconnect = true; }
bool Session::Start(CaptureConfig cfg) {
    if (cfg.signals.empty() || cfg.signals.size() > 16 || !cfg.divider) return false;
    for (auto id : cfg.signals) if (!scope::FindSignal(id)) return false;
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->published.state != State::Idle || impl->pending || impl->disconnect || impl->stop) return false;
    impl->pending = std::move(cfg); impl->published.state = State::Starting; return true;
}
void Session::Stop() {
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->pending.reset(); impl->stop = true;
}
Snapshot Session::Get() const { std::lock_guard<std::mutex> lock(impl->mutex); return impl->published; }
}
