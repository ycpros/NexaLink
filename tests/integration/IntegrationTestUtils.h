/**
 * @file IntegrationTestUtils.h
 * @brief 集成测试共享辅助：日志收集、事件收集、真实 TCP/UDP 测试客户端与端口探测。
 *
 * 从 SessionLayerIntegrationTest.cpp 提取（ticket 13 路由集成测试复用同一套客户端设施）：
 * 类内定义的成员函数为隐式 inline，多测试文件 include 不违反 ODR；文件级辅助函数
 * 显式 inline。测试类各自挂载日志收集器（级别参数化），断言互不串扰。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>
#include <optional>
#include <sstream>  // std::ostringstream（日志行文本组装）
#include <string>
#include <vector>

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUdpSocket>

#include "Util/logger.h"  // ZLToolKit 日志（TestLogCollector 收集断言）

#include "protocol/ControlMessages.h"  // 控制消息编解码（测试客户端协议辅助）
#include "protocol/FrameCodec.h"       // 帧编解码（测试客户端协议辅助）

using namespace nexalink;

// 便捷编码：控制消息编码产物（vector 载荷）→ 完整线上帧（encodeFrame 的 string_view 重载需转换）
inline std::vector<uint8_t> encodeMsg(const FrameHeader& header, const std::vector<uint8_t>& payload) {
    return encodeFrame(header,
                       std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
}

// ZLToolKit 日志收集：挂到全局 Logger，断言指定级别（默认 WARN）以上的日志行文本。
// 级别参数化：路由集成测试断言 Info/Debug 级日志（命中规则/默认动作行），
// 会话层测试维持 WARN 级（心跳超时警告）。
// 线程安全：AsyncLogWriter 单线程串行调用 write（官方配置），本类仍加锁防御
class TestLogCollector : public toolkit::LogChannel {
public:
    // 构造。name: channel 名（TestMain 清理按名删除）；level: 收集阈值（低于该级别不收集）
    explicit TestLogCollector(const char* name = "TestLogCollector",
                              toolkit::LogLevel level = toolkit::LWarn)
        : toolkit::LogChannel(name, level) {}

    // ZLToolKit 日志输出回调（writer 线程；format 输出到 ostringstream 生成完整行文本）
    void write(const toolkit::Logger& logger, const toolkit::LogContextPtr& ctx) override {
        std::ostringstream ost;
        format(logger, ost, ctx);
        QMutexLocker lock(&m_mutex);
        m_lines.append(QString::fromStdString(ost.str()));
    }

    // 是否出现包含 substr 的日志行（限收集阈值以上的级别——channel 级别已过滤）
    bool hasLine(const QString& substr) const {
        QMutexLocker lock(&m_mutex);
        for (const QString& line : m_lines) {
            if (line.contains(substr)) {
                return true;
            }
        }
        return false;
    }

    // 清空已收集日志（用例开头调用，断言互不串扰）
    void clear() {
        QMutexLocker lock(&m_mutex);
        m_lines.clear();
    }

private:
    mutable QMutex m_mutex;      // 保护 m_lines（writer 线程写入，测试线程读取）
    QStringList m_lines;         // 已收集的日志行（format 完整文本）
};

// 引擎会话事件收集：回调（poller 线程）入队，测试线程查询。
// 线程安全：QMutex 保护；waitFor 轮询等待（QTest::qWait 让步事件循环）
class EventCollector {
public:
    // 引擎事件回调（poller 线程调用）
    void onEvent(const SessionEvent& ev) {
        QMutexLocker lock(&m_mutex);
        m_events.append(ev);
    }

    // 指定类型 + 客户端 ID 的事件是否已出现（clientId 为空 = 不约束）
    bool has(SessionEventType type, const QString& clientId = QString()) const {
        QMutexLocker lock(&m_mutex);
        for (const SessionEvent& ev : m_events) {
            if (ev.type == type &&
                (clientId.isEmpty() || QString::fromStdString(ev.clientId) == clientId)) {
                return true;
            }
        }
        return false;
    }

    // 指定类型事件出现次数（clientId 为空 = 不约束）
    int count(SessionEventType type, const QString& clientId = QString()) const {
        QMutexLocker lock(&m_mutex);
        int n = 0;
        for (const SessionEvent& ev : m_events) {
            if (ev.type == type &&
                (clientId.isEmpty() || QString::fromStdString(ev.clientId) == clientId)) {
                ++n;
            }
        }
        return n;
    }

    // 指定类型 + 会话协议（"TCP"/"UDP"，ticket 18 事件协议字段）的事件是否已出现
    bool hasProtocol(SessionEventType type, const QString& protocol) const {
        QMutexLocker lock(&m_mutex);
        for (const SessionEvent& ev : m_events) {
            if (ev.type == type && QString::fromStdString(ev.protocol) == protocol) {
                return true;
            }
        }
        return false;
    }

    // 指定类型 + 客户端 ID + 客户端类型的事件是否已出现（clientId 为空 = 不约束；
    // clientType = 注册载荷枚举原值，ticket 20 事件 clientType 字段）
    bool hasClientType(SessionEventType type, const QString& clientId, uint8_t clientType) const {
        QMutexLocker lock(&m_mutex);
        for (const SessionEvent& ev : m_events) {
            if (ev.type == type && ev.clientType == clientType &&
                (clientId.isEmpty() || QString::fromStdString(ev.clientId) == clientId)) {
                return true;
            }
        }
        return false;
    }

    // 等待指定类型事件出现（轮询，timeoutMs 上限；失败返回 false）
    bool waitFor(SessionEventType type, const QString& clientId = QString(), int timeoutMs = 8000) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            if (has(type, clientId)) {
                return true;
            }
            QTest::qWait(50);
        }
        return has(type, clientId);
    }

    // 指定客户端 ID 的事件序列（"HeartbeatTimeout" 等形式；断言顺序用。
    // 注：Connected 事件的 clientId 为空（注册前），序列从注册后事件起算，用计数断言补全）
    QString sequenceFor(const QString& clientId) const {
        QMutexLocker lock(&m_mutex);
        QStringList types;
        for (const SessionEvent& ev : m_events) {
            if (QString::fromStdString(ev.clientId) != clientId) {
                continue;
            }
            switch (ev.type) {
            case SessionEventType::Connected: types << "Connected"; break;
            case SessionEventType::Disconnected: types << "Disconnected"; break;
            case SessionEventType::HeartbeatTimeout: types << "HeartbeatTimeout"; break;
            }
        }
        return types.join(",");
    }

    // 首次指定类型事件的断开原因（无则返回空）
    QString firstReason(SessionEventType type) const {
        QMutexLocker lock(&m_mutex);
        for (const SessionEvent& ev : m_events) {
            if (ev.type == type) {
                return QString::fromStdString(ev.reason);
            }
        }
        return QString();
    }

    void clear() {
        QMutexLocker lock(&m_mutex);
        m_events.clear();
    }

private:
    mutable QMutex m_mutex;      // 保护 m_events（poller 线程回调写入，测试线程读取）
    QList<SessionEvent> m_events;  // 已收集的会话事件（按到达顺序）
};

// TCP 测试客户端：真实 socket（QTcpSocket）封装——连接/发帧/收帧（组帧）/注册/心跳/断开检测。
// 收帧按帧界解析（decodeFrame 允许多给数据，粘包安全）；waitFor* 为同步阻塞（内部跑事件循环）
class TcpTestClient {
public:
    // 连接服务器（127.0.0.1:port）
    bool connectTo(quint16 port, int timeoutMs = 5000) {
        m_sock.connectToHost(QHostAddress::LocalHost, port);
        return m_sock.waitForConnected(timeoutMs);
    }

    // 发送一帧（完整线上帧）
    void sendFrame(const std::vector<uint8_t>& frame) {
        m_sock.write(reinterpret_cast<const char*>(frame.data()), static_cast<qint64>(frame.size()));
        m_sock.flush();
    }

    // 接收一帧（组帧：14B 头 + Len + CRC；超时返回 false）
    bool recvFrame(Frame& out, int timeoutMs = 3000) {
        QElapsedTimer t;
        t.start();
        while (true) {
            // 尝试从已收缓冲解析一帧（多给数据由 decodeFrame 忽略）
            FrameStatus st = decodeFrame(m_rx.data(), m_rx.size(), out, kDefaultMaxPacketSize);
            if (st == FrameStatus::Ok) {
                // 消费已解析帧（帧头 14 + Len + CRC 4）
                const size_t consumed = kFrameHeaderSize + out.header.payloadLen + kFrameCrcSize;
                m_rx.erase(m_rx.begin(), m_rx.begin() + static_cast<ptrdiff_t>(consumed));
                return true;
            }
            if (st != FrameStatus::NeedMoreData) {
                return false;  // 测试对端不会发坏帧
            }
            const int remaining = timeoutMs - static_cast<int>(t.elapsed());
            if (remaining <= 0 || !m_sock.waitForReadyRead(remaining)) {
                return false;
            }
            const QByteArray data = m_sock.readAll();
            m_rx.insert(m_rx.end(), data.begin(), data.end());
        }
    }

    // 注册（发注册请求 + 收注册应答；expected 断言结果码；类型缺省仿真节点——既有用例兼容）
    bool registerClient(const std::string& clientId, const std::string& groupName, ErrorCode expected) {
        return registerClient(clientId, groupName, static_cast<uint8_t>(ClientType::SimNode),
                              expected);
    }

    // 注册（重载：显式指定客户端类型——ticket 20 类型列集成测试用；clientType 原值发送，
    // 未知枚举值可测「容忍未知类型」路径）
    bool registerClient(const std::string& clientId, const std::string& groupName,
                        uint8_t clientType, ErrorCode expected) {
        RegRequest req;
        req.clientId = clientId;
        req.groupName = groupName;
        req.clientType = clientType;
        FrameHeader h;
        h.ver = kFrameProtocolVersion;
        h.msgId = kMsgIdRegRequest;
        h.seq = 100;
        sendFrame(encodeMsg(h, encodeRegRequest(req)));
        Frame resp;
        if (!recvFrame(resp)) {
            return false;
        }
        if (resp.header.msgId != kMsgIdRegResponse) {
            return false;
        }
        const RegResponse rr = decodeRegResponse(resp.payload.data(), resp.payload.size());
        return rr.errorCode == expected;
    }

    // 心跳（发心跳 + 收心跳应答；校验回显时间戳）
    bool sendHeartbeat() {
        Heartbeat hb;
        hb.clientTsMs = 123456;
        FrameHeader h;
        h.ver = kFrameProtocolVersion;
        h.msgId = kMsgIdHeartbeat;
        sendFrame(encodeMsg(h, encodeHeartbeat(hb)));
        Frame resp;
        if (!recvFrame(resp, 2000)) {
            return false;
        }
        if (resp.header.msgId != kMsgIdHeartbeatAck) {
            return false;
        }
        const HeartbeatAck ack = decodeHeartbeatAck(resp.payload.data(), resp.payload.size());
        return ack.clientTsMs == hb.clientTsMs;  // 回显校验（spec：心跳应答回显客户端时间戳）
    }

    // 接收错误报告（返回错误码；超时/消息不符返回 nullopt）
    std::optional<ErrorCode> recvErrorReport(int timeoutMs = 3000) {
        Frame resp;
        if (!recvFrame(resp, timeoutMs)) {
            return std::nullopt;
        }
        if (resp.header.msgId != kMsgIdErrorReport) {
            return std::nullopt;
        }
        const ErrorReport er = decodeErrorReport(resp.payload.data(), resp.payload.size());
        return er.errorCode;
    }

    // 主动断开连接（模拟客户端断线；服务器 onError 清理会话并广播 Disconnected 事件）
    void disconnect() {
        m_sock.disconnectFromHost();
    }

    // 等待连接断开（对端关闭；期间丢弃残留数据，如被拒时的错误报告）
    bool waitForDisconnected(int timeoutMs = 8000) {
        QElapsedTimer t;
        t.start();
        while (m_sock.state() == QAbstractSocket::ConnectedState) {
            if (t.elapsed() > timeoutMs) {
                return false;
            }
            if (m_sock.waitForReadyRead(100)) {
                m_sock.readAll();  // 丢弃残留（断开前的错误报告等）
            }
        }
        return m_sock.state() == QAbstractSocket::UnconnectedState;
    }

    // 当前是否仍保持连接（断线检测用）
    bool isConnected() const { return m_sock.state() == QAbstractSocket::ConnectedState; }

private:
    QTcpSocket m_sock;             // 客户端 socket（测试线程独占使用）
    std::vector<uint8_t> m_rx;     // 收缓冲（组帧用；decodeFrame 整窗解析）
};

// UDP 测试客户端：真实 socket（QUdpSocket）封装——单 datagram = 一帧的收发/注册/心跳。
// 服务器回收会话后同 peer 再发数据会创建新会话（框架行为），断言以事件为准
class UdpTestClient {
public:
    // 绑定本地端口并指向服务器
    bool bindAndTarget(quint16 serverPort) {
        m_serverPort = serverPort;
        return m_sock.bind(QHostAddress::LocalHost, 0);
    }

    // 发送一帧（完整线上帧，单 datagram = 一帧）
    void sendFrame(const std::vector<uint8_t>& frame) {
        m_sock.writeDatagram(reinterpret_cast<const char*>(frame.data()),
                             static_cast<qint64>(frame.size()), QHostAddress::LocalHost, m_serverPort);
    }

    // 接收一帧（单 datagram = 一帧；超时返回 false）
    bool recvFrame(Frame& out, int timeoutMs = 3000) {
        if (!m_sock.waitForReadyRead(timeoutMs)) {
            return false;
        }
        QByteArray data;
        data.resize(static_cast<int>(m_sock.pendingDatagramSize()));
        m_sock.readDatagram(data.data(), data.size());
        return decodeDatagram(reinterpret_cast<const uint8_t*>(data.constData()),
                              static_cast<size_t>(data.size()), out, kDefaultMaxPacketSize) == FrameStatus::Ok;
    }

    // 注册（发注册请求 + 收注册应答；expected 断言结果码；类型缺省通用——既有用例兼容）
    bool registerClient(const std::string& clientId, const std::string& groupName, ErrorCode expected) {
        return registerClient(clientId, groupName, static_cast<uint8_t>(ClientType::Generic),
                              expected);
    }

    // 注册（重载：显式指定客户端类型——ticket 20 类型列集成测试用；clientType 原值发送）
    bool registerClient(const std::string& clientId, const std::string& groupName,
                        uint8_t clientType, ErrorCode expected) {
        RegRequest req;
        req.clientId = clientId;
        req.groupName = groupName;
        req.clientType = clientType;
        FrameHeader h;
        h.ver = kFrameProtocolVersion;
        h.msgId = kMsgIdRegRequest;
        sendFrame(encodeMsg(h, encodeRegRequest(req)));
        Frame resp;
        if (!recvFrame(resp)) {
            return false;
        }
        if (resp.header.msgId != kMsgIdRegResponse) {
            return false;
        }
        const RegResponse rr = decodeRegResponse(resp.payload.data(), resp.payload.size());
        return rr.errorCode == expected;
    }

    // 心跳（发心跳 + 收心跳应答）
    bool sendHeartbeat() {
        Heartbeat hb;
        hb.clientTsMs = 654321;
        FrameHeader h;
        h.ver = kFrameProtocolVersion;
        h.msgId = kMsgIdHeartbeat;
        sendFrame(encodeMsg(h, encodeHeartbeat(hb)));
        Frame resp;
        if (!recvFrame(resp, 2000)) {
            return false;
        }
        return resp.header.msgId == kMsgIdHeartbeatAck;
    }

private:
    QUdpSocket m_sock;             // 客户端 socket（测试线程独占使用）
    quint16 m_serverPort = 0;      // 服务器 UDP 端口（发送目标）
};

// 发送业务消息帧（路由投递用；seq 固定便于断言回显；定义在 TcpTestClient 之后）
inline void sendBusinessFrame(TcpTestClient& client, uint16_t msgId, uint32_t seq,
                              std::string_view payload) {
    FrameHeader h;
    h.ver = kFrameProtocolVersion;
    h.msgId = msgId;
    h.seq = seq;
    client.sendFrame(encodeFrame(h, payload));
}

// 找空闲 TCP 端口（bind 端口 0 探测后释放；测试进程内竞态窗口极小）
inline quint16 freeTcpPort() {
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

// 找空闲 UDP 端口（bind 端口 0 探测后释放）
inline quint16 freeUdpPort() {
    QUdpSocket probe;
    if (!probe.bind(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.localPort();
    probe.close();
    return port;
}
