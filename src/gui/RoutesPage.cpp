/**
 * @file RoutesPage.cpp
 * @brief 消息路由页实现：规则表卡片（工具条 + 表格）+ 路由模型卡片布局、草稿编辑与保存流程。
 *
 * @project NexaLink Server
 */

#include "RoutesPage.h"

#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>  // stable_sort（草稿规则按优先级稳定排序）
#include <optional>   // routeConfig 返回值判定（nullopt = 未启动）

#include "EngineBridge.h"
#include "Format.h"                // formatMessageName（规则摘要消息名展示）
#include "RuleEditDialog.h"        // 新增/编辑对话框（字段即时校验，ticket 24）
#include "RoutesTableModel.h"

namespace {

// 路由模型示意文本行（静态文本组件，grilling Q10-5 定案；与原型 routes 页路由模型区一致——
// Source Session → Protocol Decoder → Message Dispatcher → 单播/组播/广播/本地处理；
// 中文展示 + 树形箭头，等宽字体对齐）
const char* const kModelLines[] = {
    "来源会话",
    "  ↓",
    "协议解码",
    "  ↓",
    "消息分发",
    "  ├─ 单播 → 客户端 ID",
    "  ├─ 组播 → 分组",
    "  ├─ 广播 → 全部会话",
    "  └─ 本地处理 → 业务逻辑",
};

// 路由模型卡片样式（terminal 风格：暗底 + 描边圆角 + 等宽字体——与统计卡同层级视觉）
const char kModelCardStyle[] =
    "QFrame#routeModelBox { background: #0f141b; border: 1px solid #2d3642;"
    "                       border-radius: 8px; }";

// 未启动提示（配置生命周期 = 运行期：未启动/已停止时规则表无数据，诚实提示而非空表猜测）
const char kStartHint[] = "启动服务器后加载路由配置";

// 未保存更改提示（编辑操作置位；橙色——与状态 pill 停止红同色系警示语义）
const char kDirtyHint[] = "● 未保存的更改";

// 保存成功提示（写回完成 → 重启生效，ADR 0004；绿色——与状态 pill 运行绿同色系确认语义）
const char kSavedHint[] = "已保存，重启后生效";

// 工具条按钮样式（紧凑分隔：无边框 + 悬浮高亮——暗色主题下工具栏惯例；QSS 统一按钮族）
const char kToolButtonStyle[] =
    "QPushButton { background: transparent; border: 1px solid #2d3642; border-radius: 4px;"
    "              padding: 4px 10px; color: #d6dee8; }"
    "QPushButton:hover { background: #1c242e; border-color: #3d4a58; }"
    "QPushButton:disabled { color: #55606d; border-color: #232b34; }";

}  // namespace

RoutesPage::RoutesPage(EngineBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge) {
    // 页面布局（与原型 routes 页 split 结构一致）：左「消息路由规则」卡片 + 右「路由模型」卡片
    auto* rootLayout = new QHBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    rootLayout->addWidget(buildRulesCard(), 3);  // 规则表卡片占 3/5（主内容）
    rootLayout->addWidget(buildModelCard(), 2);  // 路由模型卡片占 2/5
}

