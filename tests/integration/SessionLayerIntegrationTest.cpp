/**
 * @file SessionLayerIntegrationTest.cpp
 * @brief 会话层集成测试实现：真实 TCP/UDP 客户端全流程（ticket 12 验收 12 项）。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop/事件订阅/kickClient），
 * 用真实 socket 连接引擎，断言网络行为与引擎事件输出。
 *
 * @project NexaLink Server
 */

#include "SessionLayerIntegrationTest.h"

#include <memory>
#include <sstream>  // std::ostringstream（日志行文本组装）
#include <string>
#include <vector>

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUdpSocket>

#include "Util/logger.h"  // ZLToolKit 日志（TestLogCollector 收集断言）

#include "protocol/ControlMessages.h"  // 控制消息编解码（测试客户端协议辅助）
#include "protocol/FrameCodec.h"       // 帧编解码（测试客户端协议辅助）

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 便捷编码：控制消息编码产物（vector 载荷）→ 完整线上帧（encodeFrame 的 string_view 重载需转换）
static std::vector<uint8_t> encodeMsg(const FrameHeader& header, const std::vector<uint8_t>& payload) {
    return encodeFrame(header,
                       std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
}

// ZLToolKit 日志收集：挂到全局 Logger，断言 WARN（如「heartbeat delay」）文本。
// 线程安全：AsyncLogWriter 单线程串行调用 write（官方配置），本类仍加锁防御
class TestLogCollector : public toolkit::LogChannel {
public:
    TestLogCollector() : toolkit::LogChannel("TestLogCollector", toolkit::LWarn) {}

    // ZLToolKit 日志输出回调（writer 线程；format 输出到 ostringstream 生成完整行文本）
    void write(const toolkit::Logger& logger, const toolkit::LogContextPtr& ctx) override {
        std::ostringstream ost;
        format(logger, ost, ctx);
        QMutexLocker lock(&m_mutex);
        m_lines.append(QString::fromStdString(ost.str()));
    }

    // 是否出现包含 substr 的日志行（限 WARN/ERROR 级别——channel 级别已过滤）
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

    // 注册（发注册请求 + 收注册应答；expected 断言结果码）
    bool registerClient(const std::string& clientId, const std::string& groupName, ErrorCode expected) {
        RegRequest req;
        req.clientId = clientId;
        req.groupName = groupName;
        req.clientType = static_cast<uint8_t>(ClientType::SimNode);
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

    // 注册（发注册请求 + 收注册应答）
    bool registerClient(const std::string& clientId, const std::string& groupName, ErrorCode expected) {
        RegRequest req;
        req.clientId = clientId;
        req.groupName = groupName;
        req.clientType = static_cast<uint8_t>(ClientType::Generic);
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

// 找空闲 TCP 端口（bind 端口 0 探测后释放；测试进程内竞态窗口极小）
static quint16 freeTcpPort() {
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

// 找空闲 UDP 端口（bind 端口 0 探测后释放）
static quint16 freeUdpPort() {
    QUdpSocket probe;
    if (!probe.bind(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.localPort();
    probe.close();
    return port;
}

// ---- 测试类实现 ----

// 挂载全局日志收集（ZLToolKit Logger 单例；ConsoleChannel 便于 ctest 输出观察）。
// 必须设置 AsyncLogWriter：无 writer 时 Logger 同步写 channels 且无锁，多 poller 线程并发
// 打日志会竞争共享状态导致崩溃（官方测试先例同此：tests/test_tcpEchoServer.cpp）；
// 日志通道配置（server.json log 段）归 ticket 15 配置层
void SessionLayerIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    m_log = std::make_shared<TestLogCollector>();
    toolkit::Logger::Instance().add(m_log);
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 事件收集器 + 引擎实例
void SessionLayerIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-test-"));
    QVERIFY(m_tempDir->isValid());
    m_tcpPort = freeTcpPort();
    m_udpPort = freeUdpPort();
    QVERIFY(m_tcpPort > 0 && m_udpPort > 0);
    m_events = std::make_shared<EventCollector>();
    m_engine = std::make_unique<Engine>();
    m_engine->addSessionEventCallback(
        [this](const SessionEvent& ev) { m_events->onEvent(ev); });
    if (m_log) {
        m_log->clear();  // 防御：initTestCase 未挂载日志收集器时跳过（正常流程恒非空）
    }
}

// 每用例清理：引擎停止（幂等）+ 临时目录销毁
void SessionLayerIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置（加速版心跳：周期 1s / 阈值 4s；验收的 3s/10s 语义由参数化体现，
// 其余字段与默认 server.json 一致）
QJsonObject SessionLayerIntegrationTest::defaultServerConfig() const {
    QJsonObject cfg;
    cfg["listenAddr"] = QStringLiteral("127.0.0.1");
    cfg["tcpPort"] = m_tcpPort;
    cfg["udpPort"] = m_udpPort;
    cfg["workerThreads"] = 0;
    cfg["maxConnections"] = 64;
    cfg["heartbeatIntervalSec"] = 1;
    cfg["heartbeatTimeoutSec"] = 4;
    cfg["maxPacketBytes"] = 8388608;
    cfg["crcFailureKick"] = false;
    cfg["parseFailureKickThreshold"] = 10;
    return cfg;
}

// 写 routes.json（固定组列表，与默认示例一致）
void SessionLayerIntegrationTest::writeRoutesConfig() const {
    QFile file(configDirPath() + QStringLiteral("/routes.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"groups\": [\"SIM\", \"RADAR\", \"DISPLAY\"], \"defaultAction\": \"drop\", \"rules\": []}");
}

// 写 server.json 并启动引擎；返回 start 结果
bool SessionLayerIntegrationTest::startEngine(const QJsonObject& serverConfig) {
    QFile file(configDirPath() + QStringLiteral("/server.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(serverConfig).toJson(QJsonDocument::Indented));
    file.close();
    writeRoutesConfig();
    return m_engine->start(configDirPath().toStdString());
}

QString SessionLayerIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// ---- 验收 1：TCP 注册全流程 ----

void SessionLayerIntegrationTest::tcpRegisterReceivesAck() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    // 注册成功：注册应答错误码 0（spec：注册应答携带结果码 + 服务器版本 + 时间戳）
    QVERIFY(client.registerClient("TCP-01", "SIM", ErrorCode::Ok));
    // 会话事件：连接建立（Connected，clientId 尚空；spec 会话事件三态，注册成功无独立事件）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Connected) == 1, 5000);
    QCOMPARE(m_events->count(SessionEventType::Disconnected), 0);
    // 注册后心跳正常（业务资格已获得）
    QVERIFY(client.sendHeartbeat());
}

// ---- 验收 2：UDP 注册与收发 ----

void SessionLayerIntegrationTest::udpRegisterReceivesAck() {
    QVERIFY(startEngine(defaultServerConfig()));
    UdpTestClient client;
    QVERIFY(client.bindAndTarget(m_udpPort));
    QVERIFY(client.registerClient("UDP-01", "SIM", ErrorCode::Ok));
    // 心跳应答（UDP 双向收发）
    QVERIFY(client.sendHeartbeat());
    // 会话事件：首包创建会话（Connected；注册成功无独立事件，spec 三态）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Connected) == 1, 5000);
}

// ---- 验收 3：心跳存活与超时 ----

// 心跳周期（测试配置 1s）内正常存活：持续心跳获得应答，无超时事件
void SessionLayerIntegrationTest::heartbeatAliveWhilePulsing() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("HB-ALIVE", "SIM", ErrorCode::Ok));
    // 维持 3 个心跳周期（测试配置周期 1s；验收「3s 周期内心跳正常存活」的参数化体现）
    for (int i = 0; i < 3; ++i) {
        QVERIFY(client.sendHeartbeat());
        QTest::qWait(900);
    }
    // 存活：连接未断、无心跳超时事件
    QVERIFY(client.isConnected());
    QVERIFY(!m_events->has(SessionEventType::HeartbeatTimeout));
}

// 停止心跳：先 WARN（限频）再达阈值断开，会话事件序列正确
void SessionLayerIntegrationTest::heartbeatTimeoutWarnsThenKicks() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("HB-TIMEOUT", "SIM", ErrorCode::Ok));
    QVERIFY(client.sendHeartbeat());
    // 停止心跳：不做任何发送，等服务器滚动检测断开（阈值 4s + 2s 扫描粒度）
    m_log->clear();
    QVERIFY(client.waitForDisconnected(10000));
    // 事件序列：Connected → HeartbeatTimeout（心跳超时断开单独分类；Connected 的 clientId
    // 为空按会话计数断言，断开事件携带已注册的 clientId——合并即为完整顺序）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->has(SessionEventType::HeartbeatTimeout, "HB-TIMEOUT"), 5000);
    QCOMPARE(m_events->sequenceFor("HB-TIMEOUT"), QStringLiteral("HeartbeatTimeout"));
    QCOMPARE(m_events->count(SessionEventType::Connected), 1);
    // 先 WARN 再断开：日志含限频警告（spec：「heartbeat delay Nms」）
    QVERIFY(m_log->hasLine(QStringLiteral("heartbeat delay")));
}

// ---- 验收 4：UDP 会话心跳超时被服务器主动回收 ----

void SessionLayerIntegrationTest::udpHeartbeatTimeoutReclaimed() {
    QVERIFY(startEngine(defaultServerConfig()));
    UdpTestClient client;
    QVERIFY(client.bindAndTarget(m_udpPort));
    QVERIFY(client.registerClient("UDP-TIMEOUT", "SIM", ErrorCode::Ok));
    QVERIFY(client.sendHeartbeat());
    // 停止心跳：服务器 onManager 扫描回收（UDP 会话不自动超时，回收靠服务器主动断开）
    QVERIFY(m_events->waitFor(SessionEventType::HeartbeatTimeout, "UDP-TIMEOUT", 10000));
    // 回收后同 peer 再发数据 → 创建新会话（旧会话已回收的证据：Connected 事件第二次出现）。
    // 注意：UDP 会话 onErr 后 enable=false 暂停投递 + 3s 延迟删除（kUdpDelayCloseMS 抗抖），
    // 该窗口内数据被丢弃——须等延迟删除完成再发（ZLToolKit 框架语义，research 9 节）
    QTest::qWait(3200);
    QVERIFY(client.sendHeartbeat());  // 新会话（未注册）对心跳仍应答（控制消息放行）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Connected) == 2, 5000);
}

// ---- 验收 5：未注册会话业务消息被拒（错误码 6），不断开 ----

void SessionLayerIntegrationTest::unregisteredBusinessRejected() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    // 未注册直接发业务消息（内置示例 PositionUpdate 0x1001）
    FrameHeader h;
    h.ver = kFrameProtocolVersion;
    h.msgId = kMsgIdPositionUpdate;
    client.sendFrame(encodeFrame(h, std::string_view("hello")));
    // 被拒：收到错误报告错误码 6（spec：未注册拒绝回错误码 6）
    const auto code = client.recvErrorReport();
    QVERIFY(code.has_value());
    QCOMPARE(static_cast<int>(*code), static_cast<int>(ErrorCode::NotRegistered));
    // 不断开：会话仍可注册并成功（错误码 6 拒绝不逐帧断开）
    QVERIFY(client.isConnected());
    QVERIFY(client.registerClient("UNREG-01", "SIM", ErrorCode::Ok));
    // 无断开事件
    QVERIFY(!m_events->has(SessionEventType::Disconnected));
}

// ---- 验收 6：同 ID 重复注册顶替旧会话 ----

void SessionLayerIntegrationTest::duplicateRegistrationKicksOld() {
    QVERIFY(startEngine(defaultServerConfig()));
    // 旧会话先注册
    TcpTestClient oldClient;
    QVERIFY(oldClient.connectTo(m_tcpPort));
    QVERIFY(oldClient.registerClient("DUP-01", "SIM", ErrorCode::Ok));
    // 新会话同 ID 再注册：新成功、旧被顶替（单 ID 单会话，后到者胜）
    TcpTestClient newClient;
    QVERIFY(newClient.connectTo(m_tcpPort));
    QVERIFY(newClient.registerClient("DUP-01", "SIM", ErrorCode::Ok));
    // 旧 TCP 连接被断开（spec：踢旧会话用 shutdown）
    QVERIFY(oldClient.waitForDisconnected(5000));
    QVERIFY(!oldClient.isConnected());
    // 新会话身份有效：心跳正常
    QVERIFY(newClient.sendHeartbeat());
    // 断开事件原因含顶替语义
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Disconnected) >= 1, 5000);
    QVERIFY(m_events->firstReason(SessionEventType::Disconnected).contains(QStringLiteral("duplicate")));
}

// ---- 验收 7：最大连接数超限拒绝（错误码 4），存量不受影响 ----

void SessionLayerIntegrationTest::maxConnectionsRejected() {
    QJsonObject cfg = defaultServerConfig();
    cfg["maxConnections"] = 2;
    QVERIFY(startEngine(cfg));
    // 两个存量会话注册成功（连接 + 注册）
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("MAX-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientB.registerClient("MAX-B", "SIM", ErrorCode::Ok));
    // 第 3 个连接：被拒（错误码 4 错误报告）+ 断开
    TcpTestClient clientC;
    QVERIFY(clientC.connectTo(m_tcpPort));
    const auto code = clientC.recvErrorReport();
    QVERIFY(code.has_value());
    QCOMPARE(static_cast<int>(*code), static_cast<int>(ErrorCode::ServerFull));
    QVERIFY(clientC.waitForDisconnected(5000));
    // 存量会话不受影响：心跳仍正常
    QVERIFY(clientA.sendHeartbeat());
    QVERIFY(clientB.sendHeartbeat());
    // 被拒连接不产生会话事件（拒绝不算会话建立）
    QCOMPARE(m_events->count(SessionEventType::Connected), 2);
}

// ---- 验收 8：连续 N 次解析失败升级断开；成功一帧清零 ----

void SessionLayerIntegrationTest::parseFailureThresholdKicks() {
    QJsonObject cfg = defaultServerConfig();
    cfg["parseFailureKickThreshold"] = 3;
    QVERIFY(startEngine(cfg));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("PARSE-01", "SIM", ErrorCode::Ok));
    // 坏帧 = 单字节非 Magic 数据（组帧器按字节计 1 次魔数失败；精确控制失败次数）
    const std::vector<uint8_t> badFrame{0x00};
    // 清零验证：2 次失败 + 1 次成功（心跳）+ 2 次失败 + 1 次成功 → 未达阈值，仍存活
    client.sendFrame(badFrame);
    client.sendFrame(badFrame);
    QVERIFY(client.sendHeartbeat());  // 成功一帧清零（spec：连续失败成功清零）
    client.sendFrame(badFrame);
    client.sendFrame(badFrame);
    QVERIFY(client.sendHeartbeat());
    QVERIFY(client.isConnected());
    // 连续 3 次失败达阈值 → 升级断开
    client.sendFrame(badFrame);
    client.sendFrame(badFrame);
    client.sendFrame(badFrame);
    QVERIFY(client.waitForDisconnected(5000));
    // 断开事件原因含解析失败语义
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Disconnected) >= 1, 5000);
    QVERIFY(m_events->firstReason(SessionEventType::Disconnected).contains(QStringLiteral("parse")));
}

