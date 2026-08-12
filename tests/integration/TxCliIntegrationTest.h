/**
 * @file TxCliIntegrationTest.h
 * @brief tx_cli 端到端集成测试：QProcess 拉起真实工具进程，经真实服务器验证完整链路
 *        （工具 → 服务器 → 路由 → 工具），ticket 16 验收。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include "engine.h"  // Engine / StatsSnapshot（经公共 API 驱动，spec：测试 seam）

#include "integration/IntegrationTestUtils.h"  // 共享测试辅助（TcpTestClient/EventCollector/端口探测）
#include "integration/StatsEngineApiIntegrationTest.h"  // StatsCollector（统计快照收集，坏帧计数断言）

// tx_cli 端到端集成测试类：进程级验证（spec 好测试定义——真 TCP/UDP socket +
// 真实工具进程，断言工具 stdout 与网络行为；工具与引擎的端到端链路）。
// 测试项：TCP/UDP 注册 + 心跳应答、业务消息双向路由（工具→Qt 客户端 / Qt 客户端→工具）、
// 坏帧解析失败计数、用法错误退出码。
class TxCliIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    // 挂载全局日志收集（Warn 级；与其它集成测试类隔离）
    void initTestCase();
    // 每用例初始化：临时配置目录 + 空闲端口 + 事件收集 + 引擎实例
    void init();
    // 每用例清理：引擎停止（幂等）+ 临时目录销毁
    void cleanup();

    // ---- 验收项测试 ----

    // 工具可连接 TCP 服务器并注册（自定义 ID/分组/类型），收到注册应答；周期心跳显示应答
    void tcpRegisterAndHeartbeat();
    // 工具可连接 UDP 服务器并注册 + 心跳（UDP 单 datagram = 一帧）
    void udpRegisterAndHeartbeat();
    // 工具发送指定消息 ID 的业务消息，经路由被另一客户端收到（目标语义验证）
    void businessMessageRoutedFromTxCli();
    // 工具在线期间收到路由投递的业务消息并在输出中显示（工具 → 真实服务器 → 路由 → 工具）
    void businessMessageRoutedToTxCli();
    // 两个工具实例互通：工具 A 保活在线，工具 B 发送业务消息 + 十六进制原始帧，A 均收到
    //（验收项 3 的"其他工具实例可收到"与验收项 4"发送十六进制原始帧"的进程级覆盖）
    void twoTxCliInstancesExchangeMessage();
    // 工具发送解析失败帧（坏帧），服务器按 spec 丢弃 + 计数（统计快照可读）
    void badFrameIncrementsParseFailures();
    // 用法错误退出码 2（进程级验证解析错误路径）
    void usageErrorExitsWithCodeTwo();

private:
    // 定位 tx_cli 可执行文件：优先环境变量 NEXALINK_TX_CLI_EXE（CI/部署注入），
    // 缺省按 build 树相对路径探测（测试与工具同 build 树：tests/<cfg>/ → tools/tx_cli/<cfg>/）。
    // 不用编译宏注入 $<TARGET_FILE>：Windows 反斜杠路径进 C++ 字符串字面量被转义破坏（ticket 16 调试记录）
    static QString locateTxCli();

    // 运行 tx_cli 至退出（阻塞；超时中止并返回 false）。
    // args: 工具参数（不含可执行路径）；timeoutMs: 进程等待上限。
    // 返回合并输出（stdout+stderr）；ok 输出进程正常退出（exit 0）
    QString runTxCli(const QStringList& args, int timeoutMs, bool* ok);

    // 写 server.json + 测试 routes.json 并启动引擎（组 SIM/DISPLAY/AIR + PositionUpdate 规则
    // AIR→DISPLAY——与工具演示场景同构；心跳加速参数化与其它集成测试一致）
    bool startEngine();

    // 默认测试配置（加速版心跳：周期 1s / 阈值 4s；与其它集成测试类一致）
    QJsonObject defaultServerConfig() const;

    QString configDirPath() const { return m_tempDir->path(); }

    QTemporaryDir* m_tempDir = nullptr;     // 临时配置目录（每用例新建）
    quint16 m_tcpPort = 0;                  // 引擎 TCP 端口（空闲端口探测）
    quint16 m_udpPort = 0;                  // 引擎 UDP 端口
    std::unique_ptr<Engine> m_engine;       // 引擎实例（经公共 API 驱动）
    std::shared_ptr<EventCollector> m_events;  // 会话事件收集（连接/断开断言）
    std::shared_ptr<TestLogCollector> m_log;   // 日志收集（initTestCase 挂载；Warn 级）
};
