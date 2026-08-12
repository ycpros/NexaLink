/**
 * @file TxCliIntegrationTest.cpp
 * @brief tx_cli 端到端集成测试实现：QProcess 拉起真实工具进程，经真实服务器验证完整链路
 *        （工具 → 真实服务器 → 路由 → 工具收到目标消息），ticket 16 验收 8 项。
 *
 * 测试方式（spec 好测试定义）：经引擎公共 API 驱动（start/stop/事件订阅），QProcess 运行
 * 真实 tx_cli 进程（与测试同 build 树，探测定位），断言工具 stdout、进程退出码与网络行为。
 *
 * @project NexaLink Server
 */

#include "TxCliIntegrationTest.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStringList>

#include "Util/logger.h"  // ZLToolKit 日志（TestLogCollector 收集断言）

// ---- 测试类实现 ----

// 挂载全局日志收集（Warn 级；与其它集成测试类隔离——各挂各的收集器）
void TxCliIntegrationTest::initTestCase() {
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    m_log = std::make_shared<TestLogCollector>("TestLogCollectorTxCli");
    toolkit::Logger::Instance().add(m_log);
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>());
}

// 每用例初始化：临时配置目录 + 空闲端口探测 + 事件收集器 + 引擎实例
void TxCliIntegrationTest::init() {
    m_tempDir = new QTemporaryDir(QStringLiteral("nexalink-txcli-test-"));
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
void TxCliIntegrationTest::cleanup() {
    m_engine->stop();
    m_engine.reset();
    delete m_tempDir;
    m_tempDir = nullptr;
}

// 默认测试配置（加速版心跳：周期 1s / 阈值 4s；与其它集成测试类一致）
QJsonObject TxCliIntegrationTest::defaultServerConfig() const {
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

// 写 server.json + 测试 routes.json 并启动引擎。
// 组列表 SIM/DISPLAY/AIR（tx_cli 注册分组预检数据源）；规则与工具演示场景同构：
// PositionUpdate(0x1001) AIR→DISPLAY——工具发的位置更新可路由到显示终端
bool TxCliIntegrationTest::startEngine() {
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
    routes.write(QStringLiteral(R"({
        "groups": ["SIM", "DISPLAY", "AIR"],
        "defaultAction": "drop",
        "rules": [
            {"priority": 10, "msgId": "0x1001", "src": "AIR", "targets": ["DISPLAY"]}
        ]
    })").toUtf8());
    routes.close();
    return m_engine->start(configDirPath().toStdString());
}

// 定位 tx_cli 可执行文件：环境变量 NEXALINK_TX_CLI_EXE 优先（CI/部署注入），
// 缺省按 build 树相对路径探测——测试与工具同 build 树：
//   Ninja 单配置：build/tests/ → build/tools/tx_cli/tx_cli.exe
//   VS 多配置：  build/tests/Debug/ → build/tools/tx_cli/Debug/tx_cli.exe
// 不用编译宏注入 $<TARGET_FILE> 的原因：Windows 下生成的反斜杠路径进入 C++ 字符串字面量
// 会被转义破坏（如 \t），探测方案无该坑（ticket 16 调试记录）
QString TxCliIntegrationTest::locateTxCli() {
    const QString env = qEnvironmentVariable("NEXALINK_TX_CLI_EXE");
    if (!env.isEmpty()) {
        return env;
    }
    // 从测试可执行目录上溯到 build 根（多配置生成器 tests/<cfg>/ 多一级）
    QDir base(QCoreApplication::applicationDirPath());
    const QString cfgName = base.dirName();
    if (cfgName == QStringLiteral("Debug") || cfgName == QStringLiteral("Release") ||
        cfgName == QStringLiteral("RelWithDebInfo") || cfgName == QStringLiteral("MinSizeRel")) {
        base.cdUp();
    }
    base.cdUp();  // build/tests → build
    const QString exeName = QStringLiteral("tx_cli.exe");
    // 多配置生成器下工具带配置子目录；单配置直接位于目标目录
    const QStringList candidates = {
        base.filePath(QStringLiteral("tools/tx_cli/") + cfgName + QStringLiteral("/") + exeName),
        base.filePath(QStringLiteral("tools/tx_cli/") + exeName),
    };
    for (const QString& p : candidates) {
        if (QFile::exists(p)) {
            return QDir::cleanPath(p);
        }
    }
    return QString();
}

// 运行 tx_cli 至退出（阻塞；超时中止并返回 false）。
// 合并输出（stdout+stderr）为返回值；ok 输出进程是否正常退出（exit 0）
QString TxCliIntegrationTest::runTxCli(const QStringList& args, int timeoutMs, bool* ok) {
    // 工具定位失败：直接返回错误信息（本函数返回 QString，不走 QVERIFY 宏的 void 分支）
    const QString exe = locateTxCli();
    if (exe.isEmpty()) {
        *ok = false;
        return QStringLiteral("tx_cli not found (set NEXALINK_TX_CLI_EXE or build tree layout)");
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(exe, args);
    if (!proc.waitForStarted(5000)) {
        *ok = false;
        return QStringLiteral("tx_cli failed to start");
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(2000);
        *ok = false;
        return proc.readAllStandardOutput();
    }
    *ok = (proc.exitCode() == 0);
    return proc.readAllStandardOutput();
}

// ---- 验收：工具连接 TCP 注册 + 周期心跳显示应答 ----

// 工具注册（自定义 ID/分组/类型）收到注册应答（结果码 0）；周期心跳显示应答（RTT 行）；
// 断开命令生效（进程正常退出）
void TxCliIntegrationTest::tcpRegisterAndHeartbeat() {
    QVERIFY(startEngine());
    bool ok = false;
    const QString out = runTxCli(
        {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
         "--register", "CLI-A", "AIR", "0",
         "--heartbeat", "2", "--disconnect", "--timeout", "20"},
        25000, &ok);
    // 注册应答（结果码 0 成功）+ 2 次心跳应答（RTT 显示）+ 断开序列。
    // 注意打印格式：应答行形如 "recv 0x0002 RegResponse seq=1 len=11 hex=...: code=0 (ok)"——
    // 断言子串从结果码段起（帧 ID/长度字段不参与匹配）
    QVERIFY(ok);
    QVERIFY2(out.contains("code=0 (ok)"), qPrintable(out));
    QCOMPARE(out.count("HeartbeatAck"), 2);  // 应答行形如 "recv 0x0004 HeartbeatAck..."——帧 ID 前缀不参与匹配
    QVERIFY(out.contains("disconnected"));
    // 服务器侧：会话事件序列（连接 → 断开），注册身份正确
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Connected) == 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Disconnected) == 1, 5000);
}

