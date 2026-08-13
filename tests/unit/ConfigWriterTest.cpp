/**
 * @file ConfigWriterTest.cpp
 * @brief 配置写回单元测试实现：writeJsonFileAtomic 原语与 Engine::updateRoutes 写回路径。
 *
 * @project NexaLink Server
 */

#include "ConfigWriterTest.h"

#include <QFile>
#include <QTemporaryDir>

#include <filesystem>

#include "config/ConfigWriter.h"  // writeJsonFileAtomic（写回原语）
#include "config/JsonFileLoader.h"  // loadJsonFile（写回结果读回断言——ordered_json 键序保持验证）
#include "config/ServerConfig.h"  // ServerConfig / loadServerConfig（恢复默认读回断言——ticket 25）
#include "engine.h"               // Engine（updateRoutes/updateServerConfig——校验失败不写盘 + 文档保持）
#include "router/RuleMatcher.h"   // RouteRule（updateRoutes 入参构造）

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 写文件（文本；UTF-8 无 BOM——与配置写回同通道）
static void writeText(const QString& path, const QByteArray& text) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(text);
    file.close();
}

// 读文件全文（断言辅助）
static QByteArray readText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    const QByteArray data = file.readAll();
    file.close();
    return data;
}

// 以 ordered_json 读回文件（键序断言辅助——loadJsonFile 模板支持 ordered_json）
static bool readOrdered(const QString& path, nlohmann::ordered_json& out) {
    return !loadJsonFile(path.toStdString(), out).has_value();
}

// 构造规则（显式赋值替代聚合初始化——optional 成员列表初始化跨编译器行为不一）
static RouteRule makeRule(int priority, std::optional<uint16_t> msgId,
                          std::optional<std::string> src, std::vector<std::string> targets,
                          bool enabled = true) {
    RouteRule r;
    r.priority = priority;
    r.msgId = msgId;
    r.src = std::move(src);
    r.targets = std::move(targets);
    r.enabled = enabled;
    return r;
}

// ---- 用例 ----

// 键序保持：ordered_json 以键序 A/B/C 构造 → 写回 → 读回文档键序与构造顺序一致
//（spec：写回 ordered_json 键序保持——运维手编的字段顺序在保存后不被重排）
void ConfigWriterTest::keyOrderPreserved() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    nlohmann::ordered_json doc;
    doc["groups"] = nlohmann::ordered_json::array({"A"});
    doc["defaultAction"] = "drop";
    doc["rules"] = nlohmann::ordered_json::array();
    std::string error;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc, error));
    // 读回并断言键序（迭代顺序 = 写盘顺序 = 构造顺序）
    nlohmann::ordered_json back;
    QVERIFY(readOrdered(path, back));
    QCOMPARE(QString::fromStdString(back.dump()),
             QStringLiteral(R"({"groups":["A"],"defaultAction":"drop","rules":[]})"));
}

// 备份：原文件存在 → 写回后 .bak 内容 = 旧内容（copy 备份，原文件被新内容替换）
void ConfigWriterTest::backupCreated() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    writeText(path, QByteArrayLiteral(R"({"old": true})"));
    nlohmann::ordered_json doc;
    doc["new"] = true;
    std::string error;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc, error));
    // 新内容已写入原文件
    nlohmann::ordered_json back;
    QVERIFY(readOrdered(path, back));
    QVERIFY(back["new"].get<bool>());
    // .bak 内容 = 写回前的旧内容（备份完整可回滚）
    QCOMPARE(readText(path + QStringLiteral(".bak")), QByteArrayLiteral(R"({"old": true})"));
}

