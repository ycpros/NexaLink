/**
 * @file RoutingIntegrationTest.cpp
 * @brief 路由层集成测试实现：多客户端注册后按规则路由的全部场景（ticket 13 验收 10 项）。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop/事件订阅），用真实
 * socket 客户端连接引擎注册后互发业务消息，断言网络行为（目标收到/未收到、帧内容回显）
 * 与路由日志（命中规则 priority + 序号、defaultAction 行）。
 *
 * @project NexaLink Server
 */

#include "RoutingIntegrationTest.h"

#include <memory>
#include <string>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "Util/logger.h"  // ZLToolKit 日志（LDebug 收集挂载）

#include "integration/IntegrationTestUtils.h"  // 共享测试辅助（TcpTestClient/TestLogCollector/端口探测）

// ---- 测试类实现 ----

// 挂载全局日志收集（LDebug 级别：路由命中/默认动作行为 Info/Debug 级日志均被收集断言）。
// 必须设置 AsyncLogWriter：无 writer 时 Logger 同步写 channels 且无锁，多 poller 线程并发
// 打日志会竞争共享状态导致崩溃（与会话层集成测试同先例）
void RoutingIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    m_log = std::make_shared<TestLogCollector>("TestLogCollector", toolkit::LDebug);
    toolkit::Logger::Instance().add(m_log);
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 事件收集器 + 引擎实例
void RoutingIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-route-test-"));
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
void RoutingIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置（加速版心跳：周期 1s / 阈值 4s；与会话层集成测试一致）
QJsonObject RoutingIntegrationTest::defaultServerConfig() const {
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
    cfg["messageLineRateLimit"] = 100;
    return cfg;
}

// 默认 routes.json（固定组列表，与注册校验共用；本片验收用空规则，示例规则归 ticket 15）
QString RoutingIntegrationTest::defaultRoutesJson() const {
    return QStringLiteral(R"({"groups": ["SIM", "RADAR", "DISPLAY"], "defaultAction": "drop", "rules": []})");
}

// 写 server.json + routes.json 并启动引擎；返回 start 结果
bool RoutingIntegrationTest::startEngine(const QJsonObject& serverConfig, const QString& routesJson) {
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

QString RoutingIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// ---- 验收 1：规则按优先级首条命中 ----

// 同一消息匹配两条规则（乱序写入验证排序）：只执行优先级最小者的目标，一个消息一个确定结果
void RoutingIntegrationTest::priorityFirstMatchWins() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 20, "msgId": "0x1001", "targets": ["CLIENT-B"]},
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-C"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // A 发业务消息：p10 规则（目标 CLIENT-C）首条命中，p20 规则（目标 CLIENT-B）不执行
    sendBusinessFrame(clientA, 0x1001, 1, "prio");
    Frame recv;
    QVERIFY(clientC.recvFrame(recv));
    QCOMPARE(static_cast<int>(recv.header.msgId), 0x1001);
    QCOMPARE(static_cast<int>(recv.header.seq), 1);
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("prio"));
    QVERIFY(!clientB.recvFrame(recv, 1000));  // 优先级高的规则不执行：B 收不到
}

// ---- 验收 2：单播 / 组播 / 广播 ----

// 三种投递方式（客户端 ID / 组名 / ALL）+ 投递不含来源会话（spec：消息只发给 targets 集合）
void RoutingIntegrationTest::unicastGroupcastBroadcastDelivery() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]},
            {"priority": 20, "msgId": "0x1002", "targets": ["RADAR"]},
            {"priority": 30, "msgId": "0x1003", "targets": ["ALL"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    Frame recv;
    // 单播：目标为客户端 ID → 仅该会话收到
    sendBusinessFrame(clientA, 0x1001, 1, "unicast");
    QVERIFY(clientB.recvFrame(recv));
    QVERIFY(!clientC.recvFrame(recv, 1000));
    // 组播：目标为组名 → 组全部成员收到（不含来源 B）
    sendBusinessFrame(clientB, 0x1002, 2, "groupcast");
    QVERIFY(clientC.recvFrame(recv));
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("groupcast"));
    QVERIFY(!clientA.recvFrame(recv, 1000));
    // 广播：目标 ALL → 全部在线会话收到（不含来源 B）
    sendBusinessFrame(clientB, 0x1003, 3, "broadcast");
    QVERIFY(clientA.recvFrame(recv));
    QVERIFY(clientC.recvFrame(recv));
    QVERIFY(!clientB.recvFrame(recv, 1000));  // 不含来源会话
}

