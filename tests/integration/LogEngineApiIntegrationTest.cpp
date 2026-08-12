/**
 * @file LogEngineApiIntegrationTest.cpp
 * @brief 引擎日志通道集成测试实现（ticket 18 验收 7 功能面）。
 *
 * @project NexaLink Server
 */

#include "LogEngineApiIntegrationTest.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "Util/logger.h"  // ZLToolKit 日志（AsyncLogWriter 挂载 + 测试线程打日志宏触发通道）

#include "integration/IntegrationTestUtils.h"  // freeTcpPort / freeUdpPort（端口探测）

// ---- 测试类实现 ----

// 挂载全局日志（AsyncLogWriter：多 poller 并发打日志安全——测试线程与引擎线程共用 Logger）
void LogEngineApiIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 日志收集器 + 引擎实例 + 日志行订阅
//（Engine 构造即挂载 GUI 日志通道——订阅先于启动登记，启动日志不遗漏）
void LogEngineApiIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-log-test-"));
    QVERIFY(m_tempDir->isValid());
    m_tcpPort = freeTcpPort();
    m_udpPort = freeUdpPort();
    QVERIFY(m_tcpPort > 0 && m_udpPort > 0);
    m_log = std::make_shared<LogLineCollector>();
    m_engine = std::make_unique<Engine>();
    m_engine->addLogLineCallback([this](const std::vector<LogLineEvent>& lines) {
        m_log->onLines(lines);
    });
}

// 每用例清理：引擎停止（幂等）+ 临时目录销毁
void LogEngineApiIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置（同其它集成测试类；log 段不写——文件通道按默认级别 info 创建，
// 与日志回调断言无关，仅验证通道不干扰引擎启停）
QJsonObject LogEngineApiIntegrationTest::defaultServerConfig() const {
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

// 写 server.json + routes.json（空规则）并启动引擎
bool LogEngineApiIntegrationTest::startEngine() {
    QFile server(configDirPath() + QStringLiteral("/server.json"));
    if (!server.open(QIODevice::WriteOnly)) {
        return false;
    }
    server.write(QJsonDocument(defaultServerConfig()).toJson(QJsonDocument::Indented));
    server.close();
    QFile routes(configDirPath() + QStringLiteral("/routes.json"));
    if (!routes.open(QIODevice::WriteOnly)) {
        return false;
    }
    routes.write("{\"groups\": [\"SIM\"], \"defaultAction\": \"drop\", \"rules\": []}");
    routes.close();
    return m_engine->start(configDirPath().toStdString());
}

QString LogEngineApiIntegrationTest::configDirPath() const {
    return m_tempDir->path();
}

// ---- 用例 1：引擎日志流进批量回调（启动/停止日志随引擎生命周期到达界面流）----

// start 的「listening」行（Info）与 stop 的「stopped」行均经批量回调到达——
// flush 任务跨 start/stop 存活（stop 后的引擎日志仍可分发到界面，ticket 18 日志页数据源）
void LogEngineApiIntegrationTest::engineLogsFlowIntoCallback() {
    QVERIFY(startEngine());
    // 启动日志（Info 级别；引擎 start 内 InfoL 输出，100ms 聚合窗口批量回调）
    QVERIFY(m_log->waitForLine(QStringLiteral("listening"), static_cast<int>(LogLevel::Info)));
    QVERIFY(m_log->waitForLine(QStringLiteral("tcp"), static_cast<int>(LogLevel::Info)));
    // 停止日志（stop 后 flush 任务仍存活——通道跨 start/stop，引擎停止日志不滞留）
    m_engine->stop();
    QVERIFY(m_log->waitForLine(QStringLiteral("stopped"), static_cast<int>(LogLevel::Info)));
    // 行内容为格式化完整行（含时间/级别/来源——通道 format 产物，日志页直接展示）
    QVERIFY(m_log->count() >= 2);
}

// ---- 用例 2：级别映射正确（Info/Warn/Error 日志宏 → 回调级别一一对应）----

void LogEngineApiIntegrationTest::logLevelsMappedCorrectly() {
    QVERIFY(startEngine());
    // 测试线程打全局日志宏（与引擎共用 Logger 单例）→ GUI 通道收编 → 批量回调
    InfoL << "nexalink-log-test-info";
    WarnL << "nexalink-log-test-warn";
    ErrorL << "nexalink-log-test-error";
    // 级别映射（enum 数值对应 ZLToolKit 级别，engine.h 注释）+ 文本原样到达
    QVERIFY(m_log->waitForLine(QStringLiteral("nexalink-log-test-info"),
                               static_cast<int>(LogLevel::Info)));
    QVERIFY(m_log->waitForLine(QStringLiteral("nexalink-log-test-warn"),
                               static_cast<int>(LogLevel::Warn)));
    QVERIFY(m_log->waitForLine(QStringLiteral("nexalink-log-test-error"),
                               static_cast<int>(LogLevel::Error)));
}

// ---- 用例 3：订阅生命周期安全（清空停止投递、恢复继续；无订阅者时大量日志不阻塞不崩溃）----

void LogEngineApiIntegrationTest::clearCallbacksStopsAndResumes() {
    QVERIFY(startEngine());
    m_log->clear();
    // 清空订阅：回调不再触达（日志仍入引擎通道缓冲，无订阅者 = 消费即弃）
    m_engine->clearLogLineCallbacks();
    InfoL << "nexalink-log-test-before-clear";
    QTest::qWait(300);  // 覆盖 2-3 个聚合窗口：若回调未清空此时必已到达
    QCOMPARE(m_log->count(), 0);
    // 无订阅者时大量日志不阻塞不崩溃（缓冲限频路径被触发，通道不因无消费者停滞）
    for (int i = 0; i < 500; ++i) {
        InfoL << "nexalink-log-test-burst-" << i;
    }
    QTest::qWait(200);
    // 重新订阅：恢复投递（新日志经聚合窗口到达）
    m_engine->addLogLineCallback([this](const std::vector<LogLineEvent>& lines) {
        m_log->onLines(lines);
    });
    InfoL << "nexalink-log-test-after-resume";
    QVERIFY(m_log->waitForLine(QStringLiteral("nexalink-log-test-after-resume"),
                               static_cast<int>(LogLevel::Info)));
}
