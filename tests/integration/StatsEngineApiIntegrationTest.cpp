/**
 * @file StatsEngineApiIntegrationTest.cpp
 * @brief 统计与引擎公共 API 集成测试实现（ticket 14 验收 9 项，与会话层/路由层既有覆盖合并）。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop/三类事件订阅/kickClient），
 * 用真实 socket 客户端连接引擎注册后驱动流量，断言引擎事件输出（统计快照字段/消息行/会话事件）。
 *
 * @project NexaLink Server
 */

#include "StatsEngineApiIntegrationTest.h"

#include <memory>
#include <optional>
#include <string>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "Util/logger.h"  // ZLToolKit 日志（AsyncLogWriter 挂载，多 poller 并发日志安全）

#include "integration/IntegrationTestUtils.h"  // 共享测试辅助（TcpTestClient/EventCollector/端口探测）

// ---- 测试类实现 ----

// 挂载全局日志（AsyncLogWriter：无 writer 时 Logger 同步写 channels 且无锁，多 poller 线程并发
// 打日志会竞争共享状态导致崩溃——与会话层/路由层集成测试同先例）；断言依赖事件输出而非日志
void StatsEngineApiIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 事件/统计收集器 + 引擎实例 + 三类事件订阅
void StatsEngineApiIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-stats-test-"));
    QVERIFY(m_tempDir->isValid());
    m_tcpPort = freeTcpPort();
    m_udpPort = freeUdpPort();
    QVERIFY(m_tcpPort > 0 && m_udpPort > 0);
    m_stats = std::make_shared<StatsCollector>();
    m_events = std::make_shared<EventCollector>();
    m_engine = std::make_unique<Engine>();
    m_engine->addStatsSnapshotCallback(
        [this](const StatsSnapshot& snap) { m_stats->onSnapshot(snap); });
    m_engine->addMessageLineCallback(
        [this](const MessageLineEvent& line) { m_stats->onLine(line); });
    m_engine->addSessionEventCallback(
        [this](const SessionEvent& ev) { m_events->onEvent(ev); });
}

// 每用例清理：引擎停止（幂等）+ 临时目录销毁
void StatsEngineApiIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置：心跳周期 1s / 阈值 30s（本类用例不做心跳超时断言，30s 保证测试期间
// 会话不被超时回收——确定性累计差值断言依赖会话全程在线）；消息行限速阈值可参数化
QJsonObject StatsEngineApiIntegrationTest::defaultServerConfig(int lineRateLimit) const {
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
    cfg["messageLineRateLimit"] = lineRateLimit;
    return cfg;
}

// 写 server.json + routes.json（空规则 + defaultAction=drop：业务消息全部未匹配丢弃）并启动引擎
bool StatsEngineApiIntegrationTest::startEngine(const QJsonObject& serverConfig) {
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
    routes.write("{\"groups\": [\"SIM\", \"RADAR\", \"DISPLAY\"], \"defaultAction\": \"drop\", \"rules\": []}");
    routes.close();
    return m_engine->start(configDirPath().toStdString());
}

QString StatsEngineApiIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// 从快照中取指定客户端 ID 的统计行（无则返回 nullopt；未注册会话 clientId 为空串）
std::optional<SessionStatsRow> StatsEngineApiIntegrationTest::findRow(const QString& clientId,
                                                                      const StatsSnapshot& snap) {
    for (const SessionStatsRow& row : snap.sessionStats) {
        if (QString::fromStdString(row.clientId) == clientId) {
            return row;
        }
    }
    return std::nullopt;
}

// ---- 验收 1：统计快照每秒产生，字段与真实流量一致 ----