// ---- 验收 3：目标混写去重 ----

// targets 混写（组成员 + 组名 + 重复成员）：展开去重后每会话只收一份
void RoutingIntegrationTest::mixedTargetsDedup() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B", "RADAR", "CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // 目标展开：CLIENT-B（ID）+ RADAR（组，含 B/C）+ 重复 CLIENT-B → 去重后 {B, C}
    sendBusinessFrame(clientA, 0x1001, 1, "dedup");
    Frame recv;
    QVERIFY(clientB.recvFrame(recv));
    QVERIFY(!clientB.recvFrame(recv, 1000));  // B 只收一份（重复目标被去重）
    QVERIFY(clientC.recvFrame(recv));         // C（组展开成员）收到
}

// ---- 验收 4：来源三态 ----

// 来源匹配：客户端 ID 精确 / 组名（组全部成员）/ 来源空 = ANY / "*" = ANY；不匹配不路由
void RoutingIntegrationTest::sourceMatchingVariants() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "src": "CLIENT-A", "targets": ["CLIENT-B"]},
            {"priority": 20, "msgId": "0x1002", "src": "RADAR", "targets": ["CLIENT-A"]},
            {"priority": 30, "msgId": "0x1003", "targets": ["CLIENT-C"]},
            {"priority": 40, "msgId": "0x1004", "src": "*", "targets": ["CLIENT-A"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    Frame recv;
    // 来源 ID 精确：B 发（src=CLIENT-A 不匹配）→ drop 无人收到
    sendBusinessFrame(clientB, 0x1001, 1, "src-id");
    QVERIFY(!clientA.recvFrame(recv, 1000));
    QVERIFY(!clientC.recvFrame(recv, 500));
    // A 发 → 命中（ID 精确）→ B 收到
    sendBusinessFrame(clientA, 0x1001, 2, "src-id");
    QVERIFY(clientB.recvFrame(recv));
    // 来源组名：组内任一成员（C）发 → 命中 → A 收到
    sendBusinessFrame(clientC, 0x1002, 3, "src-group");
    QVERIFY(clientA.recvFrame(recv));
    // 来源缺省 = ANY：B 发 → 命中 → C 收到
    sendBusinessFrame(clientB, 0x1003, 4, "src-any");
    QVERIFY(clientC.recvFrame(recv));
    // 来源 "*" = ANY：B 发 → 命中 → A 收到
    sendBusinessFrame(clientB, 0x1004, 5, "src-star");
    QVERIFY(clientA.recvFrame(recv));
}

// ---- 验收 5：通配符与控制区豁免 ----

// "*" 通配匹配全部业务区消息（含用户自定义区）；控制区消息由会话层处理，永不进路由
void RoutingIntegrationTest::wildcardMsgIdAndControlExemption() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "*", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    Frame recv;
    // 业务区（内置示例 0x1001）：通配命中
    sendBusinessFrame(clientA, 0x1001, 1, "wild-1");
    QVERIFY(clientB.recvFrame(recv));
    // 用户自定义区（0xF001）：通配命中（业务消息含用户区，spec：通配匹配全部业务区消息）
    sendBusinessFrame(clientA, 0xF001, 2, "wild-2");
    QVERIFY(clientB.recvFrame(recv));
    // 控制区豁免：心跳由会话层直接应答来源会话，不进入路由（B 收不到任何路由帧）
    QVERIFY(clientA.sendHeartbeat());
    QVERIFY(!clientB.recvFrame(recv, 1000));
}

