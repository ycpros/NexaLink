/**
 * @file RuleEditDialog.cpp
 * @brief 路由规则编辑对话框实现：字段布局、即时校验（与引擎校验链同源）、结果组装。
 *
 * @project NexaLink Server
 */

#include "RuleEditDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Format.h"                       // formatMsgIdHex（编辑回填十六进制展示）
#include "protocol/Identifier.h"          // isValidIdentifier（来源格式校验，与引擎同源）
#include "protocol/MessageRegistry.h"     // classifyMessage（控制/保留区 ID 拒绝，与启动校验同语义）

using namespace nexalink;

// ---- 构造与布局 ----

RuleEditDialog::RuleEditDialog(const RouteRule& initial,
                               const std::unordered_set<std::string>& groups, bool editing,
                               QWidget* parent)
    : QDialog(parent), m_groups(groups) {
    setWindowTitle(editing ? QStringLiteral("编辑规则") : QStringLiteral("新增规则"));
    setModal(true);
    // 固定宽度：五个字段 + 行内错误标签的舒适排版（窄了错误文本换行）
    setMinimumWidth(420);

    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    auto* form = new QFormLayout;
    form->setSpacing(10);

    // 优先级：正整数（0–1000000，与引擎校验范围一致；QSpinBox 天然约束）
    m_prioritySpin = new QSpinBox(this);
    m_prioritySpin->setRange(0, 1000000);
    m_prioritySpin->setValue(initial.priority);
    m_prioritySpin->setAccessibleName(QStringLiteral("优先级输入"));
    form->addRow(QStringLiteral("优先级"), m_prioritySpin);

    // 消息 ID：通配 "*" 或 0x 前缀十六进制（1–4 位）；回填用 formatMsgIdHex（展示形式：
    // 小写字母与监控页同源——写回序列化时引擎归一为大写 0x 前缀，两种形式各自语义确定）
    m_msgIdEdit = new QLineEdit(this);
    m_msgIdEdit->setPlaceholderText(QStringLiteral("* 或 0x1001"));
    m_msgIdEdit->setText(initial.msgId.has_value()
                             ? nexalink_gui::formatMsgIdHex(*initial.msgId)
                             : QStringLiteral("*"));
    m_msgIdEdit->setAccessibleName(QStringLiteral("消息ID输入"));
    m_msgIdError = new QLabel(this);
    m_msgIdError->setStyleSheet(QStringLiteral("color: #ff6577;"));
    // 错误标签不设 accessibleName：UIA Name 优先取 accessibleName，设了动态错误文本
    // 不可见（UIA 按错误文本定位——与 RoutesPage 保存状态提示同款，ticket 24 调试落库）
    m_msgIdError->hide();
    form->addRow(QStringLiteral("消息 ID"), m_msgIdEdit);
    form->addRow(QString(), m_msgIdError);

    // 来源：留空 = ANY；客户端 ID / 组名（[A-Za-z0-9_-] 1–32；"*" 输入归一为 ANY）
    m_sourceEdit = new QLineEdit(this);
    m_sourceEdit->setPlaceholderText(QStringLiteral("留空 = 任意来源（ANY）"));
    m_sourceEdit->setText(initial.src.has_value() && *initial.src != "*"
                              ? QString::fromStdString(*initial.src)
                              : QString());
    m_sourceEdit->setAccessibleName(QStringLiteral("来源输入"));
    m_sourceError = new QLabel(this);
    m_sourceError->setStyleSheet(QStringLiteral("color: #ff6577;"));
    m_sourceError->hide();  // accessibleName 同 msgId 错误标签——动态错误文本为 UIA Name
    form->addRow(QStringLiteral("来源"), m_sourceEdit);
    form->addRow(QString(), m_sourceError);

    // 目标：逗号分隔数组（ALL / 组名 / 客户端 ID 混写；回填数组合并显示，与表格同形）
    m_targetsEdit = new QLineEdit(this);
    m_targetsEdit->setPlaceholderText(QStringLiteral("多个目标用逗号分隔，如 DISPLAY, ALL"));
    QStringList targetParts;
    targetParts.reserve(static_cast<int>(initial.targets.size()));
    for (const std::string& t : initial.targets) {
        targetParts.append(QString::fromStdString(t));
    }
    m_targetsEdit->setText(targetParts.join(QStringLiteral(", ")));
    m_targetsEdit->setAccessibleName(QStringLiteral("目标输入"));
    m_targetsError = new QLabel(this);
    m_targetsError->setStyleSheet(QStringLiteral("color: #ff6577;"));
    m_targetsError->hide();  // accessibleName 同 msgId 错误标签——动态错误文本为 UIA Name
    form->addRow(QStringLiteral("目标"), m_targetsEdit);
    form->addRow(QString(), m_targetsError);

    // 启用开关（enabled；缺省勾选——schema 缺省 true）
    m_enabledCheck = new QCheckBox(QStringLiteral("启用该规则"), this);
    m_enabledCheck->setChecked(initial.enabled);
    m_enabledCheck->setAccessibleName(QStringLiteral("启用开关"));
    form->addRow(QString(), m_enabledCheck);

    layout->addLayout(form);

    // 确定/取消（「确定」使能由 validateAll 维护——全部字段合法才可保存）
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    m_okButton->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    // 对话框按钮 → 本对话框: 确定接受 / 取消拒绝（标准模态流）
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    // 输入变化 → 即时校验（textChanged/valueChanged；任一字段变更即重算全部——字段少，全量简单确定）
    connect(m_msgIdEdit, &QLineEdit::textChanged, this, [this]() { validateAll(); });
    connect(m_sourceEdit, &QLineEdit::textChanged, this, [this]() { validateAll(); });
    connect(m_targetsEdit, &QLineEdit::textChanged, this, [this]() { validateAll(); });
    connect(m_prioritySpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { validateAll(); });

    validateAll();  // 初始回填后立即校验（编辑模式：既有规则恒合法，确定可用）
}

