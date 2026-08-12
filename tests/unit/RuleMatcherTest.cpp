/**
 * @file RuleMatcherTest.cpp
 * @brief 路由规则匹配器单元测试实现：routes.json 加载校验与优先级首条匹配。
 *
 * @project NexaLink Server
 */

#include "RuleMatcherTest.h"

#include <string>
#include <vector>

#include <QFile>
#include <QTemporaryDir>

#include "router/RuleMatcher.h"  // loadRoutesConfig / matchRule / 路由数据结构

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 构造规则（显式赋值替代聚合初始化——optional 成员的列表初始化跨编译器行为不一）
static RouteRule makeRule(int priority, std::optional<uint16_t> msgId,
                          std::optional<std::string> src, std::vector<std::string> targets) {
    RouteRule r;
    r.priority = priority;
    r.msgId = msgId;
    r.src = std::move(src);
    r.targets = std::move(targets);
    return r;
}

// 写 routes.json 到临时目录并加载（成功返回 true 并填充 cfg；失败返回 false 且 err 填充）
static bool loadRoutes(const QTemporaryDir& dir, const QString& json, RouteConfig& cfg,
                       std::optional<ConfigFieldError>& err) {
    QFile file(dir.path() + QStringLiteral("/routes.json"));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(json.toUtf8());
    file.close();
    err = loadRoutesConfig(dir.path().toStdString() + "/routes.json", cfg);
    return !err.has_value();
}

// 断言加载失败且错误信息含指定片段（field 或 reason 文本）
static void expectLoadError(const QTemporaryDir& dir, const QString& json, const QString& needle) {
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(!loadRoutes(dir, json, cfg, err));
    QVERIFY(err.has_value());
    QVERIFY(QString::fromStdString(err->field + ":" + err->reason).contains(needle));
}

// ---- 配置加载与校验 ----

// 合法配置：组列表解析、defaultAction 解析、规则字段解析、优先级稳定排序
//（规则按 p20/p10 乱序写入 → 加载后按优先级升序，稳定排序保持同优先级文件顺序）
void RuleMatcherTest::validConfigParsesAndSorts() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    const QString json = QStringLiteral(R"({
        "groups": ["SIM", "RADAR", "DISPLAY"],
        "defaultAction": "broadcast",
        "rules": [
            { "priority": 20, "msgId": "0x1001", "src": "SIM-01", "targets": ["CLIENT-B"] },
            { "priority": 10, "msgId": "*", "targets": ["RADAR"] },
            { "priority": 10, "msgId": "0x1203", "src": "*", "targets": ["ALL", "SIM-01"] }
        ]
    })");
    QVERIFY(loadRoutes(dir, json, cfg, err));
    // 组列表解析（注册校验数据源）
    QCOMPARE(cfg.groups.count("SIM"), size_t(1));
    QCOMPARE(cfg.groups.count("RADAR"), size_t(1));
    QCOMPARE(cfg.groups.count("DISPLAY"), size_t(1));
    // defaultAction 解析
    QCOMPARE(cfg.defaultAction, DefaultAction::Broadcast);
    // 规则按优先级稳定升序排序：p10 两条（文件顺序：RADAR 组目标在前）→ p20
    QCOMPARE(cfg.rules.size(), size_t(3));
    QCOMPARE(cfg.rules[0].priority, 10);
    QVERIFY(!cfg.rules[0].msgId.has_value());  // "*" 通配
    QCOMPARE(cfg.rules[0].targets[0], std::string("RADAR"));
    QCOMPARE(cfg.rules[1].priority, 10);  // 同优先级保持文件顺序
    QVERIFY(cfg.rules[1].msgId.has_value());
    QCOMPARE(static_cast<int>(cfg.rules[1].msgId.value()), 0x1203);
    QCOMPARE(cfg.rules[2].priority, 20);
    QVERIFY(cfg.rules[2].src.has_value());
    QCOMPARE(cfg.rules[2].src.value(), std::string("SIM-01"));
    // src 缺省（第 2 条）与 "*"（第 3 条）均可选
    QVERIFY(!cfg.rules[0].src.has_value());
    QVERIFY(cfg.rules[1].src.has_value());
    QCOMPARE(cfg.rules[1].src.value(), std::string("*"));
}

// 缺 groups：启动校验报错（验收：缺 groups 启动校验报错）
void RuleMatcherTest::missingGroupsFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir,
                    QStringLiteral(R"({"defaultAction": "drop", "rules": []})"),
                    QStringLiteral("groups"));
}