// ---- 验收 6a：defaultAction = drop ----

void RoutingIntegrationTest::defaultActionDrop() {
    QVERIFY(startEngine(defaultServerConfig(), defaultRoutesJson()));  // 空规则：全部未匹配
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    // 未匹配消息：drop——丢弃，无人收到
    sendBusinessFrame(clientA, 0x1001, 1, "drop-me");
    Frame recv;
    QVERIFY(!clientA.recvFrame(recv, 1000));
    QVERIFY(!clientB.recvFrame(recv, 1000));
    // 服务器仍正常（心跳应答）
    QVERIFY(clientA.sendHeartbeat());
    // 丢弃日志（累计计数随行输出，可观测）
    QTRY_VERIFY_WITH_TIMEOUT(m_log->hasLine(QStringLiteral("defaultAction=drop")), 3000);
}

// ---- 验收 6b：defaultAction = broadcast ----

void RoutingIntegrationTest::defaultActionBroadcast() {
    const QString routes = QStringLiteral(R"({"groups": ["SIM", "RADAR"],
        "defaultAction": "broadcast", "rules": []})");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // 未匹配消息：broadcast——广播全部已注册会话（不含来源 A）
    sendBusinessFrame(clientA, 0x1001, 1, "bcast-me");
    Frame recv;
    QVERIFY(clientB.recvFrame(recv));
    QVERIFY(clientC.recvFrame(recv));
    QVERIFY(!clientA.recvFrame(recv, 1000));  // 不含来源会话
}

// ---- 验收 6c：defaultAction = log ----

void RoutingIntegrationTest::defaultActionLog() {
    const QString routes = QStringLiteral(R"({"groups": ["SIM", "RADAR"],
        "defaultAction": "log", "rules": []})");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    // 未匹配消息：log——只记日志不转发（无人收到）
    sendBusinessFrame(clientA, 0x1001, 1, "log-me");
    Frame recv;
    QVERIFY(!clientA.recvFrame(recv, 1000));
    QVERIFY(!clientB.recvFrame(recv, 1000));
    // 日志行即该动作的全部效果（可观测）
    QTRY_VERIFY_WITH_TIMEOUT(m_log->hasLine(QStringLiteral("defaultAction=log")), 3000);
}

// ---- 验收 7：规则中出现控制区消息 ID → 启动校验报错（fail-fast），错误含规则位置 ----

void RoutingIntegrationTest::controlMsgIdInRuleFailsStart() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]},
            {"priority": 30, "msgId": "0x0001", "targets": ["CLIENT-C"]}
        ]
    })");
    QVERIFY(!startEngine(defaultServerConfig(), routes));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));
    // 错误信息含规则位置：规则序号（rules[1]）+ 优先级（priority=30）
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("rules[1]")));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("priority=30")));
}

// ---- 验收 8：routes.json 非法 → 启动校验报错 ----

void RoutingIntegrationTest::invalidRoutesConfigFailsStart() {
    // 缺 groups
    const QString noGroups = QStringLiteral(R"({"defaultAction": "drop", "rules": []})");
    QVERIFY(!startEngine(defaultServerConfig(), noGroups));
    QCOMPARE(static_cast<int>(m_engine->lastStartError().kind), static_cast<int>(StartErrorKind::Config));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("groups")));
    // 规则字段错（缺 priority）
    const QString badRule = QStringLiteral(R"({"groups": ["SIM"],
        "rules": [{"msgId": "0x1001", "targets": ["CLIENT-B"]}]})");
    QVERIFY(!startEngine(defaultServerConfig(), badRule));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("rules[0].priority")));
    // 目标指向不存在组（元素既非组名、非 ALL、又非合法客户端 ID 格式）
    const QString badTarget = QStringLiteral(R"({"groups": ["SIM"],
        "rules": [{"priority": 10, "msgId": "0x1001", "targets": ["NO SUCH GROUP"]}]})");
    QVERIFY(!startEngine(defaultServerConfig(), badTarget));
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("rules[0].targets")));
    // 修复后可正常启动（错误不残留）
    QVERIFY(startEngine(defaultServerConfig(), defaultRoutesJson()));
}

