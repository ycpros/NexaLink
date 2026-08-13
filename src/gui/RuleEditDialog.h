/**
 * @file RuleEditDialog.h
 * @brief 路由规则编辑对话框：优先级/消息 ID/来源/目标/启用字段 + 即时校验（ticket 24 新增与编辑共用）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QDialog>

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "router/RuleMatcher.h"  // RouteRule（编辑对象；校验与引擎同源——parseMsgIdText/isValidIdentifier）

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

// 路由规则编辑对话框（消息路由页「新增规则」/「编辑规则」入口）。
// 字段（与 routes.json 规则行一一对应）：优先级（正整数 0–1000000，QSpinBox 约束）、
// 消息 ID（"*" 或 0x 前缀十六进制 1–4 位；控制/保留区 ID 拒绝——与启动校验同语义）、
// 来源（留空 = ANY；客户端 ID / 组名，[A-Za-z0-9_-] 1–32）、
// 目标（逗号分隔数组：ALL / 组名（须在组列表）/ 客户端 ID 格式混写，组存在性即时校验）、
// 启用开关（enabled）。
// 即时校验（ticket 24：保存时校验失败不写盘由引擎兜底，对话框内先行拦截常见错误——
// 输入变化即重算各字段错误文本，错误行内红字提示 + 「确定」按钮禁用，减少保存往返）。
// 校验规则与引擎启动校验链同源（parseMsgIdText / isValidRuleTarget / isValidIdentifier /
// classifyMessage——均为引擎公共函数或协议头，单一来源不漂移）。
// 线程安全：QWidget 约束，仅 GUI 线程使用。
class RuleEditDialog : public QDialog {
    Q_OBJECT

public:
    // 构造。initial: 初始规则（新增 = RouteRule{} 默认值；编辑 = 当前行规则）；groups: 组列表
    // （目标组名存在性校验数据源，来自页面草稿快照）；editing: true = 编辑模式（标题「编辑规则」）
    explicit RuleEditDialog(const nexalink::RouteRule& initial,
                            const std::unordered_set<std::string>& groups, bool editing,
                            QWidget* parent = nullptr);

    // 编辑结果（QDialog::Accepted 后读取；字段已即时校验，rule() 恒为合法值）。
    // msgId 归一：通配 "*" → nullopt；具体值大写 0x 前缀（与写回序列化同形）。
    // 来源归一：空或 "*" → nullopt（ANY，与展示层 ANY 三态一致）
    nexalink::RouteRule rule() const;

private:
    // 即时校验入口（任一输入变化触发）：重算各字段错误文本 → 行内红字标签 + 「确定」使能。
    // 解析结果（msgId 值 / 目标数组）同步缓存——rule() 直接取缓存，组装零校验
    void validateAll();

    // 单一字段校验（返回错误文本；空 = 合法）。msgId: 通配/0x 格式 + 控制区豁免；
    // source: 空/*/ID 格式；targets: 逗号分隔数组逐元素三选一（ALL/组/ID 格式）
    QString validateMsgId();
    QString validateSource();
    QString validateTargets();

    // 来源输入归一（空或 "*" → nullopt；其余原样）——rule() 组装用
    std::optional<std::string> normalizedSource() const;

    // 输入控件与错误标签（GUI 线程独占；accessibleName 定位——UIA 验收按名寻址）
    QSpinBox* m_prioritySpin = nullptr;   // 优先级（QSpinBox 0–1000000，正整数约束）
    QLineEdit* m_msgIdEdit = nullptr;     // 消息 ID（"*" / 0x 前缀十六进制）
    QLineEdit* m_sourceEdit = nullptr;    // 来源（留空 = ANY）
    QLineEdit* m_targetsEdit = nullptr;   // 目标（逗号分隔数组）
    QCheckBox* m_enabledCheck = nullptr;  // 启用开关（enabled）
    QLabel* m_msgIdError = nullptr;       // 消息 ID 行内错误（红字；空文本隐藏）
    QLabel* m_sourceError = nullptr;      // 来源行内错误
    QLabel* m_targetsError = nullptr;     // 目标行内错误
    QPushButton* m_okButton = nullptr;    // 「确定」（全部字段合法才使能）

    std::unordered_set<std::string> m_groups;  // 组列表（目标组名存在性校验数据源；构造时拷贝）
    std::optional<uint16_t> m_msgIdValue;      // 解析后的消息 ID 值（校验通过时更新；nullopt = 通配）
    std::vector<std::string> m_targetsValue;   // 解析后的目标数组（校验通过时更新）
};