// 引擎启动后快照 1s 一次；在线数/连接数（TCP/UDP 分列）与真实会话一致；
// burst 后的累计差值精确（3 帧 × 24B）+ 速率/吞吐随窗口输出
void StatsEngineApiIntegrationTest::snapshotFlowsEverySecondAndMatchesTraffic() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("STAT-A", "SIM", ErrorCode::Ok));
    // 快照每秒产生：注册后 4s 内至少 2 帧（首帧 ~1s，随后每 ~1s 一帧）
    QVERIFY(m_stats->waitForSnapshots(2, 4000));
    // 在线数与连接数（TCP 分列）：单个已注册 TCP 会话
    const StatsSnapshot s0 = m_stats->latest();
    QCOMPARE(static_cast<int>(s0.onlineClients), 1);
    QCOMPARE(static_cast<int>(s0.connections), 1);
    QCOMPARE(static_cast<int>(s0.tcpConnections), 1);
    QCOMPARE(static_cast<int>(s0.udpConnections), 0);
    // 基线快照（burst 前的累计值）
    const StatsSnapshot s1 = m_stats->latest();
    // burst：3 条业务消息（6B 载荷 → 帧长 14+6+4=24B），defaultAction=drop 无投递
    for (int i = 0; i < 3; ++i) {
        sendBusinessFrame(client, 0x1001, 100 + i, "abcdef");
    }
    // 等待 burst 后的下一帧快照（s1 之后的第一次 tick）
    QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
    const StatsSnapshot s2 = m_stats->latest();
    // 会话累计差值精确：3 帧 / 3×24=72 字节；drop 无投递 → 发送累计不变
    const auto row1 = findRow("STAT-A", s1);
    const auto row2 = findRow("STAT-A", s2);
    QVERIFY(row1.has_value());
    QVERIFY(row2.has_value());
    QCOMPARE(row2->rxMsgs - row1->rxMsgs, static_cast<uint64_t>(3));
    QCOMPARE(row2->rxBytes - row1->rxBytes, static_cast<uint64_t>(72));
    QCOMPARE(row2->txMsgs - row1->txMsgs, static_cast<uint64_t>(0));
    QCOMPARE(row2->txBytes - row1->txBytes, static_cast<uint64_t>(0));
    // 速率（1s 窗口差值）：burst 窗口内有流量
    QVERIFY(row2->rxBytesPerSec >= 1);
    QVERIFY(row2->rxMsgsPerSec >= 1);
    // 消息吞吐（进入路由器的业务消息数/秒，含被丢弃）与路由丢弃累计
    QVERIFY(s2.throughputPerSec >= 1);
    QCOMPARE(static_cast<qint64>(s2.routeDrops), static_cast<qint64>(3));
}

// ---- 验收 5：会话统计累计正确，断开后释放 ----

void StatsEngineApiIntegrationTest::sessionStatsCumulativeAndReleased() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("STAT-B", "SIM", ErrorCode::Ok));
    QVERIFY(m_stats->waitForSnapshots(2, 4000));
    // 会话生命周期内累计正确（与上一用例同路径的确定性差值：6B 载荷 → 帧长 14+6+4=24B）
    const StatsSnapshot s1 = m_stats->latest();
    sendBusinessFrame(client, 0x1001, 1, "abcdef");
    QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
    const StatsSnapshot s2 = m_stats->latest();
    const auto row1 = findRow("STAT-B", s1);
    const auto row2 = findRow("STAT-B", s2);
    QVERIFY(row1.has_value());
    QVERIFY(row2.has_value());
    QCOMPARE(row2->rxMsgs - row1->rxMsgs, static_cast<uint64_t>(1));
    QCOMPARE(row2->rxBytes - row1->rxBytes, static_cast<uint64_t>(24));
    // 断开 → 下一帧快照行消失、在线数/连接数归零（统计生命周期：断开即弃）
    client.disconnect();
    QVERIFY(m_events->waitFor(SessionEventType::Disconnected, "STAT-B", 8000));
    QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
    const StatsSnapshot s3 = m_stats->latest();
    QVERIFY(!findRow("STAT-B", s3).has_value());
    QCOMPARE(static_cast<int>(s3.onlineClients), 0);
    QCOMPARE(static_cast<int>(s3.connections), 0);
}

// ---- 验收 4：消息行限速——超过阈值（可配）丢弃并计数，计数随快照可读 ----