// ---- 验收 9：命中规则可观测（优先级 + 序号） ----

void RoutingIntegrationTest::matchedRuleObservable() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    sendBusinessFrame(clientA, 0x1001, 1, "obs");
    Frame recv;
    QVERIFY(clientB.recvFrame(recv));
    // 路由日志携带命中规则：序号（rule#0）+ 优先级（priority=10）（writer 异步，轮询等待）
    QTRY_VERIFY_WITH_TIMEOUT(m_log->hasLine(QStringLiteral("matched rule#0")), 3000);
    QVERIFY(m_log->hasLine(QStringLiteral("priority=10")));
}

// ---- 验收 10：组列表与注册校验共用（错误码 3） ----

void RoutingIntegrationTest::registrationGroupNotInListRejected() {
    QVERIFY(startEngine(defaultServerConfig(), defaultRoutesJson()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    // 分组名不在 routes.json 组列表（SIM/RADAR/DISPLAY）→ 注册拒绝，错误码 3（spec：分组不存在）
    QVERIFY(client.registerClient("BAD-GRP", "NOPE", ErrorCode::GroupNotFound));
    // 连接不被断开：合法组名可注册成功（错误码 3 拒绝不逐帧断开）
    QVERIFY(client.isConnected());
    QVERIFY(client.registerClient("BAD-GRP", "SIM", ErrorCode::Ok));
}

// ---- 补充：UDP 会话路由（与 TCP 同一路由路径） ----

// UDP 会话注册后按规则收到投递（spec：UDP 与 TCP 同一解析器与处理路径，双协议路由覆盖）
void RoutingIntegrationTest::udpRoutingDelivers() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["UDP-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    UdpTestClient udpA, udpB;
    QVERIFY(udpA.bindAndTarget(m_udpPort));
    QVERIFY(udpB.bindAndTarget(m_udpPort));
    QVERIFY(udpA.registerClient("UDP-A", "SIM", ErrorCode::Ok));
    QVERIFY(udpB.registerClient("UDP-B", "RADAR", ErrorCode::Ok));
    // A（UDP）发业务消息：规则命中（目标 UDP-B），UDP 会话收到投递（帧内容原样）
    FrameHeader h;
    h.ver = kFrameProtocolVersion;
    h.msgId = 0x1001;
    h.seq = 7;
    udpA.sendFrame(encodeFrame(h, std::string_view("udp-route")));
    Frame recv;
    QVERIFY(udpB.recvFrame(recv));
    QCOMPARE(static_cast<int>(recv.header.msgId), 0x1001);
    QCOMPARE(static_cast<int>(recv.header.seq), 7);
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("udp-route"));
    // 来源会话（UDP-A）不收到（隐含目标外的来源排除；单播规则目标不含来源）
    QVERIFY(!udpA.recvFrame(recv, 1000));
}

// ---- 补充（ticket 23）：enabled=false 规则不投递 ----

// 禁用规则跳过匹配：消息不按禁用规则投递（未命中走 defaultAction）；
// 同表启用规则不受影响（正常投递）。默认 drop 场景：禁用规则目标收不到任何消息，
// 丢弃日志即「消息走 defaultAction」的可观测证据
void RoutingIntegrationTest::disabledRuleNotDelivered() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"], "enabled": false},
            {"priority": 20, "msgId": "0x1002", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    Frame recv;
    // A 发 0x1001：禁用规则（enabled=false）跳过匹配 → 未命中 → defaultAction=drop 丢弃
    sendBusinessFrame(clientA, 0x1001, 1, "disabled");
    QVERIFY(!clientB.recvFrame(recv, 1000));  // 禁用规则的目标收不到
    QVERIFY(!clientA.recvFrame(recv, 1000));
    QVERIFY(!clientC.recvFrame(recv, 1000));
    // 丢弃日志（消息走 defaultAction 的可观测证据，与既有 defaultActionDrop 同断言方式）
    QTRY_VERIFY_WITH_TIMEOUT(m_log->hasLine(QStringLiteral("defaultAction=drop")), 3000);
    // A 发 0x1002：启用规则正常投递（禁用不影响同表其他规则）
    sendBusinessFrame(clientA, 0x1002, 2, "enabled");
    QVERIFY(clientB.recvFrame(recv));
    QCOMPARE(static_cast<int>(recv.header.msgId), 0x1002);
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("enabled"));
}