// 即时校验入口：重算三个字段错误文本 → 红字标签显隐 + 「确定」使能（全部合法才可保存）。
// 解析结果缓存（m_msgIdValue/m_targetsValue）随校验更新——rule() 组装零校验
void RuleEditDialog::validateAll() {
    const QString msgIdError = validateMsgId();
    const QString sourceError = validateSource();
    const QString targetsError = validateTargets();
    // 行内红字错误（空文本隐藏；UIA Name = 错误文本——验收脚本按 accessibleName 定位）
    m_msgIdError->setText(msgIdError);
    m_msgIdError->setVisible(!msgIdError.isEmpty());
    m_sourceError->setText(sourceError);
    m_sourceError->setVisible(!sourceError.isEmpty());
    m_targetsError->setText(targetsError);
    m_targetsError->setVisible(!targetsError.isEmpty());
    // 「确定」使能 = 全部字段合法（即时校验语义：非法输入无法提交，保存往返零失败）
    m_okButton->setEnabled(msgIdError.isEmpty() && sourceError.isEmpty() && targetsError.isEmpty());
}

// 消息 ID 校验：通配 "*" 合法；0x 前缀十六进制（1–4 位）合法且非控制/保留区；
// 控制/保留区 ID 拒绝（与启动校验同语义——控制消息由会话层处理，不得出现在路由规则）
QString RuleEditDialog::validateMsgId() {
    const std::string text = m_msgIdEdit->text().trimmed().toStdString();
    std::optional<uint16_t> parsed;
    if (!parseMsgIdText(text, parsed)) {
        m_msgIdValue.reset();
        return QStringLiteral("格式错误：应为 * 或 0x 前缀十六进制（0x0000–0xFFFF）");
    }
    if (parsed.has_value()) {
        const MessageClass cls = classifyMessage(*parsed);
        if (cls == MessageClass::Control || cls == MessageClass::Reserved) {
            m_msgIdValue.reset();
            return QStringLiteral("保留/控制区消息 ID：控制消息由会话层处理，不得出现在路由规则");
        }
    }
    m_msgIdValue = parsed;  // 合法：缓存解析值（nullopt = 通配 *）
    return QString();
}

// 来源校验：留空或 "*" = ANY（合法）；其余须为合法 ID 格式（[A-Za-z0-9_-] 1–32——
// 客户端 ID 与组名格式同构，与启动校验一致）
QString RuleEditDialog::validateSource() {
    const std::string text = m_sourceEdit->text().trimmed().toStdString();
    if (text.empty() || text == "*") {
        return QString();  // ANY 合法（显示层三态，归一在 rule()）
    }
    if (!isValidIdentifier(text)) {
        return QStringLiteral("格式错误：应为客户端 ID / 组名（[A-Za-z0-9_-] 1–32）或留空（ANY）");
    }
    return QString();
}

// 目标校验：逗号分隔数组逐元素三选一（ALL / 组列表组名 / 合法客户端 ID 格式）——
// 组名不存在且非 ALL 且格式非法 → 报错并定位元素序号；空数组 → 至少一个目标
QString RuleEditDialog::validateTargets() {
    m_targetsValue.clear();
    const QStringList parts =
        m_targetsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return QStringLiteral("至少需要一个目标（ALL / 组名 / 客户端 ID）");
    }
    for (int i = 0; i < parts.size(); ++i) {
        const std::string t = parts[i].trimmed().toStdString();
        // 三选一判定与引擎启动校验同一函数（isValidRuleTarget——单一来源不漂移，ticket 24）
        if (!isValidRuleTarget(t, m_groups)) {
            return QStringLiteral("目标 #%1「%2」不在组列表且不是合法客户端 ID（[A-Za-z0-9_-] 1–32）/ALL")
                .arg(i + 1)
                .arg(QString::fromStdString(t));
        }
        m_targetsValue.push_back(t);  // 合法元素入缓存（rule() 组装数据源）
    }
    return QString();
}

// 来源归一（ANY）：空或 "*" → nullopt；其余原样——rule() 组装用
std::optional<std::string> RuleEditDialog::normalizedSource() const {
    const std::string text = m_sourceEdit->text().trimmed().toStdString();
    if (text.empty() || text == "*") {
        return std::nullopt;
    }
    return text;
}

// 编辑结果组装（QDialog::Accepted 后调用；字段已即时校验，恒为合法值）：
// 优先级 = spin 值；msgId = 缓存（nullopt = 通配）；来源 = 归一（ANY → nullopt）；
// 目标 = 缓存数组；启用 = 开关
RouteRule RuleEditDialog::rule() const {
    RouteRule r;
    r.priority = m_prioritySpin->value();
    r.msgId = m_msgIdValue;
    r.src = normalizedSource();
    r.targets = m_targetsValue;
    r.enabled = m_enabledCheck->isChecked();
    return r;
}
