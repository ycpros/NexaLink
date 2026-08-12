/**
 * @file LogEngineApiIntegrationTest.h
 * @brief 引擎日志通道集成测试：日志行批量回调/级别映射/订阅生命周期（ticket 18 验收 7）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QMutex>
#include <QMutexLocker>
#include <QStringList>
#include <QtTest>

#include "engine.h"  // Engine / LogLineEvent / LogLevel（经公共 API 驱动，spec：测试 seam）

// 日志行收集：引擎批量回调（管理 poller 线程）入队，测试线程查询。
// 线程安全：QMutex 保护——回调线程写入，测试线程读取；waitFor 轮询等待（QTest::qWait 让步事件循环）
class LogLineCollector {
public:
    // 批量日志行回调（管理 poller 线程调用；100ms 聚合窗口）
    void onLines(const std::vector<nexalink::LogLineEvent>& lines) {
        QMutexLocker lock(&m_mutex);
        for (const auto& line : lines) {
            m_texts.append(QString::fromStdString(line.text));
            m_levels.append(static_cast<int>(line.level));
        }
    }

    // 已收集的日志行数（等待/断言用）
    int count() const {
        QMutexLocker lock(&m_mutex);
        return m_texts.size();
    }

    // 是否出现包含 substr 且级别匹配（level < 0 = 任意级别）的日志行
    bool hasLine(const QString& substr, int level = -1) const {
        QMutexLocker lock(&m_mutex);
        for (int i = 0; i < m_texts.size(); ++i) {
            if (m_texts.at(i).contains(substr) && (level < 0 || m_levels.at(i) == level)) {
                return true;
            }
        }
        return false;
    }

    // 等待出现包含 substr 且级别匹配的日志行（轮询，timeoutMs 上限；失败返回 false）
    bool waitForLine(const QString& substr, int level, int timeoutMs = 5000) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            if (hasLine(substr, level)) {
                return true;
            }
            QTest::qWait(50);
        }
        return hasLine(substr, level);
    }

    void clear() {
        QMutexLocker lock(&m_mutex);
        m_texts.clear();
        m_levels.clear();
    }

private:
    mutable QMutex m_mutex;     // 保护以下成员（回调线程写入，测试线程读取）
    QStringList m_texts;        // 已收集的日志行文本（按到达顺序）
    QList<int> m_levels;        // 与 m_texts 对齐的日志级别（nexalink::LogLevel 数值）
};

// 引擎日志通道集成测试：覆盖 ticket 18 验收 7（日志通道不阻塞引擎——异步、限频不丢关键日志）
// 的功能面——引擎日志流经公共 API 批量到达（级别映射正确）、订阅清空/恢复生命周期安全、
// 无订阅者时大量日志不阻塞不崩溃（限频精确行为随 GUI 手动验收，见 ticket Comments）。
// 测试方式：Engine 构造挂载 GUI 日志通道（引擎内部接线），测试线程打全局日志宏
//（ZLToolKit Logger 单例，与引擎共用）触发通道，断言批量回调内容与级别。
// 入口在 TestMain.cpp 聚合注册。
class LogEngineApiIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（AsyncLogWriter，多 poller 并发日志安全）
    void init();          // 临时配置目录 + 空闲端口探测 + 日志收集器 + 引擎实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 引擎日志流进批量回调：启动/停止日志（Info）随引擎生命周期到达界面流
    void engineLogsFlowIntoCallback();
    // 级别映射正确：Info/Warn/Error 日志宏 → 回调级别一一对应
    void logLevelsMappedCorrectly();
    // 订阅生命周期：清空后停止投递、重新订阅恢复；无订阅者时大量日志不阻塞不崩溃
    void clearCallbacksStopsAndResumes();

private:
    // 默认测试配置（同其它集成测试类：127.0.0.1 + 探测端口）
    QJsonObject defaultServerConfig() const;
    // 写 server.json + routes.json 并启动引擎
    bool startEngine();
    // 临时配置目录路径
    QString configDirPath() const;

    QTemporaryDir* m_tempDir = nullptr;             // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;     // 引擎实例（每用例新建，stop 后丢弃）
    std::shared_ptr<LogLineCollector> m_log;        // 日志行收集（引擎批量回调）
    quint16 m_tcpPort = 0;                          // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                          // 探测的空闲 UDP 端口（Engine 监听用）
};