// 备份覆盖：两次写回 → .bak 恒为「本次写回前的原文件快照」（单份备份，滚动覆盖语义——
// 第二次写回前原文件已是 v1，备份即 v1，不是更早的 v0）。
// 内容经 JSON 解析比较（写回产物为 dump(2) 缩进格式，与手编单行文本不逐字节比较）
void ConfigWriterTest::backupOverwritten() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    writeText(path, QByteArrayLiteral(R"({"v": 0})"));
    nlohmann::ordered_json doc1;
    doc1["v"] = 1;
    std::string error;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc1, error));
    nlohmann::ordered_json bak1;
    QVERIFY(readOrdered(path + QStringLiteral(".bak"), bak1));
    QCOMPARE(bak1["v"].get<int>(), 0);  // 首次备份 = 手编旧内容 v0
    nlohmann::ordered_json doc2;
    doc2["v"] = 2;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc2, error));
    nlohmann::ordered_json bak2;
    QVERIFY(readOrdered(path + QStringLiteral(".bak"), bak2));
    // 第二次备份覆盖旧备份：内容 = 本次写回前原文件的 v1（旧 v0 快照被滚动覆盖）
    QCOMPARE(bak2["v"].get<int>(), 1);
}

// 原子写：写回成功后同目录无 .tmp 临时文件残留（替换成功即无中转文件）
void ConfigWriterTest::atomicWriteNoTmpLeft() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    writeText(path, QByteArrayLiteral("{}"));
    nlohmann::ordered_json doc;
    doc["ok"] = true;
    std::string error;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc, error));
    QVERIFY(!QFile::exists(path + QStringLiteral(".tmp")));
    // 原文件为写回的新内容（替换完成）
    nlohmann::ordered_json back;
    QVERIFY(readOrdered(path, back));
    QVERIFY(back["ok"].get<bool>());
}

// 首次写回：原文件不存在 → 不产生 .bak（备份语义 = 原文件存在才备份）
void ConfigWriterTest::firstWriteNoBackup() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    nlohmann::ordered_json doc;
    doc["first"] = true;
    std::string error;
    QVERIFY(writeJsonFileAtomic(path.toStdString(), doc, error));
    QVERIFY(QFile::exists(path));
    QVERIFY(!QFile::exists(path + QStringLiteral(".bak")));
}

// 失败路径：目标目录不存在 → 返回 false + 失败详情，且不产生任何文件（含临时文件清理）
void ConfigWriterTest::failedWriteKeepsOriginal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 目标目录不存在（临时目录下拼一个不存在的子目录路径）
    const QString path = dir.path() + QStringLiteral("/no-such-dir/routes.json");
    nlohmann::ordered_json doc;
    doc["x"] = 1;
    std::string error;
    QVERIFY(!writeJsonFileAtomic(path.toStdString(), doc, error));
    QVERIFY(!error.empty());  // 失败详情非空（中文，含失败步骤）
    QVERIFY(!QFile::exists(path));                // 目标文件未产生
    QVERIFY(!QFile::exists(path + QStringLiteral(".tmp")));  // 临时文件未残留
}

// updateRoutes 校验失败不写盘：规则含控制区消息 ID（0x0001）→ 返回错误且定位到
// rules[0].msgId；原文件内容不变、无 .bak 新备份（保存失败不产生任何磁盘改动）
void ConfigWriterTest::updateRoutesRejectsInvalid() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    // 现有文档：合法组列表 + 空规则（模拟运行中手编文件）
    writeText(path, QByteArrayLiteral(R"({"groups": ["SIM"], "defaultAction": "drop", "rules": []})"));
    Engine engine;
    std::vector<RouteRule> rules;
    // 控制区 ID 0x0001（注册请求）：路由规则禁止引用控制区（fail-fast，spec）
    rules.push_back(makeRule(10, 0x0001, std::nullopt, {"CLIENT-B"}));
    const auto err = engine.updateRoutes(dir.path().toStdString(), rules);
    QVERIFY(err.has_value());
    // 错误定位到具体规则字段（GUI 保存失败对话框数据源）
    QVERIFY(QString::fromStdString(err->field).contains(QStringLiteral("rules[0].msgId")));
    QVERIFY(QString::fromStdString(err->reason).contains(QStringLiteral("控制")));
    // 不写盘：原文件内容与写回前逐字节一致，且无 .bak 产生（校验失败不写盘，ticket 24 验收）
    QCOMPARE(readText(path), QByteArrayLiteral(R"({"groups": ["SIM"], "defaultAction": "drop", "rules": []})"));
    QVERIFY(!QFile::exists(path + QStringLiteral(".bak")));
}

