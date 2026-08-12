/**
 * @file PayloadRecordingIntegrationTest.cpp
 * @brief 报文记录与导出集成测试实现（ticket 22 验收 4 项）。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop/exportRecordings），
 * 用真实 socket 客户端连接引擎注册后驱动流量，断言导出快照（记录字段/容量滚动/过滤）。
 *
 * @project NexaLink Server
 */

#include "PayloadRecordingIntegrationTest.h"

#include <cstdint>
#include <string>

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>

#include "Util/logger.h"  // ZLToolKit 日志（AsyncLogWriter 挂载，多 poller 并发日志安全）

#include "HexFormat.h"  // fullHex（期望完整帧 hex 组装——与引擎记录侧同源，单一来源）

#include "integration/IntegrationTestUtils.h"  // 共享测试辅助（TcpTestClient/端口探测/发业务帧）

// ---- 测试类实现 ----

// 挂载全局日志（AsyncLogWriter：无 writer 时 Logger 同步写 channels 且无锁，多 poller 线程并发
// 打日志会竞争共享状态导致崩溃——与会话层/路由层集成测试同先例）；断言依赖导出而非日志
void PayloadRecordingIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 引擎实例 + 统计快照订阅
//（完成信号数据源：消息行 sent+dropped 累计随快照可读）
void PayloadRecordingIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-record-test-"));
    QVERIFY(m_tempDir->isValid());
    m_tcpPort = freeTcpPort();
    m_udpPort = freeUdpPort();
    QVERIFY(m_tcpPort > 0 && m_udpPort > 0);
    m_engine = std::make_unique<Engine>();
    m_engine->addStatsSnapshotCallback(
        [this](const StatsSnapshot& snap) { onSnapshot(snap); });
}

// 每用例清理：引擎停止（幂等）+ 临时目录销毁
void PayloadRecordingIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置：心跳周期 1s / 阈值 30s（本类用例不做心跳超时断言，30s 保证测试期间
// 会话不被超时回收）；报文记录开关参数化（缺省关——验收 1a 的默认路径）
QJsonObject PayloadRecordingIntegrationTest::defaultServerConfig(bool recordPayload) const {
    QJsonObject cfg;
    cfg["listenAddr"] = QStringLiteral("127.0.0.1");
    cfg["tcpPort"] = m_tcpPort;
    cfg["udpPort"] = m_udpPort;
    cfg["workerThreads"] = 0;
    cfg["maxConnections"] = 64;
    cfg["heartbeatIntervalSec"] = 1;
    cfg["heartbeatTimeoutSec"] = 30;
    cfg["maxPacketBytes"] = 8388608;
    cfg["crcFailureKick"] = false;
    cfg["parseFailureKickThreshold"] = 10;
    cfg["messageLineRateLimit"] = 100;
    cfg["recordMessagePayload"] = recordPayload;
    return cfg;
}

// 写 server.json + routes.json（缺省空规则 + defaultAction=drop；路由用例参数化传入）并启动引擎
bool PayloadRecordingIntegrationTest::startEngine(const QJsonObject& serverConfig,
                                                  const QString& routesJson) {
    QFile server(configDirPath() + QStringLiteral("/server.json"));
    if (!server.open(QIODevice::WriteOnly)) {
        return false;
    }
    server.write(QJsonDocument(serverConfig).toJson(QJsonDocument::Indented));
    server.close();
    QFile routes(configDirPath() + QStringLiteral("/routes.json"));
    if (!routes.open(QIODevice::WriteOnly)) {
        return false;
    }
    routes.write(routesJson.toUtf8());
    routes.close();
    return m_engine->start(configDirPath().toStdString());
}

QString PayloadRecordingIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// 统计快照回调（管理 poller 线程；锁内保存最近一帧——完成信号轮询读取）
void PayloadRecordingIntegrationTest::onSnapshot(const StatsSnapshot& snap) {
    QMutexLocker lock(&m_snapMutex);
    m_latestSnap = snap;
}

