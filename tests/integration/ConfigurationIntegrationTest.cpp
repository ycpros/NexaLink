/**
 * @file ConfigurationIntegrationTest.cpp
 * @brief 配置体系集成测试实现：示例配置开箱即跑 / 配置目录语义（ticket 15 验收）。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop），用真实 socket 连接引擎，
 * 断言网络行为（示例规则路由示例消息）与结构化启动错误。
 *
 * @project NexaLink Server
 */

#include "ConfigurationIntegrationTest.h"

#include <memory>
#include <string>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>

#include "Util/util.h"  // toolkit::exeDir（缺省配置目录断言）

#include "config/ConfigPaths.h"           // configFilePath（与引擎同源的路径拼接）
#include "config/ServerConfig.h"          // ServerConfig（updateServerConfig 入参构造，ticket 25）
#include "integration/IntegrationTestUtils.h"  // 共享测试辅助（TCP 客户端/端口探测/日志收集）
#include "protocol/MessageRegistry.h"     // lookupMessageName（监控显示名称断言）

// 源码 config/ 目录（tests/CMakeLists.txt 编译宏注入；示例配置「开箱即跑」的数据源）
#ifndef NEXALINK_CONFIG_SOURCE_DIR
#error "NEXALINK_CONFIG_SOURCE_DIR 未定义：tests/CMakeLists.txt 应注入源码 config/ 目录"
#endif

// ---- 测试类实现 ----

// 挂载全局日志（ZLToolKit Logger 单例；无 AsyncLogWriter 时多 poller 并发打日志
// 会竞争共享状态崩溃——与既有集成测试同款防御）
void ConfigurationIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 引擎实例
void ConfigurationIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-config-test-"));
    QVERIFY(m_tempDir->isValid());
    m_tcpPort = freeTcpPort();
    m_udpPort = freeUdpPort();
    QVERIFY(m_tcpPort > 0 && m_udpPort > 0);
    m_engine = std::make_unique<Engine>();
}