// updateRoutes 文档保持：未知键保留、键序保持、序列化形式与示例文件同形
//（msgId 归一为大写 0x 前缀；src 为 ANY 省略；enabled=true 省略；groups/defaultAction 原样）
void ConfigWriterTest::updateRoutesPreservesDocument() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    // 现有文档：groups/defaultAction + 自定义未知键（验证写回不丢文档内容）+ 空规则
    writeText(path, QByteArrayLiteral(R"({"groups": ["AIR", "DISPLAY"], "defaultAction": "broadcast", "customNote": "keep me", "rules": []})"));
    Engine engine;
    std::vector<RouteRule> rules;
    // 具体 ID（0x1001）+ 组来源；通配（*）+ ANY 来源；禁用规则（enabled=false 显式写出）
    rules.push_back(makeRule(10, 0x1001, std::string("AIR"), {"DISPLAY"}));
    rules.push_back(makeRule(20, std::nullopt, std::nullopt, {"ALL"}));
    rules.push_back(makeRule(30, 0x1002, std::nullopt, {"AIR"}, false));
    QVERIFY(!engine.updateRoutes(dir.path().toStdString(), rules).has_value());
    // 读回断言：未知键保留 + 键序（groups → defaultAction → customNote → rules 保持原序）
    nlohmann::ordered_json back;
    QVERIFY(readOrdered(path, back));
    QCOMPARE(back["customNote"].get<std::string>(), std::string("keep me"));
    QCOMPARE(back["defaultAction"].get<std::string>(), std::string("broadcast"));
    // 键序保持：迭代顺序与写回前一致（groups/defaultAction/customNote/rules）
    std::vector<std::string> keys;
    for (auto it = back.begin(); it != back.end(); ++it) {
        keys.push_back(it.key());
    }
    QCOMPARE(QString::fromStdString(keys[0]), QStringLiteral("groups"));
    QCOMPARE(QString::fromStdString(keys[1]), QStringLiteral("defaultAction"));
    QCOMPARE(QString::fromStdString(keys[2]), QStringLiteral("customNote"));
    QCOMPARE(QString::fromStdString(keys[3]), QStringLiteral("rules"));
    // 序列化形式（与示例文件同形）：msgId 大写 0x 前缀；ANY 来源省略 src 键；
    // enabled=true 省略、false 显式写出；targets 数组原样
    const std::string text = readText(path).toStdString();
    QVERIFY(text.find(R"("msgId": "0x1001")") != std::string::npos);
    QVERIFY(text.find(R"("src": "AIR")") != std::string::npos);
    QVERIFY(text.find(R"("msgId": "*")") != std::string::npos);
    QVERIFY(text.find(R"("enabled": false)") != std::string::npos);
}

// updateRoutes 合法写盘：写盘成功 + .bak 备份生成（备份 = 写回前旧内容，完整写回链路）
void ConfigWriterTest::updateRoutesValidWritesFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/routes.json");
    writeText(path, QByteArrayLiteral(R"({"groups": ["SIM"], "defaultAction": "drop", "rules": []})"));
    Engine engine;
    std::vector<RouteRule> rules;
    rules.push_back(makeRule(5, 0x1001, std::nullopt, {"SIM"}));
    QVERIFY(!engine.updateRoutes(dir.path().toStdString(), rules).has_value());
    // 写盘成功：新规则可被启动校验链读回（validateRoutesConfig 同一链路——写回产物自洽）
    RouteConfig cfg;
    QVERIFY(!loadRoutesConfig(path.toStdString(), cfg).has_value());
    QCOMPARE(cfg.rules.size(), size_t(1));
    QCOMPARE(cfg.rules[0].priority, 5);
    QCOMPARE(*cfg.rules[0].msgId, uint16_t(0x1001));
    // .bak 备份生成（内容 = 写回前旧文档——备份完整可回滚）
    QVERIFY(QFile::exists(path + QStringLiteral(".bak")));
    QVERIFY(readText(path + QStringLiteral(".bak")).contains("rules\": []"));
}

// ---- ticket 25：Engine::updateServerConfig 写回路径 ----