// 最近一次统计快照（测试线程读取；无快照返回默认构造——等待循环以哨兵值判定）
StatsSnapshot PayloadRecordingIntegrationTest::latestSnapshot() const {
    QMutexLocker lock(&m_snapMutex);
    return m_latestSnap;
}

// 同步导出（回调式 API 在调用线程同步回调——直接捕获快照；与 GUI 写文件路径同一调用形态）
std::vector<RecordedMessage> PayloadRecordingIntegrationTest::exportAll() const {
    std::vector<RecordedMessage> snap;
    m_engine->exportRecordings(RecordFilter{}, [&snap](const std::vector<RecordedMessage>& rows) {
        snap = rows;
    });
    return snap;
}

// 等待消息行计数（sent + dropped）达到 total：快照 1s 一次，轮询读取累计。
// 完成信号语义：每条进入路由的业务消息产生一次消息行尝试（限速窗口内放行或丢弃计数，
// 两者累计可达总数）——sent+dropped == total 时全部消息已处理完；
// 记录先于消息行写入（RX 记录在 handleFrame 路由前），此后导出快照稳定
bool PayloadRecordingIntegrationTest::waitForLineTotal(int total, int timeoutMs) const {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        const StatsSnapshot s = latestSnapshot();
        if (static_cast<int>(s.messageLinesSent + s.messageLinesDropped) >= total) {
            return true;
        }
        QTest::qWait(200);
    }
    const StatsSnapshot s = latestSnapshot();
    return static_cast<int>(s.messageLinesSent + s.messageLinesDropped) >= total;
}

// 等待导出快照满足谓词（轮询——TX 记录经目标会话 poller 异步投递（Router async），
// 完成晚于消息行计数；导出为同步调用，轮询代价可忽略）
bool PayloadRecordingIntegrationTest::waitForExport(
    const std::function<bool(const std::vector<RecordedMessage>&)>& pred, int timeoutMs) const {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        const std::vector<RecordedMessage> snap = exportAll();
        if (pred(snap)) {
            return true;
        }
        QTest::qWait(50);
    }
    return pred(exportAll());
}

// 期望完整帧 hex：与引擎记录口径一致（帧头 + 载荷 + CRC32 重编码，大写 hex）——
// 断言记录 hex 与测试对端所发线上帧逐字节一致（RX 帧头取解码原值，发端构造相同则一致；
// fullHex 为 HexFormat.h 单一来源，与引擎记录侧同源）
QString PayloadRecordingIntegrationTest::expectedFrameHex(uint16_t msgId, uint32_t seq,
                                                          std::string_view payload) {
    FrameHeader h;
    h.ver = kFrameProtocolVersion;
    h.msgId = msgId;
    h.seq = seq;
    const std::vector<uint8_t> frame = encodeFrame(h, payload);
    return QString::fromStdString(fullHex(frame.data(), frame.size()));
}

// ---- 验收 1a：开关关闭不记录（recordMessagePayload 缺省 false）----

// 默认配置（开关缺省关）→ 发业务消息 → 导出恒为空（缓冲不记录、导出 API 返回空快照）
void PayloadRecordingIntegrationTest::recordingDisabledByDefault() {
    // 开关查询（ticket 22 审查补充：引擎未启动返回 false——缓冲恒空，提示未开启更诚实）
    QVERIFY(!m_engine->isRecordingEnabled());
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("OFF-A", "SIM", ErrorCode::Ok));
    // 3 条业务消息（defaultAction=drop 无投递；消息行完成信号 = 3 条处理完毕）
    for (int i = 0; i < 3; ++i) {
        sendBusinessFrame(client, 0x1001, 10 + i, "abcdef");
    }
    QVERIFY(waitForLineTotal(3));
    // 导出为空（记录未开启——开关关闭不记录，spec：recordMessagePayload 默认关）
    const std::vector<RecordedMessage> snap = exportAll();
    QVERIFY(snap.empty());
    // 消息行计数确认流量确实处理过（避免「未处理 → 空缓冲」假阳性）
    const StatsSnapshot s = latestSnapshot();
    QCOMPARE(static_cast<int>(s.messageLinesSent + s.messageLinesDropped), 3);
}