// 组元素非法：空串 / 非法字符 / 保留字 "ALL" 均报错（组列表是注册校验数据源，须先合法）
void RuleMatcherTest::invalidGroupsEntryFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM", ""]})"), QStringLiteral("groups"));
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM", "BAD NAME"]})"), QStringLiteral("groups"));
    expectLoadError(dir, QStringLiteral(R"({"groups": ["ALL"]})"), QStringLiteral("groups"));
    expectLoadError(dir, QStringLiteral(R"({"groups": [123]})"), QStringLiteral("groups"));
}

// defaultAction：缺省 = drop（spec：drop 默认）；非法值 → 报错
void RuleMatcherTest::defaultActionValidated() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    // 缺省：不写 defaultAction → Drop
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"]})"), cfg, err));
    QCOMPARE(cfg.defaultAction, DefaultAction::Drop);
    // 三种合法值
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "defaultAction": "drop"})"), cfg, err));
    QCOMPARE(cfg.defaultAction, DefaultAction::Drop);
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "defaultAction": "broadcast"})"), cfg, err));
    QCOMPARE(cfg.defaultAction, DefaultAction::Broadcast);
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "defaultAction": "log"})"), cfg, err));
    QCOMPARE(cfg.defaultAction, DefaultAction::Log);
    // 非法值 → 报错
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM"], "defaultAction": "shout"})"),
                    QStringLiteral("defaultAction"));
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM"], "defaultAction": 1})"),
                    QStringLiteral("defaultAction"));
}

// 规则行缺字段：priority / msgId / targets 任一缺失 → 报错（fail-fast，错误路径含规则序号）
void RuleMatcherTest::ruleFieldMissingFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [%1]})");
    // 缺 priority
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"msgId": "0x1001", "targets": ["X"]})")),
                    QStringLiteral("rules[0].priority"));
    // 缺 msgId
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 10, "targets": ["X"]})")),
                    QStringLiteral("rules[0].msgId"));
    // 缺 targets
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 10, "msgId": "0x1001"})")),
                    QStringLiteral("rules[0].targets"));
    // priority 类型错 / 范围错
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": "10", "msgId": "0x1001", "targets": ["X"]})")),
                    QStringLiteral("rules[0].priority"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": -1, "msgId": "0x1001", "targets": ["X"]})")),
                    QStringLiteral("rules[0].priority"));
}

// msgId 格式非法：无 0x 前缀 / 非十六进制字符 / 超 4 位范围 → 报错
void RuleMatcherTest::invalidMsgIdFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [{"priority": 10, "msgId": %1, "targets": ["X"]}]})");
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"1001\"")), QStringLiteral("rules[0].msgId"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"0xGGGG\"")), QStringLiteral("rules[0].msgId"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"0x10000\"")), QStringLiteral("rules[0].msgId"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"\"")), QStringLiteral("rules[0].msgId"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("123")), QStringLiteral("rules[0].msgId"));
    // 通配 "*" 合法
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(loadRoutes(dir, rulesBase.arg(QStringLiteral("\"*\"")), cfg, err));
}

// 控制区/保留 ID 出现在规则：启动校验报错（fail-fast），错误信息含规则位置（优先级 + 序号）
void RuleMatcherTest::controlMsgIdInRuleFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [%1]})");
    // 控制区消息 ID（注册请求 0x0001）：报错 + 规则位置（rules[0] 序号 + priority）
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 30, "msgId": "0x0001", "targets": ["X"]})")),
                    QStringLiteral("rules[0]"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 30, "msgId": "0x0001", "targets": ["X"]})")),
                    QStringLiteral("priority=30"));
    // 控制区上限 0x0FFF 同样报错；保留 ID 0x0000 亦报错（非业务区 ID 一律不得出现在规则）
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 10, "msgId": "0x0FFF", "targets": ["X"]})")),
                    QStringLiteral("rules[0].msgId"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral(R"({"priority": 10, "msgId": "0x0000", "targets": ["X"]})")),
                    QStringLiteral("rules[0].msgId"));
    // 第二条规则报错时序号定位到 rules[1]
    const QString twoRules = QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"]},
        {"priority": 20, "msgId": "0x0003", "targets": ["Y"]}]})");
    expectLoadError(dir, twoRules, QStringLiteral("rules[1]"));
}