// 构造服务器配置（显式赋值替代聚合初始化——与 makeRule 同模式；未覆盖字段保持默认值）
static ServerConfig makeServerConfig(uint16_t tcpPort, uint16_t udpPort,
                                     uint32_t heartbeatIntervalSec = 3,
                                     uint32_t heartbeatTimeoutSec = 10) {
    ServerConfig cfg;
    cfg.listenAddr = "127.0.0.1";
    cfg.tcpPort = tcpPort;
    cfg.udpPort = udpPort;
    cfg.heartbeatIntervalSec = heartbeatIntervalSec;
    cfg.heartbeatTimeoutSec = heartbeatTimeoutSec;
    return cfg;
}

// 断言配置与内置默认值全字段一致（恢复默认验收：读回 == ServerConfig{} 全部默认字段，
// 含 log 段默认——server.json 全字段对应）
static void expectDefaultConfig(const ServerConfig& cfg) {
    const ServerConfig d;  // 内置默认值（单一来源）
    QCOMPARE(cfg.listenAddr, d.listenAddr);
    QCOMPARE(cfg.tcpPort, d.tcpPort);
    QCOMPARE(cfg.udpPort, d.udpPort);
    QCOMPARE(cfg.workerThreads, d.workerThreads);
    QCOMPARE(cfg.maxConnections, d.maxConnections);
    QCOMPARE(cfg.heartbeatIntervalSec, d.heartbeatIntervalSec);
    QCOMPARE(cfg.heartbeatTimeoutSec, d.heartbeatTimeoutSec);
    QCOMPARE(cfg.maxPacketBytes, d.maxPacketBytes);
    QCOMPARE(cfg.crcFailureKick, d.crcFailureKick);
    QCOMPARE(cfg.parseFailureKickThreshold, d.parseFailureKickThreshold);
    QCOMPARE(cfg.messageLineRateLimit, d.messageLineRateLimit);
    QCOMPARE(cfg.recordMessagePayload, d.recordMessagePayload);
    QCOMPARE(QString::fromStdString(cfg.logLevel), QString::fromStdString(d.logLevel));
    QCOMPARE(cfg.logFileMaxSizeMB, d.logFileMaxSizeMB);
    QCOMPARE(cfg.logFileMaxCount, d.logFileMaxCount);
}

// 恢复默认（ticket 25 验收：恢复默认序列化与内置默认值一致）：现有文件为非默认值
//（端口/日志级别/报文记录开关均偏离）→ updateServerConfig(dir, ServerConfig{}) →
// 写盘后 loadServerConfig 读回全字段 == 内置默认值（含 log 段：info/128/30）
void ConfigWriterTest::serverConfigRestoreDefaultWritesDefaults() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/server.json");
    // 现有文件：非默认值（端口偏离 / 心跳加速 / 报文记录开启 / 日志级别 warn + 滚动参数偏离）
    writeText(path, QByteArrayLiteral(R"({
        "listenAddr": "127.0.0.1", "tcpPort": 9100, "udpPort": 9101,
        "workerThreads": 4, "maxConnections": 128, "heartbeatIntervalSec": 5,
        "heartbeatTimeoutSec": 20, "maxPacketBytes": 1048576, "crcFailureKick": true,
        "parseFailureKickThreshold": 5, "messageLineRateLimit": 50,
        "recordMessagePayload": true,
        "log": {"level": "warn", "fileMaxSizeMB": 64, "fileMaxCount": 10}})"));
    Engine engine;
    // 恢复默认 = 写回内置默认值（ServerConfig{}——GUI「恢复默认」按钮的引擎侧路径）
    QVERIFY(!engine.updateServerConfig(dir.path().toStdString(), ServerConfig{}).has_value());
    // 读回全字段断言：与内置默认值一致（log 段含级别与滚动参数——ticket 25 恢复默认验收）
    ServerConfig back;
    QVERIFY(!loadServerConfig(path.toStdString(), back).has_value());
    expectDefaultConfig(back);
}