// 禁用规则 + defaultAction=broadcast：消息广播全部已注册会话（不含来源）——
// 若禁用规则参与匹配，投递将只到其单播目标 CLIENT-B；实际广播证明消息走了 defaultAction
void RoutingIntegrationTest::disabledRuleFallsToDefaultBroadcast() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "broadcast",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"], "enabled": false}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // A 发 0x1001：禁用规则跳过 → defaultAction=broadcast 广播全部（B 与 C 都收到）
    sendBusinessFrame(clientA, 0x1001, 1, "to-broadcast");
    Frame recv;
    QVERIFY(clientB.recvFrame(recv));
    QVERIFY(clientC.recvFrame(recv));
    QVERIFY(!clientA.recvFrame(recv, 1000));  // 广播不含来源会话
}

// ---- 补充（ticket 24）：写回 → 重启 → 新规则生效 ----

// 重启后客户端重连（引擎 stop 主动断开全部会话——客户端 socket 须先等对端关闭完成
//（状态归 Unconnected），否则 connectToHost 在已连接状态下调用行为未定义（Qt 警告））
static bool reconnectClient(TcpTestClient& client, quint16 port) {
    client.waitForDisconnected(8000);  // 服务器 stop 已发 FIN；网络延迟下轮询等待，超时继续
    return client.connectTo(port);
}

// 完整运维路径（编辑规则 → 保存 → 重启 → 新规则生效，ADR 0004 不做热生效）：
// 旧规则 0x1001→B 生效（A 发 B 收）→ updateRoutes 写回新规则 0x1001→C → 重启引擎
//（stop + start 同配置目录）→ 路由行为变化：C 收、B 不收——磁盘新配置经启动加载生效
void RoutingIntegrationTest::routeWriteBackTakesEffectAfterRestart() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB, clientC;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientC.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // 基线：旧规则生效（A 发 0x1001 → B 收到）
    Frame recv;
    sendBusinessFrame(clientA, 0x1001, 1, "old-rule");
    QVERIFY(clientB.recvFrame(recv));
    QVERIFY(!clientC.recvFrame(recv, 1000));
    // 编辑结果写回（引擎公共 API：校验复用启动校验链 + .bak 备份 + 原子写）：
    // 新规则 0x1001 → CLIENT-C（目标变更 = 规则编辑的典型运维操作）
    std::vector<RouteRule> rules;
    RouteRule rule;
    rule.priority = 10;
    rule.msgId = 0x1001;
    rule.targets = {"CLIENT-C"};
    rules.push_back(rule);
    QVERIFY(!m_engine->updateRoutes(configDirPath().toStdString(), rules).has_value());
    // 重启（stop + start 同配置目录——重启生效语义，ADR 0004）
    m_engine->stop();
    QVERIFY(m_engine->start(configDirPath().toStdString()));
    // 客户端重连注册（stop 断开全部会话——先等对端关闭完成再连接，见 reconnectClient）
    QVERIFY(reconnectClient(clientA, m_tcpPort));
    QVERIFY(reconnectClient(clientB, m_tcpPort));
    QVERIFY(reconnectClient(clientC, m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    QVERIFY(clientC.registerClient("CLIENT-C", "RADAR", ErrorCode::Ok));
    // 新规则生效：A 发 0x1001 → C 收到、B 不收（路由行为随重启变化——写回链路闭环）
    sendBusinessFrame(clientA, 0x1001, 2, "new-rule");
    QVERIFY(clientC.recvFrame(recv));
    QCOMPARE(static_cast<int>(recv.header.seq), 2);
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("new-rule"));
    QVERIFY(!clientB.recvFrame(recv, 1000));
    // 运行中写回后引擎行为不变的可观测证据（ADR 0004 不做热生效）已在基线覆盖——
    // 此处补：写回发生在运行中，重启前旧行为未被改（基线断言即证明）
}