// enabled 可选布尔字段（ticket 23 schema）：缺省 true——兼容现有 routes.json（无 enabled 字段）；
// enabled=false / true 显式解析；非布尔类型 → 报错（fail-fast）
void RuleMatcherTest::enabledParsedAndDefaulted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    // 缺省（现有 routes.json 格式无 enabled 字段）：解析为 true——兼容既有配置文件
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"]}]})"), cfg, err));
    QVERIFY(cfg.rules[0].enabled);
    // enabled=false 显式解析（禁用规则）
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"], "enabled": false}]})"), cfg, err));
    QVERIFY(!cfg.rules[0].enabled);
    // enabled=true 显式解析（与缺省等价，显式表达启用）
    QVERIFY(loadRoutes(dir, QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"], "enabled": true}]})"), cfg, err));
    QVERIFY(cfg.rules[0].enabled);
    // 类型错（字符串 / 数字）→ 报错，错误路径含规则序号
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"], "enabled": "yes"}]})"),
                    QStringLiteral("rules[0].enabled"));
    expectLoadError(dir, QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"], "enabled": 1}]})"),
                    QStringLiteral("rules[0].enabled"));
}

// 禁用规则含控制区 ID：仍启动校验报错（ticket 23：禁用规则仍参与启动校验——
// enabled=false 不豁免字段校验，防禁用规避控制区 ID 校验）
void RuleMatcherTest::disabledRuleWithControlMsgIdFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [%1]})");
    // 禁用规则（enabled=false）引用控制区 ID：同样报错 + 规则位置（序号 + 优先级）
    expectLoadError(dir, rulesBase.arg(QStringLiteral(
                        R"({"priority": 30, "msgId": "0x0001", "targets": ["X"], "enabled": false})")),
                    QStringLiteral("rules[0]"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral(
                        R"({"priority": 30, "msgId": "0x0001", "targets": ["X"], "enabled": false})")),
                    QStringLiteral("priority=30"));
    // 第二条禁用规则报错时序号定位到 rules[1]
    const QString twoRules = QStringLiteral(R"({"groups": ["SIM"], "rules": [
        {"priority": 10, "msgId": "0x1001", "targets": ["X"]},
        {"priority": 20, "msgId": "0x0003", "targets": ["Y"], "enabled": false}]})");
    expectLoadError(dir, twoRules, QStringLiteral("rules[1]"));
}

// src 非法格式（空串/非法字符）→ 报错；"*" 与合法 ID 格式放行
void RuleMatcherTest::invalidSrcFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [{"priority": 10, "msgId": "0x1001", "src": %1, "targets": ["X"]}]})");
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"\"")), QStringLiteral("rules[0].src"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("\"BAD SRC\"")), QStringLiteral("rules[0].src"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("42")), QStringLiteral("rules[0].src"));
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(loadRoutes(dir, rulesBase.arg(QStringLiteral("\"*\"")), cfg, err));  // "*" = ANY 合法
}

// targets 校验：空数组报错；元素既非 "ALL"、非组列表组名、又非合法客户端 ID 格式 → 报错
//（「目标指向不存在组」的可检测形式——空串/非法字符/超长；合法 ID 格式按动态客户端 ID 放行）
void RuleMatcherTest::invalidTargetsFails() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rulesBase = QStringLiteral(R"({"groups": ["SIM"], "rules": [{"priority": 10, "msgId": "0x1001", "targets": %1}]})");
    // 空数组 → 报错
    expectLoadError(dir, rulesBase.arg(QStringLiteral("[]")), QStringLiteral("rules[0].targets"));
    // 元素空串 / 非法字符（组列表无此组，格式也非法）→ 报错
    expectLoadError(dir, rulesBase.arg(QStringLiteral("[\"\"]")), QStringLiteral("rules[0].targets[0]"));
    expectLoadError(dir, rulesBase.arg(QStringLiteral("[\"NO SUCH GROUP\"]")),
                    QStringLiteral("rules[0].targets[0]"));
    // 元素类型错
    expectLoadError(dir, rulesBase.arg(QStringLiteral("[42]")), QStringLiteral("rules[0].targets[0]"));
    // 合法组合：组名 + ALL + 客户端 ID 混写放行
    RouteConfig cfg;
    std::optional<ConfigFieldError> err;
    QVERIFY(loadRoutes(dir, rulesBase.arg(QStringLiteral(R"(["SIM", "ALL", "CLIENT-01"])")), cfg, err));
    QCOMPARE(cfg.rules[0].targets.size(), size_t(3));
}

// ---- 规则匹配 ----