// 校验失败不写盘（ticket 25 验收：保存时校验失败不写盘，错误定位到具体字段）：
// 断线阈值 < 心跳周期（跨字段校验——启动校验链同判）→ 返回错误（field = heartbeatTimeoutSec）
// → 磁盘文件未改动、无 .bak 新备份（保存失败无任何磁盘副作用）
void ConfigWriterTest::serverConfigRejectsInvalid() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/server.json");
    // 现有文档：合法配置（心跳 10s / 阈值 20s——与非法入参的失配对比）
    const QByteArray original = QByteArrayLiteral(R"({
        "listenAddr": "127.0.0.1", "tcpPort": 9100, "udpPort": 9101,
        "workerThreads": 0, "maxConnections": 64, "heartbeatIntervalSec": 10,
        "heartbeatTimeoutSec": 20, "maxPacketBytes": 8388608, "crcFailureKick": false,
        "parseFailureKickThreshold": 10, "messageLineRateLimit": 100,
        "recordMessagePayload": false,
        "log": {"level": "info", "fileMaxSizeMB": 128, "fileMaxCount": 30}})");
    writeText(path, original);
    Engine engine;
    // 非法配置：断线阈值 2s < 心跳周期 10s——一过周期即超时，心跳机制失效（校验链跨字段）
    const auto err = engine.updateServerConfig(dir.path().toStdString(),
                                               makeServerConfig(9100, 9101, 10, 2));
    QVERIFY(err.has_value());
    // 错误定位到具体字段（GUI 保存失败对话框 + 表单标红数据源；与启动校验同一校验链——
    // reason 引用对侧字段名 heartbeatIntervalSec，定位语义与校验链一致）
    QCOMPARE(QString::fromStdString(err->field), QStringLiteral("heartbeatTimeoutSec"));
    QVERIFY(QString::fromStdString(err->reason).contains(QStringLiteral("heartbeatIntervalSec")));
    // 不写盘：原文件逐字节未改动 + 无 .bak 产生（校验失败不写盘，ticket 25 验收）
    QCOMPARE(readText(path), original);
    QVERIFY(!QFile::exists(path + QStringLiteral(".bak")));
}

