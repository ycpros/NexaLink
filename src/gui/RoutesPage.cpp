/**
 * @file RoutesPage.cpp
 * @brief 消息路由页实现：规则表卡片 + 路由模型卡片布局、配置快照接线、未启动提示。
 *
 * @project NexaLink Server
 */

#include "RoutesPage.h"

#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QTableView>
#include <QVBoxLayout>

#include <optional>  // routeConfig 返回值判定（nullopt = 未启动）

#include "EngineBridge.h"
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

// 左侧「消息路由规则」卡片：规则表视图（只读五列 + 禁用行标灰）+ 未启动提示
QWidget* RoutesPage::buildRulesCard() {
    auto* card = new QGroupBox(QStringLiteral("消息路由规则"), this);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(8);

    // 未启动提示（初始可见——服务器未启动时规则表无数据源；
    // 提示文本为文件级常量，用 fromUtf8 而非 QStringLiteral（后者要求字面量入参））
    m_hintLabel = new QLabel(QString::fromUtf8(kStartHint), card);
    m_hintLabel->setStyleSheet(QStringLiteral("color: #8a95a3;"));
    m_hintLabel->setAccessibleName(QStringLiteral("路由规则提示"));
    layout->addWidget(m_hintLabel);

    // 规则表：模型（快照全量替换）+ 只读视图（无编辑触发器——页面只读，编辑随 24）
    m_model = new RoutesTableModel(this);
    m_view = new QTableView(card);
    m_view->setModel(m_model);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->verticalHeader()->setVisible(false);
    m_view->setSelectionMode(QAbstractItemView::NoSelection);  // 只读页：无选择语义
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

// 服务器启动成功：拉取引擎路由配置快照填充规则表（serverStarted 信号 queued 投递 GUI 线程；
// 快照为引擎加载的权威配置——routes.json 解析结果，含启用状态；规则表排序与引擎一致）
void RoutesPage::onServerStarted() {
    const auto cfg = m_bridge->routeConfig();
    if (!cfg.has_value()) {
        // 防御：启动成功但快照缺失（理论不可达——routeConfig 生命周期 = 运行期），
        // 保持提示态，不展示空表猜测
        setHintVisible(true);
        m_model->clearRows();
        return;
    }
    m_model->applyRouteConfig(*cfg);
    setHintVisible(false);
}

// 服务器已停止：清空规则表 + 显示提示（配置生命周期 = 运行期——停止后无配置可展示；
// 与统计「断开即弃」同哲学，页面不保留过期配置）
void RoutesPage::onServerStopped() {
    m_model->clearRows();
    setHintVisible(true);
}

// 提示可见性切换（未启动/已停止：提示可见；运行中：表格即数据，隐藏提示）
void RoutesPage::setHintVisible(bool visible) {
    m_hintLabel->setVisible(visible);
}
