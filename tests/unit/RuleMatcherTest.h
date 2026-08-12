/**
 * @file RuleMatcherTest.h
 * @brief 路由规则匹配器单元测试类：routes.json 加载校验与优先级首条匹配（ticket 13 单元层）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 规则匹配器测试：配置校验（组列表/规则行结构/控制区 ID fail-fast/目标指向不存在组）与
// 匹配语义（优先级升序首条命中/msgId 通配/来源三态/控制区豁免/命中结果可观测），
// 覆盖 ticket 13 验收的纯逻辑部分（spec 单元 seam：RuleMatcher）。
// 入口在 TestMain.cpp 聚合注册。
class RuleMatcherTest : public QObject {
    Q_OBJECT

private slots:
    // ---- routes.json 加载与启动校验（fail-fast）----
    void validConfigParsesAndSorts();     // 合法配置：组列表/规则字段解析 + 优先级稳定升序排序
    void missingGroupsFails();            // 缺 groups → 启动校验报错
    void invalidGroupsEntryFails();       // 组元素非法格式 / 保留字 "ALL" → 报错
    void defaultActionValidated();        // defaultAction 缺省 drop / 非法值报错
    void ruleFieldMissingFails();         // 规则行缺 priority / msgId / targets → 报错
    void invalidMsgIdFails();             // msgId 格式非法（无 0x 前缀/非十六进制/超范围）→ 报错
    void controlMsgIdInRuleFails();       // 控制区/保留 ID 出现在规则 → 报错且错误信息含规则位置
    void invalidSrcFails();               // src 非法格式 → 报错
    void invalidTargetsFails();           // targets 空数组 / 元素指向不存在组（非法格式）→ 报错
    void enabledParsedAndDefaulted();     // enabled 可选字段：缺省 true / false 解析 / 类型错报错
    void disabledRuleWithControlMsgIdFails();  // 禁用规则含控制区 ID 仍启动校验报错（防禁用规避）
    // ---- 规则匹配（优先级升序首条命中）----
    void priorityAscendingFirstMatch();   // 同消息多规则：只执行优先级最小者
    void msgIdExactAndWildcard();         // 具体十六进制 / "*" 通配（含用户区）/ 不匹配
    void controlReservedNeverMatch();     // 控制区/保留 ID 硬性豁免，永不进路由
    void sourceThreeStates();             // 来源：客户端 ID 精确 / 组名 / ANY（空与 "*"）/ 不匹配
    void matchResultObservable();         // 命中结果携带 priority + 规则序号（可观测）
    void disabledRuleSkippedInMatch();    // 禁用规则跳过匹配：落到后续规则或 defaultAction
};
