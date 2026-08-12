/**
 * @file StatsEngineApiIntegrationTest.h
 * @brief 统计与引擎公共 API 集成测试：快照/限速/延迟/生命周期/启动错误（ticket 14 验收）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QMutex>
#include <QMutexLocker>
#include <QStringList>
#include <QtTest>

#include "engine.h"  // Engine / StatsSnapshot / MessageLineEvent（经公共 API 驱动，spec：测试 seam）

// 统计快照与消息行收集：引擎回调（管理 poller / 会话 poller 线程）入队，测试线程查询。
// 线程安全：QMutex 保护——回调线程写入，测试线程读取；waitFor 轮询等待（QTest::qWait 让步事件循环）
class StatsCollector {
public:
    // 统计快照回调（管理 poller 线程调用）
    void onSnapshot(const nexalink::StatsSnapshot& snap) {
        QMutexLocker lock(&m_mutex);
        m_snapshots.append(snap);
    }

    // 消息行回调（会话 poller 线程调用；限速放行后触发）
    void onLine(const nexalink::MessageLineEvent& line) {
        QMutexLocker lock(&m_mutex);
        ++m_lineCount;
        if (m_lines.size() < 64) {  // 只保留前 64 行用于内容断言（防长时间用例内存增长）
            m_lines.append(line);
        }
    }

    // 已收到的快照数量（等待/断言用）
    int snapshotCount() const {
        QMutexLocker lock(&m_mutex);
        return m_snapshots.size();
    }

    // 最近一次快照（无快照返回默认构造）
    nexalink::StatsSnapshot latest() const {
        QMutexLocker lock(&m_mutex);
        return m_snapshots.isEmpty() ? nexalink::StatsSnapshot{} : m_snapshots.last();
    }

    // 已收到的消息行数量（限速放行数）
    int lineCount() const {
        QMutexLocker lock(&m_mutex);
        return m_lineCount;
    }

    // 首次收到的消息行（无则返回默认构造；内容断言用）
    nexalink::MessageLineEvent firstLine() const {
        QMutexLocker lock(&m_mutex);
        return m_lines.isEmpty() ? nexalink::MessageLineEvent{} : m_lines.first();
    }

    // 按到达顺序取第 index 条消息行（越界返回默认构造；顺序断言用——同 poller 串行处理，
    // 消息行顺序与发送顺序一致）
    nexalink::MessageLineEvent lineAt(int index) const {
        QMutexLocker lock(&m_mutex);
        return (index >= 0 && index < m_lines.size()) ? m_lines.at(index)
                                                      : nexalink::MessageLineEvent{};
    }

    // 指定方向的首条消息行（无则返回默认构造；方向过滤断言用，ticket 21）
    nexalink::MessageLineEvent firstLineOf(nexalink::MessageDirection dir) const {
        QMutexLocker lock(&m_mutex);
        for (const auto& line : m_lines) {
            if (line.direction == dir) {
                return line;
            }
        }
        return nexalink::MessageLineEvent{};
    }

    // 是否已出现指定方向的消息行（waitForDirection 轮询判定）
    bool hasDirection(nexalink::MessageDirection dir) const {
        QMutexLocker lock(&m_mutex);
        for (const auto& line : m_lines) {
            if (line.direction == dir) {
                return true;
            }
        }
        return false;
    }

    // 等待指定方向消息行出现（轮询，timeoutMs 上限；失败返回 false，ticket 21 SYS 行断言用）
    bool waitForDirection(nexalink::MessageDirection dir, int timeoutMs = 8000) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            if (hasDirection(dir)) {
                return true;
            }
            QTest::qWait(50);
        }
        return hasDirection(dir);
    }

    // 等待快照数量达到 n（轮询，timeoutMs 上限；失败返回 false）
    bool waitForSnapshots(int n, int timeoutMs = 8000) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            if (snapshotCount() >= n) {
                return true;
            }
            QTest::qWait(50);
        }
        return snapshotCount() >= n;
    }

private:
    mutable QMutex m_mutex;                 // 保护以下成员（回调线程写入，测试线程读取）
    QList<nexalink::StatsSnapshot> m_snapshots;       // 已收集的统计快照（按到达顺序）
    QList<nexalink::MessageLineEvent> m_lines;        // 已收集的消息行（前 64 行，内容断言用）
    int m_lineCount = 0;                    // 已收到的消息行总数（限速放行累计）
};

// 统计与引擎公共 API 集成测试：覆盖 ticket 14 验收清单——快照每秒产生且字段与真实流量一致 /
// 会话统计累计与断开释放 / 消息行限速（阈值可配）丢弃并计数 / 处理延迟窗口量纲 / 停止幂等
// 多次启停 / 按 ID 断开会话生效（会话层测试已覆盖，本类验证统计侧）/ 启动错误三分类 /
// 回调跨线程安全。测试进程内起真 TCP 服务器（Engine::start + 临时配置目录），真实 socket 客户端
// 驱动流量，断言引擎事件输出（spec：好测试——经引擎公共 API 驱动）。入口在 TestMain.cpp 聚合注册。
class StatsEngineApiIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（AsyncLogWriter，多 poller 并发日志安全）
    void init();          // 临时配置目录 + 空闲端口探测 + 事件/统计收集器 + 引擎实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 验收 1：快照每秒产生，字段（rx/tx 速率、消息吞吐、在线数）与真实流量一致
    void snapshotFlowsEverySecondAndMatchesTraffic();
    // 验收 5：会话统计累计正确（确定性字节/消息差值），断开后释放（行消失、在线数归零）
    void sessionStatsCumulativeAndReleased();
    // 验收 4：消息行限速——超过阈值（可配）丢弃并计数，计数随快照可读
    void messageLineThrottledWithConfigurableLimit();
    // 验收 3：引擎处理延迟指标——平均/最大随快照输出，量纲正确（微秒）
    void latencyMetricsWindowed();
    // 验收 6：引擎停止幂等——重复调用不崩溃，多次启停循环后快照与收发正常
    void stopIdempotentAcrossCycles();
    // 验收 8（补全）：启动错误结构化返回——重复启动返回初始化错误（Init），原运行不受影响
    void doubleStartReturnsInitError();
    // 验收 9：统计与事件回调从非引擎线程安全调用（订阅/清空跨线程，快照持续流动）
    void callbackLifecycleAcrossThreads();

    // ticket 18 扩展：快照行身份/时序字段（协议/分组/连接时长/最后心跳，客户端管理页列数据源）
    void snapshotRowCarriesIdentityAndTiming();
    // ticket 18 扩展：会话事件携带协议字段（TCP/UDP，客户端管理页占位行协议列数据源）
    void sessionEventCarriesProtocol();

    // ticket 20 扩展：快照行携带 clientType（注册载荷类型原样；未注册会话为未知哨兵）
    void snapshotRowCarriesClientType();
    // ticket 20 扩展：会话事件携带 clientType（Connected 未注册为未知；断开事件携带注册类型）
    void sessionEventCarriesClientType();

    // ticket 21 扩展：消息行事件携带 direction/timestampMs/Len/截断 hex（+ 省略标记）
    void messageLineCarriesDirectionTimestampAndTruncatedHex();
    // ticket 21 扩展：解析失败产生 SYS 事件行（会话层接线，含注册身份与失败描述）
    void parseFailureProducesSysLine();

private:
    // 默认测试配置（加速版心跳：周期 1s / 阈值 4s；消息行限速可参数化覆盖）
    QJsonObject defaultServerConfig(int lineRateLimit = 100) const;
    // 写 server.json + routes.json（空规则 + defaultAction=drop）并启动引擎
    bool startEngine(const QJsonObject& serverConfig);
    // 临时配置目录路径
    QString configDirPath() const;
    // 从快照中取指定客户端 ID 的统计行（无则返回 nullopt；未注册会话 clientId 为空）
    static std::optional<nexalink::SessionStatsRow> findRow(const QString& clientId, const nexalink::StatsSnapshot& snap);

    QTemporaryDir* m_tempDir = nullptr;                  // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;          // 引擎实例（每用例新建，stop 后丢弃）
    std::shared_ptr<StatsCollector> m_stats;             // 统计快照/消息行收集（引擎回调）
    std::shared_ptr<class EventCollector> m_events;      // 会话事件收集（断开释放断言用）
    quint16 m_tcpPort = 0;                               // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                               // 探测的空闲 UDP 端口（Engine 监听用）
};
