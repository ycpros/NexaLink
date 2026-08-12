/**
 * @file ClientsConfigTest.cpp
 * @brief clients.json 加载校验单元测试实现：可选元数据表（ticket 15 验收）。
 *
 * @project NexaLink Server
 */

#include "ClientsConfigTest.h"

#include <QFile>
#include <QTemporaryDir>

#include "config/ClientsConfig.h"  // loadClientsConfig / ClientsConfig / ClientMeta

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 写 clients.json 到临时目录并加载；成功返回 true 并填充 cfg，失败填充 err
static bool loadClients(const QTemporaryDir& dir, const QByteArray& json, ClientsConfig& cfg,
                        std::optional<ConfigFieldError>& err) {
    QFile file(dir.path() + QStringLiteral("/clients.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(json);
    file.close();
    err = loadClientsConfig(dir.path().toStdString() + "/clients.json", cfg);
    return !err.has_value();
}

// 断言加载失败且错误信息含指定片段（field 或 reason 文本）
static void expectLoadError(const QTemporaryDir& dir, const QByteArray& json, const QString& needle) {
    ClientsConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(!loadClients(dir, json, cfg, err));
    QVERIFY(err.has_value());
    QVERIFY(QString::fromStdString(err->field + ":" + err->reason).contains(needle));
}

// ---- 用例 ----

// 文件缺失 → 成功（可选文件：缺失 = 空配置，引擎正常启动，spec：MVP 允许空）
void ClientsConfigTest::missingFileIsEmptyOk() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ClientsConfig cfg;
    std::optional<ConfigFieldError> err;
    // 不写文件直接加载（路径指向不存在的文件）
    err = loadClientsConfig(dir.path().toStdString() + "/clients.json", cfg);
    QVERIFY(!err.has_value());
    QVERIFY(cfg.clients.empty());
}

// 空对象 {} → 成功（空模板，与 config/clients.json 一致）
void ClientsConfigTest::emptyObjectOk() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ClientsConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(loadClients(dir, QByteArrayLiteral("{}"), cfg, err));
    QVERIFY(cfg.clients.empty());
}

// 合法条目（键 = 客户端 ID，值 = 元数据对象）→ 成功 + name/type 解析
void ClientsConfigTest::validEntriesParsed() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ClientsConfig cfg;
    std::optional<ConfigFieldError> err;
    const QByteArray json = QByteArrayLiteral(R"({
        "SIM-001": { "name": "仿真节点 1 号", "type": "sim-node" },
        "DISP-01": { "type": "display" },
        "RADAR-A": {}
    })");
    QVERIFY(loadClients(dir, json, cfg, err));
    QCOMPARE(cfg.clients.size(), size_t(3));
    QCOMPARE(cfg.clients.at("SIM-001").name, "仿真节点 1 号");
    QCOMPARE(cfg.clients.at("SIM-001").type, "sim-node");
    // 缺省字段保持空串（宽容解析：只校验容器结构）
    QCOMPARE(cfg.clients.at("DISP-01").name, "");
    QCOMPARE(cfg.clients.at("DISP-01").type, "display");
    QCOMPARE(cfg.clients.at("RADAR-A").name, "");
    QCOMPARE(cfg.clients.at("RADAR-A").type, "");
}

// 顶层非对象（数组）→ 报错（fail-fast，配置错误纪律）
void ClientsConfigTest::topLevelNotObjectFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, QByteArrayLiteral(R"(["SIM-001"])"), QStringLiteral("顶层"));
}

// 键非合法客户端 ID（字符集/长度/空键）→ 报错（预置 ID 须与注册自报同格式）
void ClientsConfigTest::invalidKeyFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, QByteArrayLiteral(R"({ "SIM 001": {} })"), QStringLiteral("SIM 001"));
    expectLoadError(dir, QByteArrayLiteral(R"({ "": {} })"), QStringLiteral("客户端 ID"));
}

// 值非对象（字符串/数组）→ 报错
void ClientsConfigTest::nonObjectValueFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, QByteArrayLiteral(R"({ "SIM-001": "sim-node" })"), QStringLiteral("SIM-001"));
    expectLoadError(dir, QByteArrayLiteral(R"({ "SIM-001": [1, 2] })"), QStringLiteral("SIM-001"));
}