// 阈值 5 条/s：20 条业务消息同窗口 burst → 5 条放行、15 条丢弃；
// 回调收到放行数 == 快照 sent；sent + dropped == 总消息数（每条业务消息一行）
void StatsEngineApiIntegrationTest::messageLineThrottledWithConfigurableLimit() {
    QVERIFY(startEngine(defaultServerConfig(5)));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("LINE-A", "SIM", ErrorCode::Ok));
    // 20 条业务消息 burst（同 1s 限速窗口内处理，毫秒级完成——不会跨窗口）
    for (int i = 0; i < 20; ++i) {
        sendBusinessFrame(client, 0x1001, 200 + i, "abcdef");
    }
    // 快照计数随行可读：sent + dropped == 20（20 条业务消息各尝试一行）
    QTRY_VERIFY_WITH_TIMEOUT(
        m_stats->latest().messageLinesSent + m_stats->latest().messageLinesDropped == 20, 8000);
    const StatsSnapshot s = m_stats->latest();
    QCOMPARE(static_cast<qint64>(s.messageLinesSent), static_cast<qint64>(5));
    QCOMPARE(static_cast<qint64>(s.messageLinesDropped), static_cast<qint64>(15));
    // 回调侧放行数 == 快照 sent（限速判定与分发同步完成）
    QCOMPARE(m_stats->lineCount(), 5);
    // 行内容：msgId 原样 + 来源 ID + 结果描述（defaultAction=drop → drop 行）
    const MessageLineEvent line = m_stats->firstLine();
    QCOMPARE(static_cast<int>(line.msgId), 0x1001);
    QCOMPARE(QString::fromStdString(line.sourceClientId), QStringLiteral("LINE-A"));
    QVERIFY(QString::fromStdString(line.detail).contains(QStringLiteral("drop")));
    // 路由丢弃累计（20 条未匹配全部丢弃）
    QCOMPARE(static_cast<qint64>(s.routeDrops), static_cast<qint64>(20));
}

// ---- 验收 3：引擎处理延迟指标——平均/最大随快照输出，量纲正确（微秒） ----

void StatsEngineApiIntegrationTest::latencyMetricsWindowed() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("LAT-A", "SIM", ErrorCode::Ok));
    // 制造延迟样本：20 条业务消息进入路由（每条产生一个「解析→路由完成」样本）
    for (int i = 0; i < 20; ++i) {
        sendBusinessFrame(client, 0x1001, 300 + i, "abcdef");
    }
    // 平均/最大随快照输出：burst 后的 1s 窗口内有样本
    QTRY_VERIFY_WITH_TIMEOUT(m_stats->latest().latencyAvgUs > 0, 8000);
    const StatsSnapshot s = m_stats->latest();
    QVERIFY(s.latencyMaxUs >= s.latencyAvgUs);
    QVERIFY(s.latencyMaxUs > 0);
    QVERIFY(s.latencyMaxUs < 1000000);  // 量纲校验：< 1 秒（微秒级计时）
}

// ---- 验收 6：引擎停止幂等——重复调用不崩溃，多次启停循环 ----

void StatsEngineApiIntegrationTest::stopIdempotentAcrossCycles() {
    const QJsonObject cfg = defaultServerConfig();
    for (int cycle = 0; cycle < 3; ++cycle) {
        QVERIFY(startEngine(cfg));
        TcpTestClient client;
        QVERIFY(client.connectTo(m_tcpPort));
        QVERIFY(client.registerClient(QStringLiteral("CYCLE-%1").arg(cycle).toStdString(),
                                       "SIM", ErrorCode::Ok));
        // 快照定时任务随每次 start 重启（订阅跨 stop 保留，计数持续累计）
        QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
        // 停止幂等：连续两次 stop（重复调用不崩溃、无泄漏）
        m_engine->stop();
        m_engine->stop();
        // 服务器停止主动断开全部会话（stop 同步等待断开命令执行完成）
        QVERIFY(client.waitForDisconnected(5000));
    }
    // 循环后仍可再次启动（多轮启停无状态残留）；新会话注册/心跳/快照均正常
    QVERIFY(startEngine(cfg));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("CYCLE-FINAL", "SIM", ErrorCode::Ok));
    QVERIFY(client.sendHeartbeat());
    QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
}

// ---- 验收 8（补全）：启动错误结构化返回——重复启动返回初始化错误（Init），原运行不受影响 ----
// 配置错误（Config）与端口冲突（PortConflict）分类已由会话层集成测试覆盖（ticket 12 验收 11/12）