// ---- 验收 1b：开启后字段完整 + 每会话 500 上限滚动 ----

// 记录开关开启：520 条同会话业务消息 → 缓冲 500 条（会话上限滚动：最旧 20 条被滚出、
// 最新保留）；条目字段完整（方向/时间戳/会话 ID/消息 ID/长度/完整帧 hex 逐字节一致）
void PayloadRecordingIntegrationTest::recordingEnabledFieldsCompleteAndPerSessionRolls() {
    QVERIFY(startEngine(defaultServerConfig(true)));
    // 开关查询（审查补充）：开启配置下引擎查询返回 true——导出提示数据源与配置一致
    QVERIFY(m_engine->isRecordingEnabled());
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("REC-A", "SIM", ErrorCode::Ok));
    // 520 条可辨识消息（载荷 "MSG-0000".."MSG-0519"，seq 与编号一致——滚动断言用）
    constexpr int kSent = 520;
    for (int i = 0; i < kSent; ++i) {
        sendBusinessFrame(client, 0x1001, static_cast<uint32_t>(i),
                          QStringLiteral("MSG-%1").arg(i, 4, 10, QLatin1Char('0')).toStdString());
    }
    QVERIFY(waitForLineTotal(kSent));
    const std::vector<RecordedMessage> snap = exportAll();
    // 会话上限滚动：520 → 500（最旧 20 条被滚出）
    QCOMPARE(static_cast<int>(snap.size()), 500);
    // 最新保留：末条 = 第 519 条消息（"MSG-0519"）——滚动只丢最旧，最新恒在
    QCOMPARE(snap.back().fullFrameHex,
             expectedFrameHex(0x1001, 519, "MSG-0519").toStdString());
    // 最旧被滚出：首条 = 第 20 条消息（"MSG-0020"，seq 20）——前 20 条已出缓冲
    QCOMPARE(snap.front().fullFrameHex,
             expectedFrameHex(0x1001, 20, "MSG-0020").toStdString());
    // 字段完整（首条逐字段断言）：方向 RX / 时间戳有效 / 会话 ID / 消息 ID / 载荷长度 / hex
    const RecordedMessage& first = snap.front();
    QCOMPARE(static_cast<int>(first.direction), static_cast<int>(MessageDirection::Rx));
    QVERIFY(first.timestampMs > 0);
    QCOMPARE(QString::fromStdString(first.clientId), QStringLiteral("REC-A"));
    QCOMPARE(static_cast<int>(first.msgId), 0x1001);
    QCOMPARE(static_cast<int>(first.payloadLen), 8);  // "MSG-0020" 8 字节
    // 完整帧 hex 长度精确（帧头 14 + 载荷 8 + CRC 4 = 26B → 52 字符，恒完整不截断）
    QCOMPARE(static_cast<int>(first.fullFrameHex.size()), 52);
    // 会话过滤一致性：全量 = 该会话 500 条（单会话场景）
    RecordFilter bySession;
    bySession.clientId = "REC-A";
    std::vector<RecordedMessage> sessionSnap;
    m_engine->exportRecordings(bySession,
                               [&sessionSnap](const std::vector<RecordedMessage>& rows) {
                                   sessionSnap = rows;
                               });
    QCOMPARE(static_cast<int>(sessionSnap.size()), 500);
}

// ---- 验收 1c：全局 10000 上限滚动 ----