// ---- 验收：工具连接 UDP 注册 + 心跳 ----

// UDP 客户端（单 datagram = 一帧）：注册应答 + 心跳应答均可达
void TxCliIntegrationTest::udpRegisterAndHeartbeat() {
    QVERIFY(startEngine());
    bool ok = false;
    const QString out = runTxCli(
        {"--udp", QStringLiteral("127.0.0.1:%1").arg(m_udpPort),
         "--register", "CLI-U", "SIM", "2",
         "--heartbeat", "1", "--disconnect", "--timeout", "15"},
        20000, &ok);
    // UDP 会话由首包创建（Connected 事件）——先于工具输出断言：确认注册请求到达服务器
    //（若事件缺失说明 datagram 未达，注册应答等待超时的根因在网络层而非协议层）
    QTRY_VERIFY_WITH_TIMEOUT(m_events->count(SessionEventType::Connected) == 1, 5000);
    QVERIFY2(ok, qPrintable(out));
    QVERIFY2(out.contains("code=0 (ok)"), qPrintable(out));
    QVERIFY2(out.count("HeartbeatAck") == 1, qPrintable(out));  // 帧 ID 前缀不参与匹配（同 TCP 用例）
}

// ---- 验收：工具发送业务消息，经路由被另一客户端收到（目标语义验证）----

// Qt 测试客户端（DISPLAY 组）在线；tx_cli（AIR 组）发送 PositionUpdate(0x1001)——
// 路由规则 AIR→DISPLAY 命中，Qt 客户端收到帧内容与载荷一致
void TxCliIntegrationTest::businessMessageRoutedFromTxCli() {
    QVERIFY(startEngine());
    // 接收方：Qt 客户端注册到 DISPLAY 组（规则目标）
    TcpTestClient receiver;
    QVERIFY(receiver.connectTo(m_tcpPort));
    QVERIFY(receiver.registerClient("DISP-1", "DISPLAY", ErrorCode::Ok));
    // 发送方：tx_cli 注册到 AIR 组并发送 0x1001 载荷 01020304
    bool ok = false;
    const QString out = runTxCli(
        {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
         "--register", "AIR-1", "AIR", "0",
         "--send", "0x1001", "01020304", "--timeout", "15"},
        20000, &ok);
    QVERIFY(ok);
    QVERIFY2(out.contains("sent 0x1001 PositionUpdate"), qPrintable(out));
    // 接收方收到路由投递的帧（内容回显一致）
    Frame frame;
    QVERIFY(receiver.recvFrame(frame, 8000));
    QCOMPARE(frame.header.msgId, kMsgIdPositionUpdate);
    QCOMPARE(QByteArray::fromRawData(reinterpret_cast<const char*>(frame.payload.data()),
                                     static_cast<int>(frame.payload.size())),
             QByteArrayLiteral("\x01\x02\x03\x04"));
}