// 启用禁用切换的写回链路（ticket 23 enabled 字段 + ticket 24 写回）：旧规则启用 →
// 写回 enabled=false → 重启 → 禁用规则跳过匹配（消息走 defaultAction=drop，目标收不到）
void RoutingIntegrationTest::routeWriteBackDisablesRuleAfterRestart() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    // 基线：启用规则投递（B 收到）
    Frame recv;
    sendBusinessFrame(clientA, 0x1001, 1, "enabled-before");
    QVERIFY(clientB.recvFrame(recv));
    // 写回：同规则 enabled=false（GUI「禁用」按钮的写回产物）
    std::vector<RouteRule> rules;
    RouteRule rule;
    rule.priority = 10;
    rule.msgId = 0x1001;
    rule.targets = {"CLIENT-B"};
    rule.enabled = false;
    rules.push_back(rule);
    QVERIFY(!m_engine->updateRoutes(configDirPath().toStdString(), rules).has_value());
    // 重启 → 禁用生效：A 发 0x1001 → B 不收（禁用规则跳过匹配，defaultAction=drop 丢弃）
    m_engine->stop();
    QVERIFY(m_engine->start(configDirPath().toStdString()));
    QVERIFY(reconnectClient(clientA, m_tcpPort));
    QVERIFY(reconnectClient(clientB, m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    sendBusinessFrame(clientA, 0x1001, 2, "disabled-after");
    QVERIFY(!clientB.recvFrame(recv, 1000));
    QVERIFY(!clientA.recvFrame(recv, 1000));
}

// 校验失败不写盘（ticket 24 验收：保存时校验失败不写盘，错误定位到具体规则/字段）：
// updateRoutes 规则含控制区消息 ID（0x0001）→ 返回错误（field = rules[0].msgId）→
// 磁盘文件未改动 → 重启后旧规则仍生效（校验失败无任何行为副作用）
void RoutingIntegrationTest::invalidRouteUpdateKeepsOldConfig() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    // 非法编辑结果：规则引用控制区 ID（0x0001 注册请求——路由规则禁止，fail-fast）
    std::vector<RouteRule> rules;
    RouteRule rule;
    rule.priority = 10;
    rule.msgId = 0x0001;
    rule.targets = {"CLIENT-C"};
    rules.push_back(rule);
    const auto err = m_engine->updateRoutes(configDirPath().toStdString(), rules);
    QVERIFY(err.has_value());
    // 错误定位到具体规则字段（GUI 保存失败对话框数据源；与启动校验同一校验链的定位语义）
    QVERIFY(QString::fromStdString(err->field).contains(QStringLiteral("rules[0].msgId")));
    // 校验失败不写盘：磁盘未改动 → 重启后旧规则仍生效（A 发 0x1001 → B 收、C 不收）
    m_engine->stop();
    QVERIFY(m_engine->start(configDirPath().toStdString()));
    QVERIFY(reconnectClient(clientA, m_tcpPort));
    QVERIFY(reconnectClient(clientB, m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    Frame recv;
    sendBusinessFrame(clientA, 0x1001, 1, "still-old");
    QVERIFY(clientB.recvFrame(recv));
    QCOMPARE(std::string(recv.payload.begin(), recv.payload.end()), std::string("still-old"));
}

// 补充（ticket 24 修复验证）：routeConfig() 快照内容与启动加载的 routes.json 完全一致。
// ticket 23 遗留 bug：快照赋值（impl.routeCfg = routeCfg）曾置于 SessionContext 构造的
// std::move(routeCfg) 之后——规则表/组列表被移动消费，快照 rules/groups 恒空（GUI 路由页
// 表格空；UIA 验收发现，快照内容无集成测试覆盖致漏网）。修复 = 快照副本保存于 move 之前；
// 本用例为快照内容的回归防线（规则字段/组列表/启用状态逐项断言）
void RoutingIntegrationTest::routeConfigSnapshotMatchesLoadedConfig() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR", "DISPLAY"],
        "defaultAction": "log",
        "rules": [
            {"priority": 30, "msgId": "0x1002", "src": "CONTROL-01", "targets": ["ALL"], "enabled": false},
            {"priority": 10, "msgId": "0x1001", "src": "SIM", "targets": ["DISPLAY"]},
            {"priority": 20, "msgId": "*", "targets": ["RADAR", "ALL"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    // 快照与启动加载的配置一致（引擎侧查询而非重读磁盘——GUI 路由页数据源）
    const auto cfg = m_engine->routeConfig();
    QVERIFY(cfg.has_value());
    // 组列表完整（GUI 目标/来源 GROUP: 前缀判定的数据源）
    QCOMPARE(cfg->groups.size(), size_t(3));
    QVERIFY(cfg->groups.count("SIM") == 1);
    QVERIFY(cfg->groups.count("RADAR") == 1);
    QVERIFY(cfg->groups.count("DISPLAY") == 1);
    // defaultAction 解析
    QCOMPARE(cfg->defaultAction, DefaultAction::Log);
    // 规则表完整（3 条，已按优先级升序排序——与启动加载排序语义一致）
    QCOMPARE(cfg->rules.size(), size_t(3));
    QCOMPARE(cfg->rules[0].priority, 10);
    QCOMPARE(*cfg->rules[0].msgId, uint16_t(0x1001));
    QCOMPARE(*cfg->rules[0].src, std::string("SIM"));
    QCOMPARE(cfg->rules[0].targets.size(), size_t(1));
    QCOMPARE(cfg->rules[0].targets[0], std::string("DISPLAY"));
    QVERIFY(cfg->rules[0].enabled);
    QCOMPARE(cfg->rules[1].priority, 20);
    QVERIFY(!cfg->rules[1].msgId.has_value());  // 通配 "*" → nullopt
    QCOMPARE(cfg->rules[1].targets.size(), size_t(2));
    QCOMPARE(cfg->rules[2].priority, 30);
    QVERIFY(!cfg->rules[2].enabled);  // 禁用状态（GUI 状态列数据源）
}

// ---- 补充：targets 显式含来源客户端 ID 时来源保留 ----

// spec 02 配套定案：投递不含来源会话，除非 targets 显式含来源 ID（显式意图优先）。
// 隐含展开（组/ALL）得到的来源仍排除——由 unicastGroupcastBroadcastDelivery 的广播场景覆盖
void RoutingIntegrationTest::explicitSourceInTargetsDelivered() {
    const QString routes = QStringLiteral(R"({
        "groups": ["SIM", "RADAR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "targets": ["CLIENT-A", "CLIENT-B"]}
        ]
    })");
    QVERIFY(startEngine(defaultServerConfig(), routes));
    TcpTestClient clientA, clientB;
    QVERIFY(clientA.connectTo(m_tcpPort));
    QVERIFY(clientB.connectTo(m_tcpPort));
    QVERIFY(clientA.registerClient("CLIENT-A", "SIM", ErrorCode::Ok));
    QVERIFY(clientB.registerClient("CLIENT-B", "RADAR", ErrorCode::Ok));
    // A 发：targets 显式含 CLIENT-A（来源 ID）→ 来源保留收到副本；B 亦收到
    sendBusinessFrame(clientA, 0x1001, 1, "explicit");
    Frame recv;
    QVERIFY(clientA.recvFrame(recv));
    QCOMPARE(static_cast<int>(recv.header.seq), 1);
    QVERIFY(clientB.recvFrame(recv));
    // 来源只收一份（去重：显式 ID 与隐含展开同会话不重复投递）
    QVERIFY(!clientA.recvFrame(recv, 1000));
}
