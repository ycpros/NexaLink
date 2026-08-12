/**
 * @file PayloadRecordingIntegrationTest.h
 * @brief 报文记录与导出集成测试（ticket 22 验收）：开关关闭不记录、开启后环形缓冲
 * 按会话 500/全局 10000 上限滚动、字段完整；导出 API 按过滤条件（会话/消息 ID/方向）过滤正确。
 *
 * @project NexaLink Server
 */

#pragma once

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QtTest>

#include "engine.h"  // Engine / RecordedMessage / RecordFilter（经公共 API 驱动，spec：测试 seam）

// 报文记录与导出集成测试：覆盖 ticket 22 验收清单——开关关闭不记录（导出为空）/
// 开启后环形缓冲字段完整 + 每会话 500 上限滚动 / 全局 10000 上限滚动 /
// 导出 API 过滤条件（会话/消息 ID/方向）正确。测试进程内起真 TCP 服务器（Engine::start +
// 临时配置目录），真实 socket 客户端驱动流量；完成信号用统计快照的消息行计数
//（sent + dropped = 每条业务消息一行尝试，累计可达），导出用同步回调式 API 直接断言。
// 入口在 TestMain.cpp 聚合注册。
class PayloadRecordingIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（AsyncLogWriter，多 poller 并发日志安全）
    void init();          // 临时配置目录 + 空闲端口 + 引擎实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 验收 1a：开关关闭（recordMessagePayload 缺省 false）不记录——发业务消息后导出为空
    void recordingDisabledByDefault();
    // 验收 1b：开启后字段完整 + 每会话 500 上限滚动（520 条 → 500 条，最旧被滚动、最新保留）
    void recordingEnabledFieldsCompleteAndPerSessionRolls();
    // 验收 1c：全局 10000 上限滚动（26 会话 × 450 条 = 11700 → 10000，最旧被滚动）
    void recordingGlobalCapRolls();
    // 验收 2：导出 API 按过滤条件（会话/消息 ID/方向）返回缓冲快照，过滤正确
    void exportFiltersBySessionMsgIdDirection();

private:
    // 默认测试配置（加速版心跳：周期 1s / 阈值 30s——本类用例不做心跳超时断言；
    // recordPayload 参数化：报文记录开关，缺省关）
    QJsonObject defaultServerConfig(bool recordPayload = false) const;
    // 写 server.json + routes.json 并启动引擎（routes 缺省空规则 + defaultAction=drop）
    bool startEngine(const QJsonObject& serverConfig,
                     const QString& routesJson = QStringLiteral(
                         R"({"groups": ["SIM", "RADAR", "DISPLAY"], "defaultAction": "drop", "rules": []})"));
    // 临时配置目录路径
    QString configDirPath() const;
    // 统计快照收集（管理 poller 回调写入，测试线程读取；QMutex 保护）
    void onSnapshot(const nexalink::StatsSnapshot& snap);
    // 最近一次统计快照（完成信号数据源：消息行 sent+dropped 累计；无快照返回默认构造）
    nexalink::StatsSnapshot latestSnapshot() const;
    // 同步导出（回调式 API 在调用线程同步回调——直接捕获快照返回）
    std::vector<nexalink::RecordedMessage> exportAll() const;
    // 等待消息行计数（sent + dropped）达到 total（累计可达——完成信号：
    // 全部业务消息已处理完，记录先于消息行写入，此后导出快照稳定）
    bool waitForLineTotal(int total, int timeoutMs = 30000) const;
    // 等待导出快照满足谓词（轮询——TX 记录经目标 poller 异步投递，完成晚于消息行）
    bool waitForExport(const std::function<bool(const std::vector<nexalink::RecordedMessage>&)>& pred,
                       int timeoutMs = 10000) const;
    // 期望完整帧 hex（重编码线上帧：帧头 + 载荷 + CRC；与引擎记录口径一致）
    static QString expectedFrameHex(uint16_t msgId, uint32_t seq, std::string_view payload);

    QTemporaryDir* m_tempDir = nullptr;                  // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;          // 引擎实例（每用例新建，stop 后丢弃）
    quint16 m_tcpPort = 0;                               // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                               // 探测的空闲 UDP 端口（Engine 监听用）
    mutable QMutex m_snapMutex;                          // 保护 m_latestSnap（回调线程写入，测试线程读取）
    nexalink::StatsSnapshot m_latestSnap;                // 最近一次统计快照（完成信号数据源）
};