// ---- 验收：工具在线期间收到路由投递的消息并显示（工具 → 真实服务器 → 路由 → 工具）----

// tx_cli 以 DISPLAY 组注册并保持在线（--heartbeat 3 提供约 9s 窗口）；
// Qt 客户端（AIR 组）发送 PositionUpdate，工具 stdout 显示收到的帧（recv 行）
void TxCliIntegrationTest::businessMessageRoutedToTxCli() {
    QVERIFY(startEngine());
    const QString exe = locateTxCli();
    QVERIFY2(!exe.isEmpty(), "tx_cli not found");
    // 工具进程（接收方）：注册 + 3 次心跳保活窗口
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(exe, {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
                     "--register", "DISP-2", "DISPLAY", "1",
                     "--heartbeat", "3", "--timeout", "20"});
    QVERIFY(proc.waitForStarted(5000));
    // 等待工具注册完成（stdout 出现注册应答行；轮询不阻塞事件循环）
    QString output;
    QElapsedTimer timer;
    timer.start();
    bool registered = false;
    while (timer.elapsed() < 15000) {
        if (proc.waitForReadyRead(200)) {
            output += QString::fromUtf8(proc.readAll());
            if (output.contains("code=0 (ok)")) {
                registered = true;
                break;
            }
        }
    }
    QVERIFY2(registered, qPrintable("tool registration not confirmed: " + output));
    // 发送方：Qt 客户端（AIR 组）发送 PositionUpdate——规则 AIR→DISPLAY 命中工具会话
    TcpTestClient sender;
    QVERIFY(sender.connectTo(m_tcpPort));
    QVERIFY(sender.registerClient("AIR-2", "AIR", ErrorCode::Ok));
    sendBusinessFrame(sender, kMsgIdPositionUpdate, 42, "AABB");
    // 工具 stdout 出现收到的帧行（路由投递成功）。注意工具显示载荷为十六进制
    //（"hex=41414242"，AABB 的 hex 形式），断言匹配 hex 而非原始字节
    bool received = false;
    while (timer.elapsed() < 10000) {
        if (proc.waitForReadyRead(200)) {
            output += QString::fromUtf8(proc.readAll());
            if (output.contains("recv 0x1001 PositionUpdate") && output.contains("41414242")) {
                received = true;
                break;
            }
        }
    }
    QVERIFY2(received, qPrintable("tool did not receive routed frame: " + output));
    // 进程自然退出（3 次心跳后），退出码 0
    QVERIFY(proc.waitForFinished(15000));
    QCOMPARE(proc.exitCode(), 0);
}

// ---- 验收：两个工具实例经服务器路由互通（工具 → 真实服务器 → 路由 → 工具）----