// ---- 验收 9：CRC 失败断开开关 ----

void SessionLayerIntegrationTest::crcFailureKickSwitch() {
    // 开关默认关：CRC 失败不计入升级计数（无线/干扰环境偶发 CRC 错误不断连）
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("CRC-OFF", "SIM", ErrorCode::Ok));
    // CRC 坏帧：合法帧改尾部 CRC（1 帧 = 1 次 CrcError）
    FrameHeader h;
    h.ver = kFrameProtocolVersion;
    h.msgId = kMsgIdPositionUpdate;
    std::vector<uint8_t> badCrc = encodeFrame(h, std::string_view("x"));
    badCrc.back() ^= 0xFF;  // 翻转 CRC 末字节（校验必败）
    for (int i = 0; i < 15; ++i) {
        client.sendFrame(badCrc);
    }
    // 存活：心跳仍应答、连接未断（远超默认阈值 10 次 CRC 失败仍不断开）
    QVERIFY(client.sendHeartbeat());
    QVERIFY(client.isConnected());
    QVERIFY(!m_events->has(SessionEventType::Disconnected));

    // 开关开：CRC 失败计入升级计数，阈值次断开（stop 后可再次 start，重启生效）
    QJsonObject cfgOn = defaultServerConfig();
    cfgOn["crcFailureKick"] = true;
    cfgOn["parseFailureKickThreshold"] = 3;
    m_engine->stop();
    QVERIFY(startEngine(cfgOn));
    TcpTestClient client2;
    QVERIFY(client2.connectTo(m_tcpPort));
    QVERIFY(client2.registerClient("CRC-ON", "SIM", ErrorCode::Ok));
    for (int i = 0; i < 3; ++i) {
        client2.sendFrame(badCrc);
    }
    QVERIFY(client2.waitForDisconnected(5000));
}

