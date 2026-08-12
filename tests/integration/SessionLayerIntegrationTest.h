/**
 * @file SessionLayerIntegrationTest.h
 * @brief 会话层集成测试：真实 TCP/UDP 客户端全流程（注册/心跳/超时/拒绝/顶替/限连/升级断开/跨线程命令）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QtTest>

#include "engine.h"  // Engine（经公共 API 驱动，spec：测试 seam）

// 会话层集成测试：覆盖 ticket 12 验收清单 12 项——真实 socket 客户端连接引擎，
// 断言网络行为（注册应答/错误报告/断开）与引擎事件输出（会话事件序列）。
// 测试进程内起真 TCP/UDP 服务器（Engine::start + 临时配置目录注入，加速版心跳参数）。
// 入口在 TestMain.cpp 聚合注册。
class SessionLayerIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（日志断言依赖）
    void init();          // 临时配置目录 + 空闲端口探测 + Engine 实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 验收 1：真实 TCP 客户端连接 → 注册成功 → 收到注册应答
    void tcpRegisterReceivesAck();
    // 验收 2：真实 UDP 客户端注册与收发成功（注册应答 + 心跳应答）
    void udpRegisterReceivesAck();
    // 验收 3：心跳周期内存活（应答）；超时先 WARN 再达阈值断开，会话事件序列正确
    void heartbeatAliveWhilePulsing();
    void heartbeatTimeoutWarnsThenKicks();
    // 验收 4：UDP 会话心跳超时被服务器主动回收
    void udpHeartbeatTimeoutReclaimed();
    // 验收 5：未注册会话发业务消息：被拒 + 错误码 6 + 计数，不断开
    void unregisteredBusinessRejected();
    // 验收 6：同 ID 重复注册：新会话顶替旧会话（TCP 旧连接被断开）
    void duplicateRegistrationKicksOld();
    // 验收 7：最大连接数：超限新连接被拒绝（错误码 4），存量会话不受影响
    void maxConnectionsRejected();
    // 验收 8：连续 N 次解析失败（默认 10）升级断开会话；成功一帧清零
    void parseFailureThresholdKicks();
    // 验收 9：CRC 失败断开开关（默认关）行为正确
    void crcFailureKickSwitch();
    // 验收 10：跨线程命令（断开会话）经事件循环投递后生效，无数据竞争
    void kickClientAcrossThreads();
    // 验收 11：server.json 非法（缺字段/类型错）启动失败并给出结构化错误
    void invalidServerConfigFailsStart();
    // 验收 12：端口冲突启动失败并给出结构化错误
    void portConflictFailsStart();

private:
    // 写 server.json（obj 即文件完整内容）并启动引擎；返回 start 结果
    bool startEngine(const QJsonObject& serverConfig);
    // 默认测试配置（加速版心跳：周期 1s / 阈值 4s；验收的 3s/10s 语义由参数化体现）
    QJsonObject defaultServerConfig() const;
    // 写 routes.json（固定组列表 SIM/RADAR/DISPLAY，与默认配置示例一致）
    void writeRoutesConfig() const;
    // 临时配置目录路径（server.json/routes.json 所在）
    QString configDirPath() const;

    QTemporaryDir* m_tempDir = nullptr;           // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;   // 引擎实例（每用例新建，stop 后丢弃）
    quint16 m_tcpPort = 0;                        // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                        // 探测的空闲 UDP 端口（Engine 监听用）
    std::shared_ptr<class TestLogCollector> m_log;      // ZLToolKit 日志收集（WARN 断言）
    std::shared_ptr<class EventCollector> m_events;     // 引擎会话事件收集（事件序列断言）
};
