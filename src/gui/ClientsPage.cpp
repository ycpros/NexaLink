/**
 * @file ClientsPage.cpp
 * @brief 客户端管理页实现：工具行（搜索/过滤/断开）+ 表格视图 + 数据接线。
 *
 * @project NexaLink Server
 */

#include "ClientsPage.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>

#include "config/ConfigPaths.h"   // configFilePath（配置路径平台无关拼接）
#include "config/ServerConfig.h"  // loadServerConfig（心跳阈值读取）

#include "ClientsPageModel.h"
#include "EngineBridge.h"

ClientsPage::ClientsPage(EngineBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge) {
    // 页面布局：工具行（搜索/过滤/断开）+ 客户端表（垂直拉伸占余）
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    setupToolBar();  // 工具行布局挂入 rootLayout（经 layout() 取根布局）

    // 表格：模型 + 过滤代理（QSortFilterProxyModel 惰性行过滤——搜索/过滤即时生效不删改源数据）
    m_model = new ClientsPageModel(this);
    m_proxy = new ClientsPageFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_view = new QTableView(this);
    m_view->setModel(m_proxy);
    m_view->horizontalHeader()->setStretchLastSection(true);
    m_view->verticalHeader()->setVisible(false);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);  // 单选：断开所选客户端（运维路径）
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setAlternatingRowColors(true);  // 暗色主题交替行底色（palette AlternateBase）
    rootLayout->addWidget(m_view, 1);

    // 选中变化 → 断开按钮可用性（未注册会话无 ID 可断，引擎按 ID 断开）
    // QTableView::selectionModel → ClientsPage: 选中行变化时刷新按钮状态
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &ClientsPage::onSelectionChanged);
    // 「断开所选」按钮 → 断开流程（引擎异步断开，断开事件驱动表格行移除）
    connect(m_kickButton, &QPushButton::clicked, this, &ClientsPage::onKickClicked);
}

// 工具行：搜索框（ID/IP 子串）+ 协议过滤 + 状态过滤 + 拉伸 + 「断开所选」按钮
void ClientsPage::setupToolBar() {
    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);

    // 搜索框（ID/IP 子串，不区分大小写；占位提示输入目标；
    // accessibleName：Qt 控件默认无 UIA 名称，无障碍工具/自动化依赖此名区分控件）
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索客户端 ID / IP"));
    m_searchEdit->setAccessibleName(QStringLiteral("搜索客户端 ID / IP"));
    m_searchEdit->setClearButtonEnabled(true);
    toolbar->addWidget(m_searchEdit, 1);
    // 搜索框 → 过滤代理: 文本变化即重滤（子串匹配 ID/IP）
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_proxy->setSearchText(text);
    });

    // 协议过滤（全部/TCP/UDP；按快照协议列过滤；accessibleName 同搜索框注释）
    m_protocolFilter = new QComboBox(this);
    m_protocolFilter->setAccessibleName(QStringLiteral("协议过滤"));
    m_protocolFilter->addItem(QStringLiteral("协议：全部"), QString());
    m_protocolFilter->addItem(QStringLiteral("TCP"), QStringLiteral("TCP"));
    m_protocolFilter->addItem(QStringLiteral("UDP"), QStringLiteral("UDP"));
    toolbar->addWidget(m_protocolFilter);
    // 协议下拉 → 过滤代理: 选项变化即重滤
    connect(m_protocolFilter, &QComboBox::currentIndexChanged, this, [this](int) {
        m_proxy->setProtocolFilter(m_protocolFilter->currentData().toString());
    });

    // 状态过滤（全部/在线/心跳延迟/心跳异常；派生状态，与引擎心跳判定口径一致；
    // accessibleName 同搜索框注释）
    m_statusFilter = new QComboBox(this);
    m_statusFilter->setAccessibleName(QStringLiteral("状态过滤"));
    m_statusFilter->addItem(QStringLiteral("状态：全部"), -1);
    m_statusFilter->addItem(QStringLiteral("在线"), static_cast<int>(SessionStatus::Online));
    m_statusFilter->addItem(QStringLiteral("心跳延迟"), static_cast<int>(SessionStatus::HeartbeatDelay));
    m_statusFilter->addItem(QStringLiteral("心跳异常"), static_cast<int>(SessionStatus::HeartbeatAbnormal));
    toolbar->addWidget(m_statusFilter);
    // 状态下拉 → 过滤代理: 选项变化即重滤
    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, [this](int) {
        m_proxy->setStatusFilter(m_statusFilter->currentData().toInt());
    });

    toolbar->addStretch(1);

    // 断开所选（初始禁用——无选中/未注册会话不可断；选中已注册客户端后可用）
    m_kickButton = new QPushButton(QStringLiteral("断开所选"), this);
    m_kickButton->setEnabled(false);
    toolbar->addWidget(m_kickButton);

    // 工具行挂到页面根布局（构造时 QVBoxLayout(this) 已建立，layout() 恒有效）
    static_cast<QVBoxLayout*>(layout())->addLayout(toolbar);
}