// ---- 验收 10：跨线程命令（断开会话）经事件循环投递后生效 ----

void SessionLayerIntegrationTest::kickClientAcrossThreads() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("KICK-01", "SIM", ErrorCode::Ok));
    // 测试线程（非 poller 线程）直接调用引擎 API：命令经事件循环投递到会话 poller 执行
    m_engine->kickClient("KICK-01");
    QVERIFY(client.waitForDisconnected(5000));
    // 断开事件（原因含管理踢出语义）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Disconnected) >= 1, 5000);
    QVERIFY(m_events->firstReason(SessionEventType::Disconnected).contains(QStringLiteral("kicked")));
}

// ---- 验收 11：server.json 非法（缺字段/类型错）启动失败并给出结构化错误 ----

void SessionLayerIntegrationTest::invalidServerConfigFailsStart() {
    // 缺字段
    QJsonObject missing = defaultServerConfig();
    missing.remove("tcpPort");
    QVERIFY(!startEngine(missing));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains("tcpPort"));
    QVERIFY(!m_engine->lastStartError().message.empty());

    // 类型错
    QJsonObject wrongType = defaultServerConfig();
    wrongType["tcpPort"] = QStringLiteral("not-a-port");
    QVERIFY(!startEngine(wrongType));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains("tcpPort"));

    // 范围错（端口越界）
    QJsonObject outOfRange = defaultServerConfig();
    outOfRange["tcpPort"] = 70000;
    QVERIFY(!startEngine(outOfRange));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));

    // JSON 语法非法
    QFile file(configDirPath() + QStringLiteral("/server.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("this is not json {");
    file.close();
    writeRoutesConfig();
    QVERIFY(!m_engine->start(configDirPath().toStdString()));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));
}

// ---- 验收 12：端口冲突启动失败并给出结构化错误 ----

void SessionLayerIntegrationTest::portConflictFailsStart() {
    // 先用 QTcpServer 占住 TCP 端口，引擎启动同端口应失败（spec：端口冲突启动失败）
    QTcpServer blocker;
    QVERIFY(blocker.listen(QHostAddress::LocalHost, m_tcpPort));
    QJsonObject cfg = defaultServerConfig();
    QVERIFY(!startEngine(cfg));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::PortConflict));
    QVERIFY(!m_engine->lastStartError().message.empty());
    // 释放端口后可正常启动（错误不残留）
    blocker.close();
    QVERIFY(startEngine(cfg));
    m_engine->stop();
}