void StatsEngineApiIntegrationTest::doubleStartReturnsInitError() {
    QVERIFY(startEngine(defaultServerConfig()));
    // 运行中再次 start → 初始化错误（spec：初始化失败含状态冲突，如重复启动）
    QVERIFY(!m_engine->start(configDirPath().toStdString()));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Init));
    QVERIFY(!m_engine->lastStartError().message.empty());
    // 原运行不受影响：客户端仍可注册与心跳
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("INIT-A", "SIM", ErrorCode::Ok));
    QVERIFY(client.sendHeartbeat());
}

// ---- 验收 9：统计与事件回调从非引擎线程安全调用（订阅/清空跨线程，快照持续流动） ----

void StatsEngineApiIntegrationTest::callbackLifecycleAcrossThreads() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("CB-A", "SIM", ErrorCode::Ok));
    // 流量驱动三轨回调（消息行在会话 poller、快照在管理 poller 触发；测试线程仅调用引擎 API）
    for (int i = 0; i < 5; ++i) {
        sendBusinessFrame(client, 0x1001, 400 + i, "abcdef");
    }
    QVERIFY(m_stats->waitForSnapshots(2, 5000));
    QVERIFY(m_stats->lineCount() > 0);
    // 订阅/清空与引擎分发并发（测试线程调用）：清空期间快照照常产生、重新订阅后恢复回调——
    // 集合访问有锁、分发锁外执行，无数据竞争（多次循环反复交叉验证）
    const int before = m_stats->snapshotCount();
    for (int i = 0; i < 3; ++i) {
        m_engine->clearStatsSnapshotCallbacks();
        m_engine->clearMessageLineCallbacks();
        QTest::qWait(250);
        m_engine->addStatsSnapshotCallback(
            [this](const StatsSnapshot& snap) { m_stats->onSnapshot(snap); });
        m_engine->addMessageLineCallback(
            [this](const MessageLineEvent& line) { m_stats->onLine(line); });
    }
    // 重新订阅后快照继续流动
    QVERIFY(m_stats->waitForSnapshots(before + 1, 5000));
}

// ---- ticket 18 扩展：快照行身份/时序字段（协议/分组/连接时长/最后心跳，客户端管理页列数据源）----

// TCP/UDP 会话各一：快照行 protocol 按会话类型、groupName 按注册锁定分组；
// connectedAtMs 固定（连接时长单调源）、lastHeartbeatMs 随心跳刷新（均 ≤ 快照时间戳）
void StatsEngineApiIntegrationTest::snapshotRowCarriesIdentityAndTiming() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient tcpClient;
    QVERIFY(tcpClient.connectTo(m_tcpPort));
    QVERIFY(tcpClient.registerClient("ROW-TCP", "SIM", ErrorCode::Ok));
    UdpTestClient udpClient;
    QVERIFY(udpClient.bindAndTarget(m_udpPort));
    QVERIFY(udpClient.registerClient("ROW-UDP", "SIM", ErrorCode::Ok));
    QVERIFY(m_stats->waitForSnapshots(2, 5000));
    const StatsSnapshot s1 = m_stats->latest();
    const auto tcpRow1 = findRow("ROW-TCP", s1);
    const auto udpRow = findRow("ROW-UDP", s1);
    QVERIFY(tcpRow1.has_value());
    QVERIFY(udpRow.has_value());
    // 协议：TCP/UDP 会话类型正确（客户端管理页协议列数据源）
    QCOMPARE(QString::fromStdString(tcpRow1->protocol), QStringLiteral("TCP"));
    QCOMPARE(QString::fromStdString(udpRow->protocol), QStringLiteral("UDP"));
    // 分组：注册时锁定的分组（注册表查询；未注册会话为空串）
    QCOMPARE(QString::fromStdString(tcpRow1->groupName), QStringLiteral("SIM"));
    QCOMPARE(QString::fromStdString(udpRow->groupName), QStringLiteral("SIM"));
    // 时序字段有效性：建立/心跳均不晚于快照时刻（连接先于快照）；建立时刻 > 0（已注入）
    QVERIFY(tcpRow1->connectedAtMs > 0);
    QVERIFY(tcpRow1->connectedAtMs <= s1.timestampMs);
    QVERIFY(tcpRow1->lastHeartbeatMs > 0);
    QVERIFY(tcpRow1->lastHeartbeatMs <= s1.timestampMs);
    // 心跳刷新：等待 ≥200ms（毫秒分辨率可区分）后发心跳 → 最后心跳晚于基线、建立时刻不变
    QTest::qWait(200);
    QVERIFY(tcpClient.sendHeartbeat());
    QVERIFY(m_stats->waitForSnapshots(m_stats->snapshotCount() + 1, 5000));
    const StatsSnapshot s2 = m_stats->latest();
    const auto tcpRow2 = findRow("ROW-TCP", s2);
    QVERIFY(tcpRow2.has_value());
    QVERIFY(tcpRow2->lastHeartbeatMs > tcpRow1->lastHeartbeatMs);
    QCOMPARE(tcpRow2->connectedAtMs, tcpRow1->connectedAtMs);
    // 连接时长派生源：建立时刻 ≤ 快照时刻且差值合理（< 10s，测试窗口内）
    QVERIFY(s2.timestampMs - tcpRow2->connectedAtMs < 10000);
}