// 每用例清理：引擎停止（幂等）+ 临时目录销毁
void ConfigurationIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置（探测端口；其余字段与默认 server.json 全字段示例一致）
QJsonObject ConfigurationIntegrationTest::defaultServerConfig() const {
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

// 写 server.json 并启动引擎；返回 start 结果
bool ConfigurationIntegrationTest::startEngine(const QJsonObject& serverConfig) {
    QFile file(configDirPath() + QStringLiteral("/server.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(serverConfig).toJson(QJsonDocument::Indented));
    file.close();
    return m_engine->start(configDirPath().toStdString());
}

// 写 routes.json（固定组列表 SIM + 空规则）并启动引擎（clients.json 用例：不写该文件）
bool ConfigurationIntegrationTest::startEngineSimple() {
    QFile file(configDirPath() + QStringLiteral("/routes.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write("{\"groups\": [\"SIM\"], \"defaultAction\": \"drop\", \"rules\": []}");
    file.close();
    return startEngine(defaultServerConfig());
}

QString ConfigurationIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// 读取源码 config/ 三份示例配置（server.json 仅覆盖端口为探测值），写入临时目录并启动。
// 示例配置形状原样保留：server.json 含 recordMessagePayload/log 段（全字段示例）、
// routes.json 含 3 条示例规则（PositionUpdate AIR→DISPLAY / TrackBatch SENSOR→AIR /
// ControlCommand CONTROL-01→ALL）、clients.json 空模板——正是「开箱即跑」验收的原始素材
bool ConfigurationIntegrationTest::startEngineWithSampleConfig() {
    const QString srcDir = QString::fromUtf8(NEXALINK_CONFIG_SOURCE_DIR);
    const QStringList names = {QStringLiteral("server.json"), QStringLiteral("routes.json"),
                               QStringLiteral("clients.json")};
    for (const QString& name : names) {
        QFile src(srcDir + "/" + name);
        if (!src.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QByteArray content = src.readAll();
        QFile dst(configDirPath() + "/" + name);
        if (!dst.open(QIODevice::WriteOnly)) {
            return false;
        }
        if (name == QStringLiteral("server.json")) {
            // 覆盖监听端口为探测值（示例配置的固定端口 9000/9001 会与真实环境冲突）
            QJsonObject cfg = QJsonDocument::fromJson(content).object();
            cfg["listenAddr"] = QStringLiteral("127.0.0.1");
            cfg["tcpPort"] = m_tcpPort;
            cfg["udpPort"] = m_udpPort;
            dst.write(QJsonDocument(cfg).toJson(QJsonDocument::Indented));
        } else {
            dst.write(content);
        }
        dst.close();
    }
    return m_engine->start(configDirPath().toStdString());
}

// ---- 验收 1：示例配置开箱即跑，示例规则路由示例消息 ----

// 源码 config/ 三份示例配置（仅覆盖端口）直接启动：注册 AIR 组与 DISPLAY 组客户端后，
// 发 PositionUpdate(0x1001) 示例消息，按示例规则 1（src AIR → targets [DISPLAY]）投递
void ConfigurationIntegrationTest::sampleConfigStartsAndRoutes() {
    QVERIFY(startEngineWithSampleConfig());
    // 内置业务示例 ID 表可查询（监控显示名称；spec：内置 ID→名称注册表随示例配置可用）
    QCOMPARE(lookupMessageName(0x1001).value_or(""), "PositionUpdate");
    QCOMPARE(lookupMessageName(0x1002).value_or(""), "ControlCommand");
    QCOMPARE(lookupMessageName(0x2201).value_or(""), "TrackBatch");
    // 示例组列表（AIR/DISPLAY/SENSOR）注册校验生效：AIR 组来源 + DISPLAY 组目标
    TcpTestClient src;
    TcpTestClient dst;
    QVERIFY(src.connectTo(m_tcpPort));
    QVERIFY(dst.connectTo(m_tcpPort));
    QVERIFY(src.registerClient("SIM-01", "AIR", ErrorCode::Ok));
    QVERIFY(dst.registerClient("DISP-01", "DISPLAY", ErrorCode::Ok));
    // SIM-01 发 PositionUpdate(0x1001) → 示例规则 1（AIR→DISPLAY）命中 → DISP-01 收到
    sendBusinessFrame(src, kMsgIdPositionUpdate, 1, "pos-1");
    Frame rx;
    QVERIFY(dst.recvFrame(rx));
    QCOMPARE(rx.header.msgId, kMsgIdPositionUpdate);
    QCOMPARE(rx.header.seq, uint32_t(1));
    // 来源会话不重复收（路由语义：投递不含来源会话）
    QVERIFY(!src.recvFrame(rx, 500));
}

// ---- 验收 2：--config-dir 指向的配置目录三份文件均从该目录加载 ----

// 目录缺失 server.json → 启动失败（结构化错误，文件级原因；证明引擎只从指定目录取配置）
void ConfigurationIntegrationTest::configDirMissingServerJsonFails() {
    // 只写 routes.json（server.json/clients.json 不写）：目录缺 server.json → 启动失败
    QFile file(configDirPath() + QStringLiteral("/routes.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"groups\": [\"SIM\"], \"defaultAction\": \"drop\", \"rules\": []}");
    file.close();
    QVERIFY(!m_engine->start(configDirPath().toStdString()));
    QCOMPARE(m_engine->lastStartError().kind, StartErrorKind::Config);
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("server.json")));
}

// ---- 验收 3：缺省配置目录 = 可执行文件同目录 ----

// start("") 从可执行文件同目录（toolkit::exeDir）加载三份配置：临时写入后启动成功。
// 写 exe 目录是侵入性操作（测试进程独享构建目录），用例结束立即清理；
// 若测试中途崩溃残留配置，由构建目录重建消除（注释记录）
void ConfigurationIntegrationTest::defaultConfigDirIsExeDir() {
    const std::string exeDir = toolkit::exeDir();
    // 三份配置写入 exe 目录（路径经 configFilePath 与引擎同源拼接，端口用探测值）
    const QString serverJson =
        QStringLiteral(R"({"listenAddr": "127.0.0.1", "tcpPort": %1, "udpPort": %2,
            "workerThreads": 0, "maxConnections": 64, "heartbeatIntervalSec": 1,
            "heartbeatTimeoutSec": 4, "maxPacketBytes": 8388608, "crcFailureKick": false,
            "parseFailureKickThreshold": 10, "messageLineRateLimit": 100})")
            .arg(m_tcpPort)
            .arg(m_udpPort);
    const QString routesJson = QStringLiteral(R"({"groups": ["SIM"], "defaultAction": "drop", "rules": []})");
    const QString clientsJson = QStringLiteral("{}");
    // 清理守卫：用例结束（含断言失败提前返回）删除三份残留配置
    const auto cleanup = qScopeGuard([&]() {
        QFile::remove(QString::fromStdString(configFilePath(exeDir, "server.json")));
        QFile::remove(QString::fromStdString(configFilePath(exeDir, "routes.json")));
        QFile::remove(QString::fromStdString(configFilePath(exeDir, "clients.json")));
    });
    QFile server(QString::fromStdString(configFilePath(exeDir, "server.json")));
    QVERIFY(server.open(QIODevice::WriteOnly));
    server.write(serverJson.toUtf8());
    server.close();
    QFile routes(QString::fromStdString(configFilePath(exeDir, "routes.json")));
    QVERIFY(routes.open(QIODevice::WriteOnly));
    routes.write(routesJson.toUtf8());
    routes.close();
    QFile clients(QString::fromStdString(configFilePath(exeDir, "clients.json")));
    QVERIFY(clients.open(QIODevice::WriteOnly));
    clients.write(clientsJson.toUtf8());
    clients.close();
    // 缺省配置目录生效：start("") 从 exe 目录加载三份配置并启动监听
    QVERIFY(m_engine->start(""));
}

// ---- 验收 4：clients.json 可选（缺失正常启动；非法 fail-fast）----

// clients.json 缺失 → 正常启动（可选元数据，spec：MVP 允许空）
void ConfigurationIntegrationTest::clientsMissingStillStarts() {
    QVERIFY(startEngineSimple());
}

// clients.json 非法（顶层数组）→ 启动失败，结构化错误含文件前缀与字段（配置错误纪律）
void ConfigurationIntegrationTest::invalidClientsJsonFailsStart() {
    QFile file(configDirPath() + QStringLiteral("/clients.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[\"SIM-001\"]");
    file.close();
    QVERIFY(!startEngineSimple());
    QCOMPARE(m_engine->lastStartError().kind, StartErrorKind::Config);
    QVERIFY(QString::fromStdString(m_engine->lastStartError().message).contains(QStringLiteral("clients.json")));
}

// ---- 验收 5（ticket 25）：写回 → 重启 → 新配置生效 ----

// 构造服务器配置（探测端口 + 心跳加速——与 defaultServerConfig() 同口径，供 updateServerConfig 入参）
static ServerConfig testServerConfig(quint16 tcpPort, quint16 udpPort,
                                     uint32_t intervalSec = 1, uint32_t timeoutSec = 4) {
    ServerConfig cfg;
    cfg.listenAddr = "127.0.0.1";
    cfg.tcpPort = tcpPort;
    cfg.udpPort = udpPort;
    cfg.workerThreads = 0;
    cfg.maxConnections = 64;
    cfg.heartbeatIntervalSec = intervalSec;
    cfg.heartbeatTimeoutSec = timeoutSec;
    cfg.maxPacketBytes = 8388608;
    cfg.crcFailureKick = false;
    cfg.parseFailureKickThreshold = 10;
    cfg.messageLineRateLimit = 100;
    return cfg;
}

// 完整运维路径（改配置 → 保存 → 重启 → 新配置生效，ADR 0004 不做热生效）：
// 旧端口监听（TCP + UDP）→ updateServerConfig 写回新端口 → 运行中旧端口仍监听、
// 新端口未监听（写回不热生效的可观测证据）→ 重启引擎 → 新端口监听（TCP 连接 +
// UDP 注册应答）、旧端口不再监听——磁盘新配置经启动加载生效
void ConfigurationIntegrationTest::serverConfigWriteBackTakesEffectAfterRestart() {
    QVERIFY(startEngineSimple());  // 旧端口 m_tcpPort/m_udpPort 监听 + routes.json(SIM 组)
    // 基线：旧端口可连接（TCP）
    {
        TcpTestClient probe;
        QVERIFY(probe.connectTo(m_tcpPort));
    }
    // 探测新端口（与旧端口不同——空闲端口探测竞态极小，防御性循环排除重号）
    quint16 newTcp = freeTcpPort();
    quint16 newUdp = freeUdpPort();
    while (newTcp == m_tcpPort) {
        newTcp = freeTcpPort();
    }
    while (newUdp == m_udpPort) {
        newUdp = freeUdpPort();
    }
    // 写回新端口（运行中保存——允许，不阻止；「重启后生效」语义弥合）
    QVERIFY(!m_engine->updateServerConfig(configDirPath().toStdString(),
                                          testServerConfig(newTcp, newUdp)).has_value());
    // 运行中不做热生效（ADR 0004）：旧端口仍监听 + 新端口未监听
    {
        TcpTestClient oldPort;
        QVERIFY(oldPort.connectTo(m_tcpPort));  // 旧端口监听未变
        TcpTestClient newPort;
        QVERIFY(!newPort.connectTo(newTcp, 1000));  // 新端口未监听（写回不热生效）
    }
    // 重启（stop + start 同配置目录——重启生效语义，ADR 0004）
    m_engine->stop();
    QVERIFY(m_engine->start(configDirPath().toStdString()));
    // 新配置生效：新端口监听（TCP 连接建立）、旧端口不再监听（连接被拒）
    {
        TcpTestClient newPort;
        QVERIFY(newPort.connectTo(newTcp));
        TcpTestClient oldPort;
        QVERIFY(!oldPort.connectTo(m_tcpPort, 1000));
    }
    // UDP 端口同断言（注册应答 = 监听中；无监听 → 无应答超时）
    {
        UdpTestClient newUdpClient;
        QVERIFY(newUdpClient.bindAndTarget(newUdp));
        QVERIFY(newUdpClient.registerClient("UDP-01", "SIM", ErrorCode::Ok));
        UdpTestClient oldUdpClient;
        QVERIFY(oldUdpClient.bindAndTarget(m_udpPort));
        QVERIFY(!oldUdpClient.registerClient("UDP-02", "SIM", ErrorCode::Ok));
    }
}

// 校验失败不写盘（ticket 25 验收：保存时校验失败不写盘，错误定位到具体字段）：
// 断线阈值 < 心跳周期（跨字段校验）→ 返回错误（field = heartbeatTimeoutSec）→
// 磁盘文件未改动 → 重启后旧配置仍生效（旧端口监听 + 心跳应答正常——无任何行为副作用）
void ConfigurationIntegrationTest::invalidServerConfigUpdateKeepsOldConfig() {
    QVERIFY(startEngineSimple());
    // 非法配置：断线阈值 2s < 心跳周期 10s——一过周期即超时，心跳机制失效（校验链跨字段）
    const auto err = m_engine->updateServerConfig(
        configDirPath().toStdString(), testServerConfig(m_tcpPort, m_udpPort, 10, 2));
    QVERIFY(err.has_value());
    // 错误定位到具体字段（与启动校验同一校验链——GUI 保存失败对话框 + 表单标红数据源；
    // reason 引用对侧字段名 heartbeatIntervalSec，定位语义与校验链一致）
    QCOMPARE(QString::fromStdString(err->field), QStringLiteral("heartbeatTimeoutSec"));
    QVERIFY(QString::fromStdString(err->reason).contains(QStringLiteral("heartbeatIntervalSec")));
    // 校验失败不写盘：磁盘未改动 → 重启后旧配置仍生效（旧端口监听 + 心跳应答正常）
    m_engine->stop();
    QVERIFY(m_engine->start(configDirPath().toStdString()));
    TcpTestClient client;
    QVERIFY(client.connectTo(m_tcpPort));
    QVERIFY(client.registerClient("SIM-01", "SIM", ErrorCode::Ok));
    QVERIFY(client.sendHeartbeat());  // 旧配置（心跳 1s/阈值 4s）正常应答
}
