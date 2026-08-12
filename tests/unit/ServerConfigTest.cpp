/**
 * @file ServerConfigTest.cpp
 * @brief server.json 加载校验单元测试实现：ticket 15 补全字段（recordMessagePayload / log 段）。
 *
 * @project NexaLink Server
 */

#include "ServerConfigTest.h"

#include <QFile>
#include <QTemporaryDir>

#include "config/ServerConfig.h"  // loadServerConfig / ServerConfig / ConfigFieldError

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 写 server.json 到临时目录并加载；成功返回 true 并填充 cfg，失败填充 err
static bool loadServer(const QTemporaryDir& dir, const QByteArray& json, ServerConfig& cfg,
                       std::optional<ConfigFieldError>& err) {
    QFile file(dir.path() + QStringLiteral("/server.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(json);
    file.close();
    err = loadServerConfig(dir.path().toStdString() + "/server.json", cfg);
    return !err.has_value();
}

// 构造合法基础配置的「前缀」（对象开头到最后一个字段，不闭合大括号）。
// 用例在此基础上拼接附加字段后自行闭合——若直接拼接完整对象会形成两个顶层值
//（nlohmann 流式解析只取第一个对象，附加字段被静默丢弃，测试失真）
static QByteArray baseConfigPrefix() {
    return QByteArrayLiteral(R"({
        "listenAddr": "0.0.0.0",
        "tcpPort": 9000,
        "udpPort": 9001,
        "workerThreads": 0,
        "maxConnections": 2048,
        "heartbeatIntervalSec": 3,
        "heartbeatTimeoutSec": 10,
        "maxPacketBytes": 8388608,
        "crcFailureKick": false,
        "parseFailureKickThreshold": 10,
        "messageLineRateLimit": 100)");
}

// 断言加载失败且错误信息含指定片段（field 或 reason 文本）
static void expectLoadError(const QTemporaryDir& dir, const QByteArray& json, const QString& needle) {
    ServerConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(!loadServer(dir, json, cfg, err));
    QVERIFY(err.has_value());
    QVERIFY(QString::fromStdString(err->field + ":" + err->reason).contains(needle));
}

// ---- 用例 ----

// 全字段（含 recordMessagePayload + log 段，与 config/server.json 全字段示例同形）→ 解析正确
void ServerConfigTest::fullConfigWithLogLoads() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ServerConfig cfg;
    std::optional<ConfigFieldError> err;
    const QByteArray json = baseConfigPrefix() + QByteArrayLiteral(R"(,
        "recordMessagePayload": true,
        "log": { "level": "warn", "fileMaxSizeMB": 64, "fileMaxCount": 10 }
    })");
    QVERIFY(loadServer(dir, json, cfg, err));
    // 新增字段解析正确（报文记录开关 + 日志级别/滚动参数）
    QVERIFY(cfg.recordMessagePayload);
    QCOMPARE(cfg.logLevel, "warn");
    QCOMPARE(cfg.logFileMaxSizeMB, uint32_t(64));
    QCOMPARE(cfg.logFileMaxCount, uint32_t(10));
}

// 无 recordMessagePayload / log 段 → 默认值（spec：报文记录默认关；日志缺省 info/128/30）
void ServerConfigTest::optionalFieldsDefaulted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ServerConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(loadServer(dir, baseConfigPrefix() + "}", cfg, err));
    QVERIFY(!cfg.recordMessagePayload);
    QCOMPARE(cfg.logLevel, "info");
    QCOMPARE(cfg.logFileMaxSizeMB, uint32_t(128));
    QCOMPARE(cfg.logFileMaxCount, uint32_t(30));
}

// recordMessagePayload 非布尔（字符串）→ 报错（配置错误 fail-fast）
void ServerConfigTest::recordPayloadTypeFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, baseConfigPrefix() + QByteArrayLiteral(R"(,"recordMessagePayload": "yes"})"),
                    QStringLiteral("recordMessagePayload"));
}

// log 段结构错误：非对象 / level 非字符串 / 缺滚动参数 → 报错
void ServerConfigTest::logSectionTypeFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // log 为数组 → 报错
    expectLoadError(dir, baseConfigPrefix() + QByteArrayLiteral(R"(,"log": [1, 2]})"),
                    QStringLiteral("log"));
    // log.level 非字符串 → 报错
    expectLoadError(dir, baseConfigPrefix() +
                              QByteArrayLiteral(R"(,"log": {"level": 1, "fileMaxSizeMB": 128, "fileMaxCount": 30}})"),
                    QStringLiteral("log.level"));
    // 缺 fileMaxSizeMB（log 段出现即须三项齐备，全字段示例约束）→ 报错
    expectLoadError(dir, baseConfigPrefix() + QByteArrayLiteral(R"(,"log": {"level": "info", "fileMaxCount": 30}})"),
                    QStringLiteral("fileMaxSizeMB"));
    // 缺 level → 报错
    expectLoadError(dir, baseConfigPrefix() + QByteArrayLiteral(R"(,"log": {"fileMaxSizeMB": 128, "fileMaxCount": 30}})"),
                    QStringLiteral("log.level"));
}

// log.level 非枚举值（trace/debug/info/warn/error/fatal 之外）→ 报错
void ServerConfigTest::logLevelEnumFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, baseConfigPrefix() +
                             QByteArrayLiteral(R"(,"log": {"level": "verbose", "fileMaxSizeMB": 128, "fileMaxCount": 30}})"),
                    QStringLiteral("log.level"));
}

// log 滚动参数越界（fileMaxSizeMB=0 / fileMaxCount=0）→ 报错
void ServerConfigTest::logRangeFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, baseConfigPrefix() +
                             QByteArrayLiteral(R"(,"log": {"level": "info", "fileMaxSizeMB": 0, "fileMaxCount": 30}})"),
                    QStringLiteral("fileMaxSizeMB"));
    expectLoadError(dir, baseConfigPrefix() +
                             QByteArrayLiteral(R"(,"log": {"level": "info", "fileMaxSizeMB": 128, "fileMaxCount": 0}})"),
                    QStringLiteral("fileMaxCount"));
}
