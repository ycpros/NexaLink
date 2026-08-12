/**
 * @file TxCliClient.cpp
 * @brief tx_cli 协议客户端实现：TCP/UDP 会话子类转发、帧收发与控制消息解码显示。
 *
 * @project NexaLink Server
 */

#include "TxCliClient.h"

#include <atomic>     // std::atomic（打印时间戳起点一次性初始化）
#include <chrono>     // steady_clock（打印时间戳与心跳 RTT 计时）
#include <cstdio>     // std::printf（stdout 行输出）
#include <string_view>
#include <utility>    // std::move / std::swap

#include "protocol/ControlMessages.h"  // 控制消息编解码（注册/心跳/错误报告显示）
#include "protocol/MessageRegistry.h"  // lookupMessageName（消息 ID → 名称显示）
#include "protocol/ProtocolException.h"  // ProtocolException（控制消息解码防御）

namespace nexalink {

namespace {

// 工具启动时刻（steady_clock 起点；进程生命周期内不变，时间戳行前缀用）
std::chrono::steady_clock::time_point kStartTime = std::chrono::steady_clock::now();

// 距启动的毫秒数（打印时间戳与 RTT 计时；稳态时钟，跨平台无依赖）
uint64_t uptimeMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - kStartTime)
            .count());
}

// 客户端类型枚举 → 英文名称（显示用；0-3 与 spec 控制消息表一致，未知值显示 "unknown"）
std::string_view clientTypeName(uint8_t type) {
    switch (type) {
    case static_cast<uint8_t>(ClientType::SimNode): return "SimNode";
    case static_cast<uint8_t>(ClientType::Display): return "Display";
    case static_cast<uint8_t>(ClientType::Sensor): return "Sensor";
    case static_cast<uint8_t>(ClientType::Generic): return "Generic";
    default: return "unknown";
    }
}

// 错误码 → 英文名称（显示用；与 spec 8 个错误码一致）
std::string_view errorCodeName(ErrorCode code) {
    switch (code) {
    case ErrorCode::Ok: return "ok";
    case ErrorCode::VersionMismatch: return "version-mismatch";
    case ErrorCode::InvalidClientId: return "invalid-client-id";
    case ErrorCode::GroupNotFound: return "group-not-found";
    case ErrorCode::ServerFull: return "server-full";
    case ErrorCode::BadMessageFormat: return "bad-message-format";
    case ErrorCode::NotRegistered: return "not-registered";
    case ErrorCode::Internal: return "internal";
    default: return "unknown";
    }
}

// 消息 ID → 十六进制展示串（"0x1001" 形式；收发打印行共用）
std::string formatMsgId(uint16_t msgId) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "0x%04X", msgId);
    return buf;
}

// 载荷字节 → string_view（空载荷传空串；encodeFrame 便捷重载接受 string_view）
std::string_view payloadView(const std::vector<uint8_t>& payload) {
    return payload.empty()
               ? std::string_view()
               : std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size());
}

}  // namespace

// ---- TcpCliSession：TCP 子类（转发到外观）----

TcpCliSession::TcpCliSession(std::weak_ptr<TxCliClient> owner) : m_owner(std::move(owner)) {}

void TcpCliSession::onConnect(const toolkit::SockException& ex) {
    if (auto owner = m_owner.lock()) {
        owner->onTcpConnect(ex);
    }
}

void TcpCliSession::onRecv(const toolkit::Buffer::Ptr& buf) {
    if (auto owner = m_owner.lock()) {
        owner->onTcpRecv(buf);
    }
}

void TcpCliSession::onError(const toolkit::SockException& err) {
    if (auto owner = m_owner.lock()) {
        owner->onTcpError(err);
    }
}

// ---- UdpCliSession：UDP 子类（转发到外观）----

UdpCliSession::UdpCliSession(std::weak_ptr<TxCliClient> owner) : m_owner(std::move(owner)) {}

void UdpCliSession::onRecvFrom(const toolkit::Buffer::Ptr& buf, struct sockaddr*, int) {
    if (auto owner = m_owner.lock()) {
        owner->onUdpRecv(buf);
    }
}