// ---- ticket 18 扩展：会话事件携带协议字段（TCP/UDP，客户端管理页占位行协议列数据源）----

void StatsEngineApiIntegrationTest::sessionEventCarriesProtocol() {
    QVERIFY(startEngine(defaultServerConfig()));
    // TCP 会话：连接事件协议 = TCP；断开事件（onError 路径）同字段
    TcpTestClient tcpClient;
    QVERIFY(tcpClient.connectTo(m_tcpPort));
    QVERIFY(tcpClient.registerClient("EVT-PROTO", "SIM", ErrorCode::Ok));
    QVERIFY(m_events->waitFor(SessionEventType::Connected, QString(), 5000));
    QVERIFY(m_events->hasProtocol(SessionEventType::Connected, QStringLiteral("TCP")));
    tcpClient.disconnect();
    QVERIFY(m_events->waitFor(SessionEventType::Disconnected, QStringLiteral("EVT-PROTO"), 8000));
    QVERIFY(m_events->hasProtocol(SessionEventType::Disconnected, QStringLiteral("TCP")));
    // UDP 会话：首包创建会话的 Connected 事件协议 = UDP（注册前事件，clientId 为空）
    UdpTestClient udpClient;
    QVERIFY(udpClient.bindAndTarget(m_udpPort));
    QVERIFY(udpClient.registerClient("EVT-UDP", "SIM", ErrorCode::Ok));
    QVERIFY(m_events->waitFor(SessionEventType::Connected, QString(), 8000));
    QVERIFY(m_events->hasProtocol(SessionEventType::Connected, QStringLiteral("UDP")));
}

// ---- ticket 20 扩展：快照行携带 clientType（注册载荷类型原样；未注册会话为未知哨兵）----