// 左侧「消息路由规则」卡片：工具条（新增/编辑/删除/启用禁用/保存 + 状态提示）+
// 规则表视图（五列单选 + 禁用行标灰）+ 未启动提示
QWidget* RoutesPage::buildRulesCard() {
    auto* card = new QGroupBox(QStringLiteral("消息路由规则"), this);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(8);

    // 工具条：编辑操作按钮组 + 保存 + 状态提示（布局：按钮左齐，状态提示右齐弹性区）
    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(6);
    m_addButton = new QPushButton(QStringLiteral("新增"), card);
    m_editButton = new QPushButton(QStringLiteral("编辑"), card);
    m_deleteButton = new QPushButton(QStringLiteral("删除"), card);
    m_toggleButton = new QPushButton(QStringLiteral("启用/禁用"), card);
    m_saveButton = new QPushButton(QStringLiteral("保存"), card);
    for (QPushButton* button :
         {m_addButton, m_editButton, m_deleteButton, m_toggleButton, m_saveButton}) {
        button->setStyleSheet(QString::fromLatin1(kToolButtonStyle));
        toolbar->addWidget(button);
    }
    // 保存状态提示（「未保存的更改」/「已保存，重启后生效」；常态隐藏——见 setDirty/onSave）。
    // 不设 accessibleName：UIA Name 优先取 accessibleName，设了动态文本不可见（UIA 按文本定位）
    m_saveStateLabel = new QLabel(card);
    toolbar->addStretch(1);
    toolbar->addWidget(m_saveStateLabel);
    layout->addLayout(toolbar);

    // 工具条按钮 → 本页面: 编辑操作（新增/编辑/删除/启用禁用/保存；按钮使能见 updateButtons）
    connect(m_addButton, &QPushButton::clicked, this, &RoutesPage::onAddRule);
    connect(m_editButton, &QPushButton::clicked, this, &RoutesPage::onEditRule);
    connect(m_deleteButton, &QPushButton::clicked, this, &RoutesPage::onDeleteRule);
    connect(m_toggleButton, &QPushButton::clicked, this, &RoutesPage::onToggleEnabled);
    connect(m_saveButton, &QPushButton::clicked, this, &RoutesPage::onSave);

    // 未启动提示（初始可见——服务器未启动时规则表无数据源）
    m_hintLabel = new QLabel(QString::fromUtf8(kStartHint), card);
    m_hintLabel->setStyleSheet(QStringLiteral("color: #8a95a3;"));
    m_hintLabel->setAccessibleName(QStringLiteral("路由规则提示"));
    layout->addWidget(m_hintLabel);

    // 规则表：模型（草稿全量替换）+ 单选视图（编辑操作定位行——ticket 24 行选择语义）
    m_model = new RoutesTableModel(this);
    m_view = new QTableView(card);
    m_view->setModel(m_model);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->verticalHeader()->setVisible(false);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);  // 单选：编辑/删除/切换定位行
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setAlternatingRowColors(true);  // 暗色主题交替行底色（palette AlternateBase）
    // 列宽：优先级/状态窄列固定，消息/来源/目标弹性分配（内容展示友好）
    m_view->setColumnWidth(RoutesTableModel::ColPriority, 70);
    m_view->setColumnWidth(RoutesTableModel::ColStatus, 70);
    m_view->horizontalHeader()->setSectionResizeMode(RoutesTableModel::ColPriority,
                                                     QHeaderView::Fixed);
    m_view->horizontalHeader()->setSectionResizeMode(RoutesTableModel::ColStatus,
                                                     QHeaderView::Fixed);
    m_view->horizontalHeader()->setSectionResizeMode(RoutesTableModel::ColMsgId,
                                                     QHeaderView::Interactive);
    m_view->horizontalHeader()->setSectionResizeMode(RoutesTableModel::ColSource,
                                                     QHeaderView::Interactive);
    m_view->horizontalHeader()->setSectionResizeMode(RoutesTableModel::ColTargets,
                                                     QHeaderView::Stretch);
    // 视图选中变化 → 编辑按钮使能同步（编辑/删除/启用禁用依赖选中行；无选中即禁用）
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, [this](const QItemSelection&, const QItemSelection&) { updateButtons(); });
    layout->addWidget(m_view, 1);
    return card;
}