void UdpCliSession::onError(const toolkit::SockException& err) {
    if (auto owner = m_owner.lock()) {
        owner->onUdpError(err);
    }
}

// ---- TxCliClient：外观实现 ----

// 构造：仅保存传输参数与对端展示串（内部会话在 start 创建——构造函数内
// shared_from_this() 不可用，enable_shared_from_this 的 weak 引用对象构造完成后才建立）
TxCliClient::TxCliClient(bool udp, std::string host, uint16_t port)
    : m_udp(udp), m_host(std::move(host)), m_port(port) {
    m_peerInfo = m_host + ":" + std::to_string(m_port) + (m_udp ? " (udp)" : " (tcp)");
}

// 析构：先断开（触发 poller 线程清理在途回调——会话弱引用判活，外观存活期间回调安全），
// 再释放会话对象；ZLToolKit 会话析构销毁 socket 并关闭连接
TxCliClient::~TxCliClient() = default;

// 创建内部会话（start 首次调用；此后恒可用——start 幂等由外部保证不重复调用）。
// 会话构造时绑定默认 poller（EventPollerPool 工作线程），并持外观弱引用判活
void TxCliClient::createSessions() {
    const std::weak_ptr<TxCliClient> self = shared_from_this();
    if (m_udp) {
        m_udpSess = std::make_shared<UdpCliSession>(self);
    } else {
        m_tcpSess = std::make_shared<TcpCliSession>(self);
        m_assembler = std::make_unique<FrameAssembler>(kDefaultMaxPacketSize);
    }
}

void TxCliClient::start() {
    createSessions();
    if (m_udp) {
        // UDP 网卡适配器按对端地址家族选择：ZLToolKit UdpClient 默认 "::"（IPv6 通配绑定），
        // 对 IPv4 目标（127.0.0.1 等）发送会 EAFNOSUPPORT 失败——Socket::send 入队返回成功
        // 但 flushData 才报 "bad address" 丢弃数据（ticket 16 实测）；host 含 ':' 视为 IPv6
        const std::string adapter = (m_host.find(':') != std::string::npos) ? "::" : "0.0.0.0";
        m_udpSess->setNetAdapter(adapter);
        // UDP 无连接确认：startConnect 绑定本地端口并记录对端，随后立即可发
        m_udpSess->startConnect(m_host, m_port);
        printLine("udp client ready to " + m_peerInfo);
        if (m_connectCb) {
            m_connectCb(true, "");
        }
    } else {
        printLine("connecting to " + m_peerInfo + "...");
        m_tcpSess->startConnect(m_host, m_port, 5.0f);
    }
}

bool TxCliClient::sendFrame(const FrameHeader& header, const std::vector<uint8_t>& payload) {
    const std::vector<uint8_t> frame = encodeFrame(header, payloadView(payload));
    return sendBytes(frame);
}

// 注册请求（载荷按 spec 控制消息表：ID/分组 1B 长度前缀 + 类型 1B；seq 内部递增）
bool TxCliClient::sendRegRequest(const std::string& clientId, const std::string& groupName,
                                 uint8_t clientType) {
    RegRequest req;
    req.clientId = clientId;
    req.groupName = groupName;
    req.clientType = clientType;
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = kMsgIdRegRequest;
    header.seq = ++m_seq;
    const bool ok = sendFrame(header, encodeRegRequest(req));
    if (ok) {
        printLine("sent RegRequest: id=" + clientId + " group=" + groupName + " type=" +
                  std::to_string(clientType) + " (" + std::string(clientTypeName(clientType)) +
                  ") seq=" + std::to_string(header.seq));
    }
    return ok;
}

// 心跳（记录发送时刻——应答 RTT 计算与回显对照；单心跳在飞假设成立：
// 周期 3s 远大于网络往返，应答错位仅防御显示 "-"）
bool TxCliClient::sendHeartbeat() {
    Heartbeat hb;
    hb.clientTsMs = uptimeMs();
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = kMsgIdHeartbeat;
    header.seq = ++m_seq;
    const bool ok = sendFrame(header, encodeHeartbeat(hb));
    if (ok) {
        m_lastHbTsMs = hb.clientTsMs;
        printLine("sent Heartbeat seq=" + std::to_string(header.seq));
    }
    return ok;
}