// 四种已知类型各注册一个 TCP 客户端 + 一个未知枚举值（7，容忍原样保留）+ 一个
// 只连接不注册的会话：快照行 clientType 与注册载荷一致，未注册会话为未知哨兵
void StatsEngineApiIntegrationTest::snapshotRowCarriesClientType() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient sim;
    QVERIFY(sim.connectTo(m_tcpPort));
    QVERIFY(sim.registerClient("TYPE-SIM", "SIM", static_cast<uint8_t>(ClientType::SimNode),
                               ErrorCode::Ok));
    TcpTestClient display;
    QVERIFY(display.connectTo(m_tcpPort));
    QVERIFY(display.registerClient("TYPE-DISPLAY", "SIM", static_cast<uint8_t>(ClientType::Display),
                                   ErrorCode::Ok));
    TcpTestClient sensor;
    QVERIFY(sensor.connectTo(m_tcpPort));
    QVERIFY(sensor.registerClient("TYPE-SENSOR", "SIM", static_cast<uint8_t>(ClientType::Sensor),
                                  ErrorCode::Ok));
    TcpTestClient generic;
    QVERIFY(generic.connectTo(m_tcpPort));
    QVERIFY(generic.registerClient("TYPE-GENERIC", "SIM", static_cast<uint8_t>(ClientType::Generic),
                                   ErrorCode::Ok));
    // 未知枚举值 7：注册成功（容忍未知类型）且快照行原值保留——类型列「—」的数据路径
    TcpTestClient unknown;
    QVERIFY(unknown.connectTo(m_tcpPort));
    QVERIFY(unknown.registerClient("TYPE-UNKNOWN", "SIM", 7, ErrorCode::Ok));
    // 未注册会话：只连接不注册（clientId 为空串，类型应为未知哨兵）
    TcpTestClient unregistered;
    QVERIFY(unregistered.connectTo(m_tcpPort));
    QVERIFY(m_stats->waitForSnapshots(2, 5000));
    const StatsSnapshot snap = m_stats->latest();
    // 已知四种类型：clientType 与注册载荷原值一致
    const auto simRow = findRow("TYPE-SIM", snap);
    const auto displayRow = findRow("TYPE-DISPLAY", snap);
    const auto sensorRow = findRow("TYPE-SENSOR", snap);
    const auto genericRow = findRow("TYPE-GENERIC", snap);
    QVERIFY(simRow.has_value());
    QVERIFY(displayRow.has_value());
    QVERIFY(sensorRow.has_value());
    QVERIFY(genericRow.has_value());
    QCOMPARE(simRow->clientType, static_cast<uint8_t>(ClientType::SimNode));
    QCOMPARE(displayRow->clientType, static_cast<uint8_t>(ClientType::Display));
    QCOMPARE(sensorRow->clientType, static_cast<uint8_t>(ClientType::Sensor));
    QCOMPARE(genericRow->clientType, static_cast<uint8_t>(ClientType::Generic));
    // 未知枚举值：原值保留（容忍未知类型，不归一化）
    const auto unknownRow = findRow("TYPE-UNKNOWN", snap);
    QVERIFY(unknownRow.has_value());
    QCOMPARE(unknownRow->clientType, static_cast<uint8_t>(7));
    // 未注册会话：clientId 为空 + 类型为未知哨兵（spec：未注册为未知）
    const auto unregRow = findRow(QString(), snap);
    QVERIFY(unregRow.has_value());
    QCOMPARE(unregRow->clientType, static_cast<uint8_t>(nexalink::kClientTypeUnknown));
}

// ---- ticket 20 扩展：会话事件携带 clientType（Connected 注册前为未知；断开事件携带注册类型）----

void StatsEngineApiIntegrationTest::sessionEventCarriesClientType() {
    QVERIFY(startEngine(defaultServerConfig()));
    // Connected 事件在 attachContext 触发（注册之前）：clientType 为未知哨兵
    TcpTestClient sim;
    QVERIFY(sim.connectTo(m_tcpPort));
    QVERIFY(m_events->waitFor(SessionEventType::Connected, QString(), 5000));
    QVERIFY(m_events->hasClientType(SessionEventType::Connected, QString(),
                                    nexalink::kClientTypeUnknown));
    // 注册后断开：Disconnected 事件携带注册载荷类型（onError 身份快照——注册表清理前拷贝）
    QVERIFY(sim.registerClient("EVT-TYPE", "SIM", static_cast<uint8_t>(ClientType::Sensor),
                               ErrorCode::Ok));
    sim.disconnect();
    QVERIFY(m_events->waitFor(SessionEventType::Disconnected, QStringLiteral("EVT-TYPE"), 8000));
    QVERIFY(m_events->hasClientType(SessionEventType::Disconnected, QStringLiteral("EVT-TYPE"),
                                    static_cast<uint8_t>(ClientType::Sensor)));
    // 未知枚举值注册后断开：类型原值保留（与快照行同哲学）
    TcpTestClient unknown;
    QVERIFY(unknown.connectTo(m_tcpPort));
    QVERIFY(unknown.registerClient("EVT-UNKNOWN", "SIM", 9, ErrorCode::Ok));
    unknown.disconnect();
    QVERIFY(m_events->waitFor(SessionEventType::Disconnected, QStringLiteral("EVT-UNKNOWN"), 8000));
    QVERIFY(m_events->hasClientType(SessionEventType::Disconnected, QStringLiteral("EVT-UNKNOWN"),
                                    static_cast<uint8_t>(9)));
}

// ---- ticket 21 扩展：消息行事件携带 direction/timestampMs/Len/截断 hex（+ 省略标记）----