// 优先级升序首条命中：同一消息匹配多条规则，只执行优先级最小者（一条消息一个确定结果）。
// 规则表已按优先级排序（loadRoutesConfig 排序保证，排序行为见 validConfigParsesAndSorts）——
// 匹配器顺序扫描取首条命中；此处直接构造排序后形态
void RuleMatcherTest::priorityAscendingFirstMatch() {
    RouteConfig cfg;
    cfg.groups = {"SIM"};
    cfg.rules = {
        makeRule(10, 0x1001, std::nullopt, {"T1"}),  // 优先级最小，首条命中
        makeRule(20, 0x1001, std::nullopt, {"T2"}),
        makeRule(30, 0x1001, std::nullopt, {"T3"}),
    };
    const RouteMatch m = matchRule(cfg, 0x1001, "SRC-01", "SIM");
    QVERIFY(m.matched);
    QCOMPARE(m.priority, 10);
    QCOMPARE(m.ruleIndex, 0);  // 首条匹配即生效（后两条同消息规则不执行）
}

// 消息 ID：具体十六进制精确匹配 / "*" 通配（含用户区）/ 不匹配 → 未命中
void RuleMatcherTest::msgIdExactAndWildcard() {
    RouteConfig cfg;
    cfg.rules = {
        makeRule(10, 0x1001, std::nullopt, {"T"}),   // 具体 ID
        makeRule(20, std::nullopt, std::nullopt, {"T"}),  // "*" 通配
    };
    // 具体 ID 精确命中（ruleIndex 0）
    const RouteMatch exact = matchRule(cfg, 0x1001, std::nullopt, std::nullopt);
    QVERIFY(exact.matched);
    QCOMPARE(exact.ruleIndex, 0);
    // 通配命中具体规则未覆盖的 ID（ruleIndex 1）
    const RouteMatch wild = matchRule(cfg, 0x1203, std::nullopt, std::nullopt);
    QVERIFY(wild.matched);
    QCOMPARE(wild.ruleIndex, 1);
    // 通配覆盖用户区（0xF000–0xFFFF 属业务消息，spec：通配匹配全部业务区消息）
    QVERIFY(matchRule(cfg, 0xF001, std::nullopt, std::nullopt).matched);
    // 无规则匹配 → 未命中
    RouteConfig empty;
    QVERIFY(!matchRule(empty, 0x1001, std::nullopt, std::nullopt).matched);
}

// 控制区/保留 ID 硬性豁免：即使存在匹配规则也永不命中（控制消息由会话层直接处理）
void RuleMatcherTest::controlReservedNeverMatch() {
    RouteConfig cfg;
    cfg.rules = {makeRule(10, std::nullopt, std::nullopt, {"T"})};  // 通配规则，本可匹配一切
    // 控制区（0x0001–0x0FFF）与保留 ID（0x0000）一律未命中
    QVERIFY(!matchRule(cfg, kMsgIdRegRequest, std::nullopt, std::nullopt).matched);
    QVERIFY(!matchRule(cfg, kMsgIdHeartbeat, std::nullopt, std::nullopt).matched);
    QVERIFY(!matchRule(cfg, 0x0FFF, std::nullopt, std::nullopt).matched);
    QVERIFY(!matchRule(cfg, 0x0000, std::nullopt, std::nullopt).matched);
    // 业务区下限 0x1000 起正常路由
    QVERIFY(matchRule(cfg, 0x1000, std::nullopt, std::nullopt).matched);
}

// 来源三态：客户端 ID 精确（先 ID）/ 组名（组全部成员）/ 空或 "*" = ANY；不匹配 → 未命中
void RuleMatcherTest::sourceThreeStates() {
    // 来源约束：仅 ID 精确命中
    RouteConfig idRule;
    idRule.rules = {makeRule(10, 0x1001, "CLIENT-A", {"T"})};
    QVERIFY(matchRule(idRule, 0x1001, "CLIENT-A", "SIM").matched);     // ID 精确命中
    QVERIFY(!matchRule(idRule, 0x1001, "CLIENT-B", "SIM").matched);    // 不同 ID 不命中
    QVERIFY(!matchRule(idRule, 0x1001, std::nullopt, std::nullopt).matched);  // 身份缺失不命中

    // 来源约束：组名 → 组全部成员命中
    RouteConfig groupRule;
    groupRule.rules = {makeRule(10, 0x1001, "RADAR", {"T"})};
    QVERIFY(matchRule(groupRule, 0x1001, "CLIENT-B", "RADAR").matched);
    QVERIFY(matchRule(groupRule, 0x1001, "CLIENT-C", "RADAR").matched);  // 组内任一成员
    QVERIFY(!matchRule(groupRule, 0x1001, "CLIENT-A", "SIM").matched);   // 他组不命中

    // 来源缺省与 "*"：ANY
    RouteConfig anyRule;
    anyRule.rules = {makeRule(10, 0x1001, std::nullopt, {"T"})};
    QVERIFY(matchRule(anyRule, 0x1001, "ANY-01", "SIM").matched);
    RouteConfig starRule;
    starRule.rules = {makeRule(10, 0x1001, "*", {"T"})};
    QVERIFY(matchRule(starRule, 0x1001, "ANY-01", "SIM").matched);
    // 组名约束下先 ID 后组：src 与 ID 同名时按 ID 命中（结果等价，语义确定性）
    RouteConfig bothRule;
    bothRule.rules = {makeRule(10, 0x1001, "CLIENT-A", {"T"})};
    QVERIFY(matchRule(bothRule, 0x1001, "CLIENT-A", "CLIENT-A").matched);
}