// 统计快照（1s）：模型全量同步（节流 + 批量通知——差量更新/插入/移除，大列表不整表重置）
void ClientsPage::onStatsSnapshot(const nexalink::StatsSnapshot& snap) {
    m_model->applySnapshot(snap);
    onSelectionChanged();  // 行数据可能变化（如断开移除）：同步按钮可用性
}

// 会话事件（即推）：模型差量增删（连接插占位行 / 断开立即移除——断开所选的操作反馈路径）
void ClientsPage::onSessionEvent(const nexalink::SessionEvent& ev) {
    if (ev.type == nexalink::SessionEventType::Connected) {
        m_model->onSessionConnected(ev);
    } else {
        m_model->onSessionDisconnected(QString::fromStdString(ev.peerIp), ev.peerPort);
    }
    onSelectionChanged();
}

// 服务器启动成功：心跳状态判定阈值从 server.json 读取注入（与引擎判定口径一致——
// WARN 2×周期 / 断线阈值；引擎启动成功即已校验同文件，读取失败保留模型默认值为防御路径）
// + 数据窗口重置（统计生命周期仅在线会话）
void ClientsPage::onServerStarted() {
    nexalink::ServerConfig cfg;
    // loadServerConfig 返回 optional<错误>：无错误（has_value()=false）= 读取成功——
    // 正向读法：成功才注入阈值（失败保留默认 6000/10000ms，与 ServerConfig 默认 3s/10s 同源）
    const auto configError = nexalink::loadServerConfig(
        nexalink::configFilePath(m_bridge->configDir().toStdString(), "server.json"), cfg);
    if (!configError.has_value()) {
        m_model->setHeartbeatConfig(cfg.heartbeatIntervalSec, cfg.heartbeatTimeoutSec);
    }
    m_model->clearRows();
    m_kickButton->setEnabled(false);
}

// 服务器停止：表格清空（断开即弃）+ 断开按钮复位
void ClientsPage::onServerStopped() {
    m_model->clearRows();
    m_kickButton->setEnabled(false);
}

// 「断开所选」：选中行（代理索引）→ 映射源模型 → 客户端 ID → 引擎断开。
// 反馈：状态栏消息「已请求断开」（诚实措辞——引擎 kickClient 为异步投递且对已断开会话
// 静默忽略，无结果回传；断开成功的事实由 Disconnected 事件保证——表格行移除 + 系统事件区，
// spec：命令失败反馈不静默吞错——不断言成功，只报告请求已发出）
void ClientsPage::onKickClicked() {
    const QModelIndex proxyIndex = m_view->currentIndex();
    if (!proxyIndex.isValid()) {
        return;  // 无选中（按钮已禁用，防御路径）
    }
    const QModelIndex sourceIndex = m_proxy->mapToSource(proxyIndex);
    const QString clientId = m_model->clientIdAt(sourceIndex.row());
    if (clientId.isEmpty()) {
        return;  // 未注册会话：引擎按 ID 断开（无 ID 可断），按钮已禁用该行
    }
    m_bridge->kickClient(clientId);
    emit statusMessage(QStringLiteral("已请求断开客户端 %1").arg(clientId));
}

// 选中变化：断开按钮可用性 = 选中行存在且客户端 ID 非空（未注册会话无 ID 可断，禁用）
void ClientsPage::onSelectionChanged() {
    const QModelIndex proxyIndex = m_view->currentIndex();
    bool enable = false;
    if (proxyIndex.isValid()) {
        const QModelIndex sourceIndex = m_proxy->mapToSource(proxyIndex);
        enable = !m_model->clientIdAt(sourceIndex.row()).isEmpty();
    }
    m_kickButton->setEnabled(enable);
}