// 文档保持：未知键保留、键序保持（已存在键原位置）+ 损坏文件从零构造修复
void ConfigWriterTest::serverConfigPreservesDocument() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/server.json");
    // 现有文档：自定义键序 + 未知键（验证写回不丢内容）+ 缺字段（缺 workerThreads 等——
    // 写回补齐）；log 段半截（缺 fileMaxCount——写回补齐，与示例文件同形）
    writeText(path, QByteArrayLiteral(R"({
        "maxConnections": 64, "tcpPort": 9100, "listenAddr": "127.0.0.1",
        "customNote": "keep me", "log": {"level": "warn", "fileMaxSizeMB": 64},
        "udpPort": 9101})"));
    Engine engine;
    // 更新 tcpPort + 心跳加速（其余字段默认值写回补齐）
    QVERIFY(!engine.updateServerConfig(dir.path().toStdString(),
                                       makeServerConfig(9200, 9101)).has_value());
    // 读回断言：未知键保留 + 已存在键序保持（maxConnections → tcpPort → listenAddr →
    // customNote → log → udpPort 原序不变，缺失键按规范顺序追加末尾）
    nlohmann::ordered_json back;
    QVERIFY(readOrdered(path, back));
    QCOMPARE(back["customNote"].get<std::string>(), std::string("keep me"));
    std::vector<std::string> keys;
    for (auto it = back.begin(); it != back.end(); ++it) {
        keys.push_back(it.key());
    }
    QCOMPARE(QString::fromStdString(keys[0]), QStringLiteral("maxConnections"));
    QCOMPARE(QString::fromStdString(keys[1]), QStringLiteral("tcpPort"));
    QCOMPARE(QString::fromStdString(keys[2]), QStringLiteral("listenAddr"));
    QCOMPARE(QString::fromStdString(keys[3]), QStringLiteral("customNote"));
    QCOMPARE(QString::fromStdString(keys[4]), QStringLiteral("log"));
    QCOMPARE(QString::fromStdString(keys[5]), QStringLiteral("udpPort"));
    // log 段内部键序保持（level → fileMaxSizeMB → fileMaxCount 补齐追加）；
    // 值以表单为准（updateServerConfig 语义：写回以表单值为准——makeServerConfig 的
    // logLevel/fileMaxSizeMB 为默认 info/128，覆盖文件原值 warn/64）
    QCOMPARE(back["log"]["level"].get<std::string>(), std::string("info"));
    QCOMPARE(back["log"]["fileMaxSizeMB"].get<int>(), 128);
    QCOMPARE(back["log"]["fileMaxCount"].get<int>(), 30);  // 缺失键补齐为默认值
    QCOMPARE(back["tcpPort"].get<int>(), 9200);            // 值更新生效

    // 损坏文件从零构造修复（免手编 JSON 承诺：配置文件 JSON 语法非法时仍可经保存修复——
    // 写回以表单值为准，规范键序与示例文件一致；updateServerConfig 固定操作 server.json，
    // 覆盖写坏后经保存重建）
    writeText(path, QByteArrayLiteral(R"({"tcpPort": )"));  // JSON 语法非法（截断）
    QVERIFY(!engine.updateServerConfig(dir.path().toStdString(),
                                       makeServerConfig(9300, 9301)).has_value());
    // 修复产物可被启动校验链读回（loadServerConfig 同一链路——写回产物自洽）
    ServerConfig fixed;
    QVERIFY(!loadServerConfig(path.toStdString(), fixed).has_value());
    QCOMPARE(fixed.tcpPort, uint16_t(9300));
    QCOMPARE(fixed.udpPort, uint16_t(9301));

    // log 段类型损坏（字符串而非对象——手改 "log": "info"）：写回不崩溃（type_error 302
    // 曾导致进程终止——operator[] 嵌套访问非对象，code review 发现；修复 = 非对象重建为
    // 对象再赋值）——log 段按表单值重建，修复产物可读回
    writeText(path, QByteArrayLiteral(R"({"tcpPort": 9000, "udpPort": 9001, "log": "info"})"));
    QVERIFY(!engine.updateServerConfig(dir.path().toStdString(),
                                       makeServerConfig(9400, 9401)).has_value());
    ServerConfig logFixed;
    QVERIFY(!loadServerConfig(path.toStdString(), logFixed).has_value());
    QCOMPARE(logFixed.tcpPort, uint16_t(9400));
    QCOMPARE(QString::fromStdString(logFixed.logLevel), QStringLiteral("info"));  // 表单默认级别
    QCOMPARE(logFixed.logFileMaxSizeMB, uint32_t(128));  // 重建后滚动参数为表单默认值
}

// 合法写盘：写盘成功 + .bak 备份生成（备份 = 写回前旧内容，完整写回链路——与
// updateRoutesValidWritesFile 同模式）
void ConfigWriterTest::serverConfigValidWritesFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/server.json");
    const QByteArray original = QByteArrayLiteral(R"({
        "listenAddr": "127.0.0.1", "tcpPort": 9100, "udpPort": 9101,
        "workerThreads": 0, "maxConnections": 64, "heartbeatIntervalSec": 3,
        "heartbeatTimeoutSec": 10, "maxPacketBytes": 8388608, "crcFailureKick": false,
        "parseFailureKickThreshold": 10, "messageLineRateLimit": 100,
        "recordMessagePayload": false,
        "log": {"level": "info", "fileMaxSizeMB": 128, "fileMaxCount": 30}})");
    writeText(path, original);
    Engine engine;
    QVERIFY(!engine.updateServerConfig(dir.path().toStdString(),
                                       makeServerConfig(9200, 9201)).has_value());
    // 写盘成功：新配置可被启动校验链读回（loadServerConfig 同一链路——写回产物自洽）
    ServerConfig back;
    QVERIFY(!loadServerConfig(path.toStdString(), back).has_value());
    QCOMPARE(back.tcpPort, uint16_t(9200));
    QCOMPARE(back.udpPort, uint16_t(9201));
    // .bak 备份生成（内容 = 写回前旧文档——备份完整可回滚）
    QVERIFY(QFile::exists(path + QStringLiteral(".bak")));
    QCOMPARE(readText(path + QStringLiteral(".bak")), original);
}