// 命中结果可观测：RouteMatch 携带命中规则优先级 + 规则序号（监控/日志展示数据源）。
// 注意：优先级升序首条命中语义下，优先级更高的通配规则会先于具体规则命中同一消息——
// 本用例将具体规则置于更高优先级（p10），验证两条规则各自命中时携带自身的序号与优先级
void RuleMatcherTest::matchResultObservable() {
    RouteConfig cfg;
    cfg.rules = {
        makeRule(10, 0x1001, std::nullopt, {"T"}),       // 具体 ID，优先级 10 → 序号 0
        makeRule(20, std::nullopt, std::nullopt, {"T"}), // 通配，优先级 20 → 序号 1
    };
    // 具体规则命中（规则序号 0，priority 10）
    const RouteMatch m1 = matchRule(cfg, 0x1001, std::nullopt, std::nullopt);
    QVERIFY(m1.matched);
    QCOMPARE(m1.ruleIndex, 0);
    QCOMPARE(m1.priority, 10);
    // 通配规则命中（规则序号 1，priority 20：具体规则不匹配 0x1203，落到通配）
    const RouteMatch m2 = matchRule(cfg, 0x1203, std::nullopt, std::nullopt);
    QVERIFY(m2.matched);
    QCOMPARE(m2.ruleIndex, 1);
    QCOMPARE(m2.priority, 20);
    // 未命中：matched=false，序号与优先级为 -1
    const RouteMatch m3 = matchRule(cfg, 0x0001, std::nullopt, std::nullopt);
    QVERIFY(!m3.matched);
    QCOMPARE(m3.ruleIndex, -1);
    QCOMPARE(m3.priority, -1);
}

// 禁用规则跳过匹配（ticket 23）：enabled=false 规则视为不在规则表中——
// 同消息落到后续启用规则；仅禁用规则存在时未命中（消息走 defaultAction）。
// 规则表为排序后形态（loadRoutesConfig 排序保证）
void RuleMatcherTest::disabledRuleSkippedInMatch() {
    RouteConfig cfg;
    cfg.groups = {"SIM"};
    // 场景 1：禁用规则（优先级更小）不拦截——消息命中后续启用规则（ruleIndex 1）
    RouteRule disabled = makeRule(10, 0x1001, std::nullopt, {"T-DISABLED"});
    disabled.enabled = false;
    cfg.rules = {disabled, makeRule(20, 0x1001, std::nullopt, {"T2"})};
    const RouteMatch m1 = matchRule(cfg, 0x1001, "SRC-01", "SIM");
    QVERIFY(m1.matched);
    QCOMPARE(m1.ruleIndex, 1);  // 禁用规则跳过，命中启用规则
    QCOMPARE(m1.priority, 20);
    // 场景 2：仅禁用规则 → 未命中（消息走 defaultAction）
    RouteConfig onlyDisabled;
    onlyDisabled.rules = {disabled};
    QVERIFY(!matchRule(onlyDisabled, 0x1001, "SRC-01", "SIM").matched);
    // 场景 3：禁用具体规则 + 启用通配规则 → 通配规则命中（禁用规则不拦截通配）
    RouteConfig wildAfter;
    wildAfter.rules = {disabled, makeRule(20, std::nullopt, std::nullopt, {"T3"})};
    const RouteMatch m3 = matchRule(wildAfter, 0x1001, "SRC-01", "SIM");
    QVERIFY(m3.matched);
    QCOMPARE(m3.ruleIndex, 1);
    QCOMPARE(m3.priority, 20);
}