// 工具 A（DISPLAY 组）保活在线；工具 B（AIR 组）发送业务消息（--send）与十六进制原始帧
//（--send-raw，完整帧字节由测试编码）——A 均收到。验收项 3"经路由后其他工具实例可收到"
// 与验收项 4"发送十六进制原始帧（覆盖任意字节场景）"的进程级覆盖
void TxCliIntegrationTest::twoTxCliInstancesExchangeMessage() {
    QVERIFY(startEngine());
    const QString exe = locateTxCli();
    QVERIFY2(!exe.isEmpty(), "tx_cli not found");
    // 工具 A：接收方（DISPLAY 组）注册 + 2 次心跳保活窗口（约 6s 存活期）
    QProcess procA;
    procA.setProcessChannelMode(QProcess::MergedChannels);
    procA.start(exe, {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
                      "--register", "DISP-A", "DISPLAY", "1",
                      "--heartbeat", "2", "--timeout", "15"});
    QVERIFY(procA.waitForStarted(5000));
    // 等待 A 注册完成（stdout 出现注册应答行；轮询不阻塞事件循环）
    QString outA;
    QElapsedTimer timer;
    timer.start();
    bool registered = false;
    while (timer.elapsed() < 15000) {
        if (procA.waitForReadyRead(200)) {
            outA += QString::fromUtf8(procA.readAll());
            if (outA.contains("code=0 (ok)")) {
                registered = true;
                break;
            }
        }
    }
    QVERIFY2(registered, qPrintable("tool A registration not confirmed: " + outA));
    // 工具 B：发送方（AIR 组）——业务消息（载荷 01020304）+ 原始帧（完整帧 hex 由测试编码：
    // 帧头 + 载荷 "FFFF" + CRC，验证 --send-raw 原样下发路径）
    FrameHeader rawHeader;
    rawHeader.ver = kFrameProtocolVersion;
    rawHeader.msgId = kMsgIdPositionUpdate;
    rawHeader.seq = 7;
    const std::vector<uint8_t> rawFrame = encodeFrame(rawHeader, "FFFF");
    QString rawHex;
    for (const uint8_t b : rawFrame) {
        rawHex += QStringLiteral("%1").arg(b, 2, 16, QLatin1Char('0')).toUpper();
    }
    bool okB = false;
    const QString outB = runTxCli(
        {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
         "--register", "AIR-B", "AIR", "0",
         "--send", "0x1001", "01020304",
         "--send-raw", rawHex, "--timeout", "15"},
        20000, &okB);
    QVERIFY2(okB, qPrintable(outB));
    // 工具 A 收到两帧（载荷 hex 形式断言：01020304 / 46464646 = "FFFF"）
    bool receivedSend = false;
    bool receivedRaw = false;
    while (timer.elapsed() < 10000) {
        if (procA.waitForReadyRead(200)) {
            outA += QString::fromUtf8(procA.readAll());
            if (outA.contains("01020304")) {
                receivedSend = true;
            }
            if (outA.contains("46464646")) {
                receivedRaw = true;
            }
            if (receivedSend && receivedRaw) {
                break;
            }
        }
    }
    QVERIFY2(receivedSend, qPrintable("tool A did not receive routed message: " + outA));
    QVERIFY2(receivedRaw, qPrintable("tool A did not receive raw frame: " + outA));
    // A 自然退出（2 次心跳后），退出码 0
    QVERIFY(procA.waitForFinished(15000));
    QCOMPARE(procA.exitCode(), 0);
}

// ---- 验收：工具发送解析失败帧（坏帧），服务器按 spec 丢弃 + 计数 ----

// 坏帧（CRC 错误）经工具发送：服务器丢弃 + 计数（crcFailureKick 默认关不断连），
// 统计快照 parseFailures 累计 +1（spec：解析失败丢弃 + 计数）
void TxCliIntegrationTest::badFrameIncrementsParseFailures() {
    QVERIFY(startEngine());
    // 快照收集（解析失败计数断言数据源；订阅先于启动已完成，快照 1s 一次）
    StatsCollector stats;
    m_engine->addStatsSnapshotCallback([&stats](const nexalink::StatsSnapshot& snap) {
        stats.onSnapshot(snap);
    });
    bool ok = false;
    const QString out = runTxCli(
        {"--tcp", QStringLiteral("127.0.0.1:%1").arg(m_tcpPort),
         "--bad-frame", "--timeout", "10"},
        15000, &ok);
    QVERIFY(ok);
    QVERIFY2(out.contains("sent bad frame (crc corrupted)"), qPrintable(out));
    // 服务器按 spec 处理：丢弃 + 计数（快照可读，未断开会话——crcFailureKick 默认关）
    QVERIFY(stats.waitForSnapshots(2, 5000));
    bool counted = false;
    for (int i = 0; i < 50; ++i) {  // 轮询快照窗口（坏帧计数随下一快照刷新）
        if (stats.latest().parseFailures >= 1) {
            counted = true;
            break;
        }
        QTest::qWait(100);
    }
    QVERIFY(counted);
}

// ---- 验收：用法错误退出码 2（进程级验证解析错误路径）----

void TxCliIntegrationTest::usageErrorExitsWithCodeTwo() {
    const QString exe = locateTxCli();
    QVERIFY2(!exe.isEmpty(), "tx_cli not found");
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(exe, {"--bogus"});
    QVERIFY(proc.waitForStarted(5000));
    QVERIFY(proc.waitForFinished(5000));
    QCOMPARE(proc.exitCode(), 2);
    QVERIFY(proc.readAllStandardOutput().contains("unknown argument"));
}