// 业务消息（msgId/载荷；seq 内部递增——与注册/心跳共用一个序列）
bool TxCliClient::sendBusiness(uint16_t msgId, const std::vector<uint8_t>& payload) {
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = msgId;
    header.seq = ++m_seq;
    const bool ok = sendFrame(header, payload);
    if (ok) {
        std::string name;
        if (const auto n = lookupMessageName(msgId)) {
            name = " " + std::string(*n);
        }
        printLine("sent " + formatMsgId(msgId) + name + " seq=" + std::to_string(header.seq) +
                  " len=" + std::to_string(payload.size()) + " hex=" + payloadHex(payload));
    }
    return ok;
}

// 发送原始字节（send-raw/坏帧：原样下发，不校验内容）
bool TxCliClient::sendBytes(const std::vector<uint8_t>& bytes) {
    // 未 start（会话未创建）或连接已关：返回 false
    if (!sessionReady()) {
        return false;
    }
    auto buf = toolkit::BufferRaw::create(bytes.size());
    buf->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (m_udp) {
        return m_udpSess->send(std::move(buf)) > 0;
    }
    return m_tcpSess->send(std::move(buf)) > 0;
}

void TxCliClient::disconnect() {
    // 主动断开（模拟断线）：TCP/UDP 均触发 onError（self shutdown），断开回调通知等待方。
    // 未 start 时无动作（幂等）
    if (!sessionReady()) {
        return;
    }
    printLine("disconnecting...");
    const toolkit::SockException ex(toolkit::Err_shutdown, "self shutdown");
    if (m_udp) {
        m_udpSess->shutdown(ex);
    } else {
        m_tcpSess->shutdown(ex);
    }
}

// TCP 连接结果（poller 线程）：成功即就绪（组帧器已构造），失败打印并回调
void TxCliClient::onTcpConnect(const toolkit::SockException& ex) {
    if (!ex) {
        printLine("connected to " + m_peerInfo);
    } else {
        printLine(std::string("connect failed: ") + ex.what());
    }
    if (m_connectCb) {
        m_connectCb(!ex, ex.what());
    }
}

// TCP 收包（poller 线程）：喂组帧器并逐帧提取（半包/粘包安全）；组帧失败仅打印
//（服务器不会发坏帧，防御性处理）
void TxCliClient::onTcpRecv(const toolkit::Buffer::Ptr& buf) {
    m_assembler->feed(reinterpret_cast<const uint8_t*>(buf->data()), buf->size());
    Frame frame;
    while (m_assembler->extract(frame) == FrameStatus::Ok) {
        handleFrame(frame);
    }
}

// TCP 断开（poller 线程）：打印 + 回调
void TxCliClient::onTcpError(const toolkit::SockException& err) {
    printLine(std::string("disconnected: ") + err.what());
    if (m_disconnectCb) {
        m_disconnectCb(err.what());
    }
}

// UDP 收包（poller 线程）：单 datagram = 一帧，decodeDatagram 解析
void TxCliClient::onUdpRecv(const toolkit::Buffer::Ptr& buf) {
    Frame frame;
    if (decodeDatagram(reinterpret_cast<const uint8_t*>(buf->data()), buf->size(), frame,
                       kDefaultMaxPacketSize) == FrameStatus::Ok) {
        handleFrame(frame);
    } else {
        printLine("warn: dropped malformed datagram (" + std::to_string(buf->size()) + " bytes)");
    }
}

// UDP 断开（poller 线程）：打印 + 回调
void TxCliClient::onUdpError(const toolkit::SockException& err) {
    printLine(std::string("disconnected: ") + err.what());
    if (m_disconnectCb) {
        m_disconnectCb(err.what());
    }
}