// 26 会话 × 450 条 = 11700 > 10000：全局上限滚动——缓冲恒 10000 条；
// 各会话条目 ≤ 发送量（450，未触会话 500 上限）；最旧条目被滚出（至少一会话条目数 < 450）
void PayloadRecordingIntegrationTest::recordingGlobalCapRolls() {
    QVERIFY(startEngine(defaultServerConfig(true)));
    constexpr int kClients = 26;
    constexpr int kPerClient = 450;
    constexpr int kTotal = kClients * kPerClient;  // 11700 > 10000（全局上限触发滚动）
    std::vector<std::unique_ptr<TcpTestClient>> clients;
    for (int i = 0; i < kClients; ++i) {
        auto client = std::make_unique<TcpTestClient>();
        QVERIFY(client->connectTo(m_tcpPort));
        QVERIFY(client->registerClient(QStringLiteral("CL-%1").arg(i, 2, 10, QLatin1Char('0'))
                                           .toStdString(),
                                       "SIM", ErrorCode::Ok));
        for (int f = 0; f < kPerClient; ++f) {
            sendBusinessFrame(*client, 0x1001, static_cast<uint32_t>(f), "abcdef");
        }
        clients.push_back(std::move(client));
    }
    QVERIFY(waitForLineTotal(kTotal, 60000));
    // 全局上限滚动：总缓冲恒 10000（滚动只发生在超过上限后）
    const std::vector<RecordedMessage> snap = exportAll();
    QCOMPARE(static_cast<int>(snap.size()), 10000);
    // 逐会话计数：均 ≤ 发送量（450，未触会话上限）；合计 == 10000（缓冲完整性）
    int sum = 0;
    int sessionsWithRolling = 0;  // 被全局滚动影响（条目 < 450）的会话数
    for (int i = 0; i < kClients; ++i) {
        RecordFilter bySession;
        bySession.clientId = QStringLiteral("CL-%1").arg(i, 2, 10, QLatin1Char('0')).toStdString();
        std::vector<RecordedMessage> rows;
        m_engine->exportRecordings(bySession, [&rows](const std::vector<RecordedMessage>& r) {
            rows = r;
        });
        QVERIFY(static_cast<int>(rows.size()) <= kPerClient);
        sum += static_cast<int>(rows.size());
        if (static_cast<int>(rows.size()) < kPerClient) {
            ++sessionsWithRolling;
        }
    }
    QCOMPARE(sum, 10000);
    QVERIFY(sessionsWithRolling > 0);  // 11700 > 10000 → 必有会话被滚动（最旧出缓冲）
    // 字段一致性抽查：条目全部为 0x1001 RX（缓冲内容与所发流量一致）
    for (const RecordedMessage& entry : snap) {
        QCOMPARE(static_cast<int>(entry.direction), static_cast<int>(MessageDirection::Rx));
        QCOMPARE(static_cast<int>(entry.msgId), 0x1001);
        QCOMPARE(static_cast<int>(entry.payloadLen), 6);
    }
}

// ---- 验收 2：导出 API 按过滤条件（会话/消息 ID/方向）返回缓冲快照，过滤正确 ----