// 小载荷（6B）：完整 hex 无省略标记、Len 原值、方向 RX、时间戳有效；
// 大载荷（100B）：hex 截断至前 64B（128 字符）+ "..." 省略标记、Len 保持原值（展示行性能有界）
void StatsEngineApiIntegrationTest::messageLineCarriesDirectionTimestampAndTruncatedHex() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("LINE-HEX", "SIM", ErrorCode::Ok));
    // 小载荷（6B "abcdef" → hex 616263646566）：完整展示无截断
    sendBusinessFrame(client, 0x1001, 1, "abcdef");
    // 大载荷（100B 'A' → hex 41×100）：截断至前 64B + 省略标记
    sendBusinessFrame(client, 0x1002, 2, std::string(100, 'A'));
    QTRY_VERIFY_WITH_TIMEOUT(m_stats->lineCount() >= 2, 5000);
    // 顺序断言：同 poller 串行处理，消息行按发送顺序到达
    const MessageLineEvent small = m_stats->lineAt(0);
    const MessageLineEvent big = m_stats->lineAt(1);
    // 方向：路由行恒为 RX（接收方向）
    QCOMPARE(static_cast<int>(small.direction), static_cast<int>(MessageDirection::Rx));
    QCOMPARE(static_cast<int>(big.direction), static_cast<int>(MessageDirection::Rx));
    // 时间戳：事件时刻（服务器毫秒时钟）有效
    QVERIFY(small.timestampMs > 0);
    QVERIFY(big.timestampMs >= small.timestampMs);
    // 小载荷：完整 hex（6B → 12 字符）+ Len 原值
    QCOMPARE(QString::fromStdString(small.payloadHex), QStringLiteral("616263646566"));
    QCOMPARE(static_cast<int>(small.payloadLen), 6);
    // 大载荷：截断至前 64B（128 字符）+ 省略标记；Len 保持原始长度（截断 hex 不丢长度）
    const QString hex = QString::fromStdString(big.payloadHex);
    QCOMPARE(hex.size(), 128 + 3);
    QVERIFY(hex.startsWith(QStringLiteral("41")));  // 'A' 的 hex，前 64B 即 41 重复
    QVERIFY(hex.endsWith(QStringLiteral("...")));
    QCOMPARE(static_cast<int>(big.payloadLen), 100);
}

// ---- ticket 21 扩展：解析失败产生 SYS 事件行（会话层接线）----

// 已注册客户端发坏帧（非 Magic 字节串）：组帧器计一次魔数错 → SYS 事件行（方向 Sys、
// 注册身份、失败描述）；事件行 msgId/seq/Len/hex 为空（失败帧无可信字段）；全局解析失败计数 +1
void StatsEngineApiIntegrationTest::parseFailureProducesSysLine() {
    QVERIFY(startEngine(defaultServerConfig()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("SYS-A", "SIM", ErrorCode::Ok));
    // 坏帧：首字节 0x4A('J') ≠ Magic 高字节 0xAA → 计一次魔数错；后续无 Magic 起点
    //（"JUNK" 中无 AA55 对），组帧器重同步静默丢弃剩余字节（一次失败计一次）
    const std::vector<uint8_t> junk = {'J', 'U', 'N', 'K'};
    client.sendFrame(junk);
    // SYS 事件行：经消息行通道限速放行（direction=Sys）
    QVERIFY(m_stats->waitForDirection(MessageDirection::Sys, 5000));
    const MessageLineEvent line = m_stats->firstLineOf(MessageDirection::Sys);
    // 方向 + 会话注册身份（SYS 行 sourceClientId 取会话注册 ID，监控页过滤定位坏客户端）
    QCOMPARE(static_cast<int>(line.direction), static_cast<int>(MessageDirection::Sys));
    QCOMPARE(QString::fromStdString(line.sourceClientId), QStringLiteral("SYS-A"));
    // 失败描述（帧结构失败分类：魔数错）
    QVERIFY(QString::fromStdString(line.detail).contains(QStringLiteral("magic")));
    // 事件行字段：消息 ID/序号/Len/hex 恒为空（失败帧无可信字段，展示层省略）
    QCOMPARE(static_cast<int>(line.msgId), 0);
    QCOMPARE(static_cast<int>(line.seq), 0);
    QCOMPARE(static_cast<int>(line.payloadLen), 0);
    QVERIFY(line.payloadHex.empty());
    // 事件时刻有效
    QVERIFY(line.timestampMs > 0);
    // 全局解析失败计数 +1（帧级失败口径，快照随行可读）
    QTRY_VERIFY_WITH_TIMEOUT(m_stats->latest().parseFailures >= 1, 5000);
}