// 完整帧统一处理（poller 线程）：按消息 ID 显示（名称 + 十六进制 + 载荷预览），
// 控制消息额外解码显示字段；帧回调通知等待方（注册应答/心跳计数/消息接收）
void TxCliClient::handleFrame(const Frame& frame) {
    const std::string hex = payloadHex(frame.payload);
    std::string name;
    if (const auto n = lookupMessageName(frame.header.msgId)) {
        name = " " + std::string(*n);
    }
    const char* linePrefix = "recv";
    std::string detail;
    switch (frame.header.msgId) {
    case kMsgIdRegResponse: {
        // 注册应答：结果码 + 服务器版本 + 时间戳 + 可选描述（spec 控制消息表 0x0002）
        try {
            const RegResponse resp = decodeRegResponse(frame.payload.data(), frame.payload.size());
            detail = ": code=" + std::to_string(static_cast<int>(resp.errorCode)) + " (" +
                     std::string(errorCodeName(resp.errorCode)) +
                     "), serverVer=" + std::to_string(resp.serverVersion) +
                     ", serverTs=" + std::to_string(resp.serverTsMs);
            if (!resp.description.empty()) {
                detail += ", desc=" + resp.description;
            }
        } catch (const ProtocolException& ex) {
            detail = ": <bad payload: " + std::string(ex.what()) + ">";
        }
        break;
    }
    case kMsgIdHeartbeatAck: {
        // 心跳应答：回显客户端时间戳 + 服务器时间戳 + RTT（本工具发送时刻与稳态时钟同源）
        try {
            const HeartbeatAck ack = decodeHeartbeatAck(frame.payload.data(), frame.payload.size());
            detail = ": echo=" + std::to_string(ack.clientTsMs) +
                     ", serverTs=" + std::to_string(ack.serverTsMs) + ", rtt=";
            if (ack.clientTsMs == m_lastHbTsMs) {
                detail += std::to_string(uptimeMs() - m_lastHbTsMs) + "ms";
            } else {
                detail += "-";  // 应答错位（非本工具最近心跳）：防御显示
            }
        } catch (const ProtocolException& ex) {
            detail = ": <bad payload: " + std::string(ex.what()) + ">";
        }
        break;
    }
    case kMsgIdErrorReport: {
        // 错误报告：错误码 + 可选描述（spec 控制消息表 0x0005）
        try {
            const ErrorReport report = decodeErrorReport(frame.payload.data(), frame.payload.size());
            detail = ": code=" + std::to_string(static_cast<int>(report.errorCode)) + " (" +
                     std::string(errorCodeName(report.errorCode)) + ")";
            if (!report.description.empty()) {
                detail += ", desc=" + report.description;
            }
        } catch (const ProtocolException& ex) {
            detail = ": <bad payload: " + std::string(ex.what()) + ">";
        }
        break;
    }
    default:
        // 业务/未知消息：仅通用字段（载荷 hex 预览已含）
        break;
    }
    printLine(std::string(linePrefix) + " " + formatMsgId(frame.header.msgId) + name +
              " seq=" + std::to_string(frame.header.seq) +
              " len=" + std::to_string(frame.payload.size()) + " hex=" + hex + detail);
    if (m_frameCb) {
        m_frameCb(frame);
    }
}

// 打印一行事件（[+SS.mmm] 前缀 + 正文；stdout 行缓冲由系统保证单次写入原子性）
void TxCliClient::printLine(const std::string& line) {
    const uint64_t ms = uptimeMs();
    std::printf("[+%03llu.%03llu] %s\n", static_cast<unsigned long long>(ms / 1000),
                static_cast<unsigned long long>(ms % 1000), line.c_str());
    std::fflush(stdout);
}

// 载荷十六进制预览（前 64B；超长追加 "..."；空载荷显示 "-"）
std::string TxCliClient::payloadHex(const std::vector<uint8_t>& payload) {
    if (payload.empty()) {
        return "-";
    }
    std::string hex;
    hex.reserve(payload.size() * 2);
    const size_t preview = payload.size() > 64 ? 64 : payload.size();
    for (size_t i = 0; i < preview; ++i) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02X", payload[i]);
        hex += buf;
    }
    if (payload.size() > preview) {
        hex += "...";
    }
    return hex;
}

}  // namespace nexalink