// 记录开启 + 路由规则（0x1001 ANY→ALL）：发送方 2×0x1001 + 1×0x1002（未命中 drop）；
// 缓冲 = 3 条 RX（来源 REC-A）+ 2 条 TX（投递 REC-B，命中规则）——各过滤条件精确子集：
// 会话精确（REC-A 3 条 / REC-B 2 条 / 未知空）、消息 ID 精确（0x1002 仅 1 条）、方向精确（RX 3 / TX 2）
void PayloadRecordingIntegrationTest::exportFiltersBySessionMsgIdDirection() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR", "DISPLAY"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "src": "*", "targets": ["ALL"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(true), routes));
    TcpTestClient sender;
    QVERIFY(sender.connectTo(m_tcpPort));
    QVERIFY(sender.registerClient("REC-A", "SIM", ErrorCode::Ok));
    TcpTestClient receiver;
    QVERIFY(receiver.connectTo(m_tcpPort));
    QVERIFY(receiver.registerClient("REC-B", "SIM", ErrorCode::Ok));
    // 命中规则 2 条（0x1001 → 投递 REC-B）+ 未命中 1 条（0x1002 → drop）
    sendBusinessFrame(sender, 0x1001, 1, "abcdef");
    sendBusinessFrame(sender, 0x1002, 2, "abcdef");
    sendBusinessFrame(sender, 0x1001, 3, "abcdef");
    QVERIFY(waitForLineTotal(3));
    // TX 记录经目标 poller 异步投递（Router async），完成晚于消息行计数——轮询至 2 条 TX
    QVERIFY(waitForExport([](const std::vector<RecordedMessage>& snap) {
        return snap.size() == 5;  // 3 RX + 2 TX
    }));
    // 方向过滤：RX = 3 条（来源 REC-A）、TX = 2 条（目标 REC-B）
    RecordFilter rx;
    rx.direction = MessageDirection::Rx;
    RecordFilter tx;
    tx.direction = MessageDirection::Tx;
    std::vector<RecordedMessage> rxSnap;
    std::vector<RecordedMessage> txSnap;
    m_engine->exportRecordings(rx, [&rxSnap](const std::vector<RecordedMessage>& r) { rxSnap = r; });
    m_engine->exportRecordings(tx, [&txSnap](const std::vector<RecordedMessage>& r) { txSnap = r; });
    QCOMPARE(static_cast<int>(rxSnap.size()), 3);
    QCOMPARE(static_cast<int>(txSnap.size()), 2);
    for (const RecordedMessage& entry : rxSnap) {
        QCOMPARE(static_cast<int>(entry.direction), static_cast<int>(MessageDirection::Rx));
        QCOMPARE(QString::fromStdString(entry.clientId), QStringLiteral("REC-A"));
    }
    for (const RecordedMessage& entry : txSnap) {
        QCOMPARE(static_cast<int>(entry.direction), static_cast<int>(MessageDirection::Tx));
        QCOMPARE(QString::fromStdString(entry.clientId), QStringLiteral("REC-B"));
        QCOMPARE(static_cast<int>(entry.msgId), 0x1001);  // 仅命中规则的投递产生 TX
    }
    // 消息 ID 过滤：0x1002 精确匹配 = 1 条 RX（未命中规则被记录——记录范围含被丢弃的）
    RecordFilter byMsg;
    byMsg.msgId = 0x1002;
    std::vector<RecordedMessage> msgSnap;
    m_engine->exportRecordings(byMsg, [&msgSnap](const std::vector<RecordedMessage>& r) { msgSnap = r; });
    QCOMPARE(static_cast<int>(msgSnap.size()), 1);
    QCOMPARE(static_cast<int>(msgSnap.front().direction), static_cast<int>(MessageDirection::Rx));
    // 会话过滤：REC-A 3 条（其 RX）、REC-B 2 条（其 TX）、未知会话恒空（精确匹配）
    RecordFilter byA;
    byA.clientId = "REC-A";
    RecordFilter byB;
    byB.clientId = "REC-B";
    RecordFilter byUnknown;
    byUnknown.clientId = "NOPE";
    std::vector<RecordedMessage> aSnap;
    std::vector<RecordedMessage> bSnap;
    std::vector<RecordedMessage> unknownSnap;
    m_engine->exportRecordings(byA, [&aSnap](const std::vector<RecordedMessage>& r) { aSnap = r; });
    m_engine->exportRecordings(byB, [&bSnap](const std::vector<RecordedMessage>& r) { bSnap = r; });
    m_engine->exportRecordings(byUnknown,
                               [&unknownSnap](const std::vector<RecordedMessage>& r) { unknownSnap = r; });
    QCOMPARE(static_cast<int>(aSnap.size()), 3);
    QCOMPARE(static_cast<int>(bSnap.size()), 2);
    QVERIFY(unknownSnap.empty());
    // 组合过滤（方向 + 会话）：REC-A 的 TX 恒空（其仅作为发送方）——多条件求交
    RecordFilter aTx;
    aTx.clientId = "REC-A";
    aTx.direction = MessageDirection::Tx;
    std::vector<RecordedMessage> aTxSnap;
    m_engine->exportRecordings(aTx,
                               [&aTxSnap](const std::vector<RecordedMessage>& r) { aTxSnap = r; });
    QVERIFY(aTxSnap.empty());
}
