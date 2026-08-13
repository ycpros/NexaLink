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
#include "engine.h"               // Engine（updateRoutes——校验失败不写盘 + 文档保持）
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