// 右侧「路由模型」卡片：静态文本示意（terminal 风格逐行；来源会话→协议解码→消息分发→
// 单播/组播/广播/本地处理——原型 routes 页路由模型区，grilling Q10-5：静态文本组件）
QWidget* RoutesPage::buildModelCard() {
    auto* card = new QGroupBox(QStringLiteral("路由模型"), this);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(8);

    auto* box = new QFrame(card);
    box->setObjectName(QStringLiteral("routeModelBox"));
    box->setStyleSheet(QString::fromLatin1(kModelCardStyle));
    auto* boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(14, 12, 14, 12);
    boxLayout->setSpacing(2);

    // 等宽字体逐行渲染（终端风格；树形箭头与层级缩进对齐——静态内容，无交互）
    QFont mono(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    for (const char* line : kModelLines) {
        auto* label = new QLabel(QString::fromUtf8(line), box);
        label->setFont(mono);
        label->setStyleSheet(QStringLiteral("color: #9aa7b4; font-size: 13px;"));
        boxLayout->addWidget(label);
    }
    boxLayout->addStretch(1);
    layout->addWidget(box, 1);
    return card;
}

// 服务器启动成功：拉取引擎路由配置快照 → 草稿 = 快照（编辑基准线）→ 规则表填充；
// 保存状态提示复位（上次「已保存，重启后生效」的使命在重启后完成——引擎已加载新配置）
void RoutesPage::onServerStarted() {
    const auto cfg = m_bridge->routeConfig();
    if (!cfg.has_value()) {
        // 防御：启动成功但快照缺失（理论不可达——routeConfig 生命周期 = 运行期），
        // 保持提示态，不展示空表猜测
        m_draft.reset();
        setHintVisible(true);
        m_model->clearRows();
        updateButtons();
        return;
    }
    m_draft = *cfg;  // 草稿 = 引擎加载的权威配置（含启用状态；规则表已排序）
    m_model->applyRouteConfig(*cfg);
    m_running = true;
    setDirty(false);  // 内部同步按钮状态（m_running 已置位——见 setDirty 注释）
    setHintVisible(false);
}

// 服务器已停止：清空草稿与规则表 + 显示提示（配置生命周期 = 运行期——停止后无配置可展示；
// 未保存草稿随停止丢弃（诚实语义：停止前未保存 = 编辑未生效——保存与重启是完整运维路径））
void RoutesPage::onServerStopped() {
    m_draft.reset();
    m_model->clearRows();
    m_running = false;
    setDirty(false);  // 内部同步按钮状态（m_running 已复位——见 setDirty 注释）
    setHintVisible(true);
}

// 「新增规则」：编辑对话框（默认值）→ 接受后入草稿并稳定排序（同优先级保持添加顺序，
// 与引擎启动加载排序语义一致——写盘顺序 = 展示顺序 = 生效顺序，先添加者优先）
void RoutesPage::onAddRule() {
    if (!m_draft.has_value()) {
        return;  // 防御：服务器未启动无草稿（按钮已禁用，理论不可达）
    }
    RuleEditDialog dlg(nexalink::RouteRule{}, m_draft->groups, false, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;  // 取消：无动作
    }
    m_draft->rules.push_back(dlg.rule());
    sortDraftRules();
    m_model->applyRouteConfig(*m_draft);
    setDirty(true);  // 内部同步按钮状态（见 setDirty 注释）
}

// 「编辑规则」：选中行 → 编辑对话框（当前值）→ 接受后替换草稿行（行位置不变——
// 优先级可能变化，替换后整体稳定排序，行号即新位置）
void RoutesPage::onEditRule() {
    const int row = selectedRow();
    if (row < 0 || !m_draft.has_value()) {
        return;  // 无选中行（按钮已禁用）或未启动：无动作
    }
    RuleEditDialog dlg(m_draft->rules[static_cast<size_t>(row)], m_draft->groups, true, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;  // 取消：无动作
    }
    m_draft->rules[static_cast<size_t>(row)] = dlg.rule();
    sortDraftRules();
    m_model->applyRouteConfig(*m_draft);
    setDirty(true);  // 内部同步按钮状态（见 setDirty 注释）
}

// 「删除规则」：确认对话框（规则摘要 + 保存后生效说明——删除结果同样重启生效，
// 避免运维误删后以为立即生效）→ 确认后移除草稿行并选中相邻行。
// 按钮显式中文「删除/取消」（QMessageBox::question 的 Yes/No 依赖 Qt 翻译——主程序未
// 加载 qm 时为英文按钮，中文界面不协调；手动构造 addButton 文本明确）
void RoutesPage::onDeleteRule() {
    const int row = selectedRow();
    if (row < 0 || !m_draft.has_value()) {
        return;  // 无选中行（按钮已禁用）或未启动：无动作
    }
    const nexalink::RouteRule& rule = m_draft->rules[static_cast<size_t>(row)];
    QMessageBox box(QMessageBox::Question, QStringLiteral("删除规则"),
                    QStringLiteral("确定删除规则「%1」吗？\n\n删除结果保存并重启服务器后生效。")
                        .arg(ruleSummary(rule)),
                    QMessageBox::NoButton, this);
    QPushButton* deleteButton = box.addButton(QStringLiteral("删除"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(deleteButton);
    box.exec();
    if (box.clickedButton() != deleteButton) {
        return;  // 取消：无动作
    }
    m_draft->rules.erase(m_draft->rules.begin() + row);
    m_model->applyRouteConfig(*m_draft);
    setDirty(true);  // 内部同步按钮状态（见 setDirty 注释）
    // 删除后选中相邻行（焦点保持——表格重置后行号基于剩余行；无剩余行则无选中）
    selectRow(std::min(row, static_cast<int>(m_draft->rules.size()) - 1));
}

// 「启用/禁用」：切换选中行 enabled（消费 ticket 23 字段——禁用规则跳过匹配；
// 切换结果保存后重启生效，表格标灰随草稿刷新即时可见）
void RoutesPage::onToggleEnabled() {
    const int row = selectedRow();
    if (row < 0 || !m_draft.has_value()) {
        return;  // 无选中行（按钮已禁用）或未启动：无动作
    }
    nexalink::RouteRule& rule = m_draft->rules[static_cast<size_t>(row)];
    rule.enabled = !rule.enabled;
    m_model->applyRouteConfig(*m_draft);
    selectRow(row);
    setDirty(true);  // 内部同步按钮状态（见 setDirty 注释；selectRow 触发选中变化二次同步，无妨）
}

// 「保存」：草稿经引擎 API 校验 + 写回 routes.json（引擎侧：校验复用启动校验链、
// 失败不写盘、.bak 备份 + 原子写）。成功 → 「已保存，重启后生效」提示 + 状态栏反馈；
// 失败 → 错误对话框（field 定位具体规则字段 + 中文详情，原文件未改动）
void RoutesPage::onSave() {
    if (!m_draft.has_value()) {
        return;  // 防御：未启动无草稿（按钮已禁用，理论不可达）
    }
    const auto err = m_bridge->saveRouteRules(m_draft->rules);
    if (err.has_value()) {
        // 校验失败不写盘：错误定位到具体规则/字段（如 "rules[2].msgId"——ticket 24 验收；
        // field 为空 = 文件级错误（写盘失败），省略 ": " 前缀避免双冒号）
        std::string detailText;
        detailText = err->field.empty() ? err->reason : err->field + ": " + err->reason;
        const QString detail = QString::fromStdString(detailText);
        QMessageBox::warning(this, QStringLiteral("保存失败"),
                             QStringLiteral("路由规则保存失败：\n%1\n\n原文件未改动。")
                                 .arg(detail));
        emit statusMessage(QStringLiteral("路由规则保存失败：%1").arg(detail));
        return;
    }
    setDirty(false);
    // 保存成功提示（常驻直至下次编辑/重启——重启生效语义的界面锚点，ADR 0004）
    m_saveStateLabel->setText(QString::fromUtf8(kSavedHint));
    m_saveStateLabel->setStyleSheet(QStringLiteral("color: #41d17d;"));
    m_saveStateLabel->show();
    emit statusMessage(QStringLiteral("路由规则已保存，重启后生效"));
}

// 提示可见性切换（未启动/已停止：提示可见；运行中：表格即数据，隐藏提示）
void RoutesPage::setHintVisible(bool visible) {
    m_hintLabel->setVisible(visible);
}

// 选中行刷新（表格 applyRouteConfig 全量重置后恢复选中——编辑/切换/删除后的焦点保持；
// 行号越界时无选中（无剩余行））
void RoutesPage::selectRow(int row) {
    if (row < 0 || m_model->rowCount() <= row) {
        m_view->clearSelection();
        return;
    }
    const QModelIndex index = m_model->index(row, 0);
    m_view->setCurrentIndex(index);
    m_view->selectionModel()->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
}

// 当前选中行（单选模式：选中项集取首项行号；无选中返回 -1）
int RoutesPage::selectedRow() const {
    const QModelIndexList selected = m_view->selectionModel()->selectedRows();
    return selected.isEmpty() ? -1 : selected.first().row();
}

// 编辑状态同步（按钮使能矩阵）：
// 新增/保存 = 运行中（保存另需有未保存更改——没改无需保存）；
// 编辑/删除/启用禁用 = 运行中 + 有选中行；「启用/禁用」文本随选中行状态动态（选中启用行
// →「禁用」，选中禁用行 →「启用」——操作意图直白，无选中显示默认文本）
void RoutesPage::updateButtons() {
    const bool running = m_running;
    const bool hasSelection = selectedRow() >= 0;
    m_addButton->setEnabled(running);
    m_editButton->setEnabled(running && hasSelection);
    m_deleteButton->setEnabled(running && hasSelection);
    m_toggleButton->setEnabled(running && hasSelection);
    m_saveButton->setEnabled(running && m_dirty);
    // 「启用/禁用」动态文本（选中行的 enabled 语义；无选中/未启动保持默认文本）
    if (running && hasSelection && m_draft.has_value()) {
        const nexalink::RouteRule& rule =
            m_draft->rules[static_cast<size_t>(selectedRow())];
        m_toggleButton->setText(rule.enabled ? QStringLiteral("禁用") : QStringLiteral("启用"));
    } else {
        m_toggleButton->setText(QStringLiteral("启用/禁用"));
    }
}

// 未保存更改标记维护：置位显示「● 未保存的更改」（橙色警示）；复位隐藏状态提示——
// 保存成功后的「已保存，重启后生效」由 onSave 直接设置（不经本函数，防覆盖）；
// 按钮状态随标记刷新（保存按钮 = 有未保存更改才可用——保存成功后立即禁用，防重复保存）
void RoutesPage::setDirty(bool dirty) {
    m_dirty = dirty;
    if (dirty) {
        m_saveStateLabel->setText(QString::fromUtf8(kDirtyHint));
        m_saveStateLabel->setStyleSheet(QStringLiteral("color: #f0a04b;"));
        m_saveStateLabel->show();
    } else {
        m_saveStateLabel->clear();
        m_saveStateLabel->hide();
    }
    updateButtons();
}

// 规则摘要（删除确认对话框展示）：优先级 / 消息名（或 *）/ 来源 / 目标——
// 展示形式与表格一致（formatRuleSource/Target + formatMessageName 单一来源）
QString RoutesPage::ruleSummary(const nexalink::RouteRule& rule) const {
    QString msg = rule.msgId.has_value() ? nexalink_gui::formatMessageName(*rule.msgId)
                                         : QStringLiteral("*");
    QStringList targetParts;
    targetParts.reserve(static_cast<int>(rule.targets.size()));
    for (const std::string& target : rule.targets) {
        targetParts.append(nexalink_gui::formatRuleTarget(target, m_draft->groups));
    }
    return QStringLiteral("优先级 %1，消息 %2，来源 %3，目标 %4")
        .arg(rule.priority)
        .arg(msg)
        .arg(nexalink_gui::formatRuleSource(rule.src, m_draft->groups))
        .arg(targetParts.join(QStringLiteral(", ")));
}

// 草稿规则稳定排序（同优先级保持当前顺序——与引擎启动加载 stable_sort 语义一致；
// 写盘顺序 = 展示顺序 = 生效顺序，确定性由稳定排序保证）
void RoutesPage::sortDraftRules() {
    std::stable_sort(m_draft->rules.begin(), m_draft->rules.end(),
                     [](const nexalink::RouteRule& a, const nexalink::RouteRule& b) {
                         return a.priority < b.priority;
                     });
}
