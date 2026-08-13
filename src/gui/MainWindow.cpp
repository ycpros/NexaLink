/**
 * @file MainWindow.cpp
 * @brief 管理控制台主窗口实现：侧边栏/顶栏/页面堆栈构建、导航切换、启停控制、启动失败分级、关闭清理。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"

#include <QCloseEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QStatusBar>
#include <QVBoxLayout>

#include <iterator>  // std::size（导航表长度）

#include "ClientsPage.h"
#include "EngineBridge.h"
#include "LogsPage.h"
#include "MonitorPage.h"
#include "OverviewPage.h"
#include "RoutesPage.h"
#include "ServerConfigPage.h"

namespace {

// 页面导航表：侧边栏导航项与顶栏标题/面包屑的单一来源（与原型信息架构一致——
// 原型数据页映射：总览页标题「服务器总览」+ 面包屑「总览」，其余页面同名）。
// 顺序 = 侧边栏显示顺序 = QStackedWidget 页面顺序（导航 index 与页面 index 一一对应）
struct PageInfo {
    const char* navText;  // 侧边栏导航文本
    const char* icon;     // 导航图标 QRC 路径
    const char* title;    // 顶栏页面标题
    const char* crumb;    // 面包屑末段（页面名）
};

const PageInfo kPages[] = {
    {"总览", ":/icons/server.svg", "服务器总览", "总览"},
    {"客户端管理", ":/icons/clients.svg", "客户端管理", "客户端管理"},
    {"消息监控", ":/icons/messages.svg", "消息监控", "消息监控"},
    {"消息路由", ":/icons/routes.svg", "消息路由", "消息路由"},
    {"系统日志", ":/icons/logs.svg", "系统日志", "系统日志"},
    {"服务器配置", ":/icons/settings.svg", "服务器配置", "服务器配置"},
};

}  // namespace

MainWindow::MainWindow(const QString& configDir, QWidget* parent)
    : QMainWindow(parent), m_configDir(configDir) {
    // 窗口标题：产品名 + 角色（运行状态由顶栏状态 pill 指示，不占标题栏）
    setWindowTitle(QStringLiteral("NexaLink 管理控制台"));
    // 默认尺寸：导航骨架 + 六页布局（侧边栏 200px + 页面区；跨平台纪律：不假设 DPI）
    resize(1240, 780);

    // 步骤 1：引擎桥（引擎事件 → Qt 信号；configDir 接线——ticket 16 挂账：
    // GUI 的 --config-dir 经 Engine::start 生效，此处为最终接线点）
    m_bridge = new EngineBridge(m_configDir, this);

    // 步骤 2：中央容器（左侧边栏 + 右区：顶栏 + 页面堆栈）
    auto* central = new QWidget(this);
    auto* rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    auto* sidebar = buildSidebar();  // 侧边栏（品牌区 + 导航 + 底部信息；固定宽）
    rootLayout->addWidget(sidebar);
    auto* rightArea = new QWidget(central);
    auto* rightLayout = new QVBoxLayout(rightArea);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);
    setupTopBar();  // 顶栏（页面标题 + 面包屑 + 状态 pill + 启停按钮）
    rightLayout->addWidget(m_topBar);
    setupPages();   // 页面堆栈（六页，与导航同序）
    rightLayout->addWidget(m_pages, 1);
    rootLayout->addWidget(rightArea, 1);
    setCentralWidget(central);

    // 步骤 3：引擎桥 → 页面信号接线（queued 投递 GUI 线程，数据流方向见各注释）
    // EngineBridge → OverviewPage: 统计快照（1s 一次），统计卡/实例卡/流量图/客户端表/丢弃提示
    connect(m_bridge, &EngineBridge::statsSnapshot,
            m_overview, &OverviewPage::onStatsSnapshot);
    // EngineBridge → OverviewPage: 会话事件（即推），最近客户端表增删 + 系统事件区
    connect(m_bridge, &EngineBridge::sessionEvent,
            m_overview, &OverviewPage::onSessionEvent);
    // EngineBridge → OverviewPage: 消息行（限速放行后），实时消息终端追加
    connect(m_bridge, &EngineBridge::messageLine,
            m_overview, &OverviewPage::onMessageLine);
    // EngineBridge → OverviewPage: 服务器启动成功，运行时长起算 + 实例卡静态字段
    connect(m_bridge, &EngineBridge::serverStarted,
            m_overview, &OverviewPage::onServerStarted);
    // EngineBridge → OverviewPage: 服务器已停止，动态字段清零 + 页面数据清空
    connect(m_bridge, &EngineBridge::serverStopped,
            m_overview, &OverviewPage::onServerStopped);

    // EngineBridge → ClientsPage: 统计快照（1s 一次），客户端表全量同步（节流刷新）
    connect(m_bridge, &EngineBridge::statsSnapshot,
            m_clients, &ClientsPage::onStatsSnapshot);
    // EngineBridge → ClientsPage: 会话事件（即推），占位行插入/断开立即移除
    connect(m_bridge, &EngineBridge::sessionEvent,
            m_clients, &ClientsPage::onSessionEvent);
    // EngineBridge → ClientsPage: 服务器启动成功，心跳阈值注入 + 数据窗口重置
    connect(m_bridge, &EngineBridge::serverStarted,
            m_clients, &ClientsPage::onServerStarted);
    // EngineBridge → ClientsPage: 服务器已停止，表格清空（统计生命周期断开即弃）
    connect(m_bridge, &EngineBridge::serverStopped,
            m_clients, &ClientsPage::onServerStopped);

    // EngineBridge → MonitorPage: 消息行（限速放行后），监控终端追加（过滤判定在页内）
    connect(m_bridge, &EngineBridge::messageLine,
            m_monitor, &MonitorPage::onMessageLine);
    // EngineBridge → MonitorPage: 统计快照（1s 一次），「已丢弃 N 条」提示随快照更新
    connect(m_bridge, &EngineBridge::statsSnapshot,
            m_monitor, &MonitorPage::onStatsSnapshot);
    // EngineBridge → MonitorPage: 服务器已停止，丢弃提示隐藏（历史行保留）
    connect(m_bridge, &EngineBridge::serverStopped,
            m_monitor, &MonitorPage::onServerStopped);

    // EngineBridge → RoutesPage: 服务器启动成功，拉取路由配置快照填充规则表（只读展示）
    connect(m_bridge, &EngineBridge::serverStarted,
            m_routes, &RoutesPage::onServerStarted);
    // EngineBridge → RoutesPage: 服务器已停止，清空规则表 + 提示（配置生命周期 = 运行期）
    connect(m_bridge, &EngineBridge::serverStopped,
            m_routes, &RoutesPage::onServerStopped);

    // EngineBridge → LogsPage: 日志行批量（100ms 聚合），统一日志流追加（过滤/裁剪/暂停滚动）
    connect(m_bridge, &EngineBridge::logLines,
            m_logs, &LogsPage::onLogLines);

    // EngineBridge → ServerConfigPage: 服务器启动成功，重新加载磁盘配置（引擎已加载新配置
    // ——页面显示权威值；未保存编辑随刷新丢弃，诚实语义）
    connect(m_bridge, &EngineBridge::serverStarted,
            m_config, &ServerConfigPage::onServerStarted);

    // ClientsPage → MainWindow: 断开结果状态栏反馈（命令反馈不静默吞错）
    connect(m_clients, &ClientsPage::statusMessage,
            this, [this](const QString& message) {
                statusBar()->showMessage(message, 5000);
            });
    // MonitorPage → MainWindow: 导出结果状态栏反馈（条数 + 路径；与客户端页同模式）
    connect(m_monitor, &MonitorPage::statusMessage,
            this, [this](const QString& message) {
                statusBar()->showMessage(message, 5000);
            });
    // RoutesPage → MainWindow: 规则保存结果状态栏反馈（成功/失败；与客户端页同模式——
    // 保存后重启生效提示落状态栏，命令反馈不静默吞错，ticket 24）
    connect(m_routes, &RoutesPage::statusMessage,
            this, [this](const QString& message) {
                statusBar()->showMessage(message, 5000);
            });
    // ServerConfigPage → MainWindow: 配置保存/恢复默认结果状态栏反馈（成功/失败；
    // 与路由页同模式——命令反馈不静默吞错，ticket 25）
    connect(m_config, &ServerConfigPage::statusMessage,
            this, [this](const QString& message) {
                statusBar()->showMessage(message, 5000);
            });

    // 步骤 4：引擎桥 → 主窗口（状态指示 + 按钮互斥 + 状态栏反馈）
    // EngineBridge → MainWindow: 启动成功，切换「运行中」指示
    connect(m_bridge, &EngineBridge::serverStarted,
            this, &MainWindow::onServerStarted);
    // EngineBridge → MainWindow: 已停止，切换「已停止」指示
    connect(m_bridge, &EngineBridge::serverStopped,
            this, &MainWindow::onServerStopped);

    // 初始状态：导航选中首页（触发标题/面包屑初始化）+ 服务器已停止
    //（启动由用户点击触发，spec 用户故事 1/10）
    m_navList->setCurrentRow(0);
    setStatusIndicator(false);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // 关闭前停止服务器（幂等；停止不依赖事件循环，可直接调用）——
    // 事件订阅清空由 EngineBridge 析构完成（成员销毁顺序：页面先于桥，回调不再触达）
    m_bridge->stopServer();
    event->accept();
}

// 侧边栏：品牌区（logo 块 + 产品名 + 副标）+ 导航列表（6 项）+ 底部版本信息
QWidget* MainWindow::buildSidebar() {
    auto* sidebar = new QWidget(this);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(200);
    auto* layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(0, 16, 0, 12);
    layout->setSpacing(4);

    // 品牌区：logo（QSS 圆形蓝底白字）+ 产品名 + 副标（原型 brand 区结构：
    // logo 块 + h1 产品名 + small 副标；产品名用 NexaLink，副标「通信服务器管理控制台」）
    auto* brandLayout = new QHBoxLayout;
    brandLayout->setContentsMargins(16, 0, 16, 12);
    brandLayout->setSpacing(10);
    auto* logo = new QLabel(QStringLiteral("NL"), sidebar);
    logo->setFixedSize(36, 36);
    logo->setAlignment(Qt::AlignCenter);
    logo->setStyleSheet(QStringLiteral(
        "background: #2d6bc4; color: #ffffff; border-radius: 8px; font-weight: 700; font-size: 15px;"));
    auto* brandText = new QVBoxLayout;
    brandText->setSpacing(0);
    auto* name = new QLabel(QStringLiteral("NexaLink"), sidebar);
    name->setObjectName(QStringLiteral("brandName"));
    auto* sub = new QLabel(QStringLiteral("通信服务器管理控制台"), sidebar);
    sub->setObjectName(QStringLiteral("brandSub"));
    brandText->addWidget(name);
    brandText->addWidget(sub);
    brandLayout->addWidget(logo);
    brandLayout->addLayout(brandText);
    brandLayout->addStretch();
    layout->addLayout(brandLayout);

    // 导航列表（6 项；图标 + 文本，currentRowChanged 驱动换页——QSS 选中态高亮）
    m_navList = new QListWidget(sidebar);
    m_navList->setObjectName(QStringLiteral("navList"));
    m_navList->setAccessibleName(QStringLiteral("导航"));
    for (const PageInfo& info : kPages) {
        auto* item = new QListWidgetItem(QIcon(QString::fromUtf8(info.icon)),
                                         QString::fromUtf8(info.navText), m_navList);
        item->setSizeHint(QSize(0, 40));  // 固定行高（图标 + 文本垂直居中）
    }
    layout->addWidget(m_navList, 1);

    // 底部信息：产品名 + 引擎版本（kEngineVersion 单一来源；原型 sidebar-bottom 语义）
    auto* footer = new QLabel(QStringLiteral("NexaLink Server v%1")
                                  .arg(QString::fromUtf8(nexalink::kEngineVersion)), sidebar);
    footer->setObjectName(QStringLiteral("sidebarFooter"));
    footer->setContentsMargins(16, 0, 16, 0);
    layout->addWidget(footer);

    // 导航 → 主窗口: 切换页面 + 顶栏标题/面包屑同步
    connect(m_navList, &QListWidget::currentRowChanged, this, &MainWindow::onNavChanged);
    return sidebar;
}

// 顶栏：左（页面标题 + 面包屑），右（状态 pill + 启动/停止按钮）——
// 原型 topbar 结构：title（h2 + crumb）+ top-actions（pill + 按钮）
void MainWindow::setupTopBar() {
    m_topBar = new QWidget(this);
    m_topBar->setObjectName(QStringLiteral("topbar"));
    m_topBar->setFixedHeight(64);
    auto* layout = new QHBoxLayout(m_topBar);
    layout->setContentsMargins(20, 0, 20, 0);
    layout->setSpacing(16);

    // 左：页面标题 + 面包屑（标题随导航切换；面包屑「本机 / 通信服务器 / 页面名」与原型一致）
    auto* titleLayout = new QVBoxLayout;
    titleLayout->setSpacing(2);
    m_pageTitle = new QLabel(m_topBar);
    m_pageTitle->setObjectName(QStringLiteral("pageTitle"));
    m_pageTitle->setAccessibleName(QStringLiteral("页面标题"));
    m_crumbText = new QLabel(m_topBar);
    m_crumbText->setObjectName(QStringLiteral("crumbText"));
    titleLayout->addWidget(m_pageTitle);
    titleLayout->addWidget(m_crumbText);
    layout->addLayout(titleLayout);
    layout->addStretch();

    // 右：状态 pill（圆点 + 文本；QSS 胶囊圆角，运行绿/停止红由 setStatusIndicator 驱动）
    m_statusPill = new QFrame(m_topBar);
    m_statusPill->setObjectName(QStringLiteral("statusPill"));
    m_statusPill->setAccessibleName(QStringLiteral("服务器状态"));
    auto* pillLayout = new QHBoxLayout(m_statusPill);
    pillLayout->setContentsMargins(12, 4, 12, 4);
    pillLayout->setSpacing(6);
    m_statusDot = new QLabel(m_statusPill);
    m_statusDot->setFixedSize(10, 10);
    m_statusText = new QLabel(QStringLiteral("已停止"), m_statusPill);
    m_statusText->setObjectName(QStringLiteral("statusPillText"));
    pillLayout->addWidget(m_statusDot);
    pillLayout->addWidget(m_statusText);
    layout->addWidget(m_statusPill);

    // 启动按钮（QRC 图标：play.svg；运行中禁用——状态互斥由 setStatusIndicator 维护）
    m_startButton = new QPushButton(QIcon(QStringLiteral(":/icons/play.svg")),
                                    QStringLiteral("启动服务器"), m_topBar);
    // 按钮 → 主窗口：点击「启动服务器」触发完整启动流程（成功走 serverStarted 信号反馈）
    connect(m_startButton, &QPushButton::clicked, this, &MainWindow::onStartClicked);
    layout->addWidget(m_startButton);

    // 停止按钮（QRC 图标：stop.svg；停止时禁用）
    m_stopButton = new QPushButton(QIcon(QStringLiteral(":/icons/stop.svg")),
                                   QStringLiteral("停止服务器"), m_topBar);
    // 按钮 → 主窗口：点击「停止服务器」触发停止流程（完成走 serverStopped 信号反馈）
    connect(m_stopButton, &QPushButton::clicked, this, &MainWindow::onStopClicked);
    layout->addWidget(m_stopButton);
}

// 页面堆栈：六页与导航同序（总览/客户端管理/消息监控/消息路由/系统日志/服务器配置）。
// 消息监控页随 ticket 21 交付（hex 流式终端/过滤/暂停滚动/清空）、
// 消息路由页随 ticket 23 交付（规则表五列 + 路由模型图，只读——编辑随 24）、
// 服务器配置页随 ticket 25 交付（server.json 全字段表单 + 即时校验 + 写回重启生效 + 恢复默认）——
// 六页全部为正式页面，PlaceholderPage 保留供未来新增页面使用
void MainWindow::setupPages() {
    m_pages = new QStackedWidget(this);
    m_overview = new OverviewPage(m_configDir, m_pages);
    m_pages->addWidget(m_overview);
    m_clients = new ClientsPage(m_bridge, m_pages);
    m_pages->addWidget(m_clients);
    m_monitor = new MonitorPage(m_bridge, m_pages);
    m_pages->addWidget(m_monitor);
    m_routes = new RoutesPage(m_bridge, m_pages);
    m_pages->addWidget(m_routes);
    m_logs = new LogsPage(m_pages);
    m_pages->addWidget(m_logs);
    m_config = new ServerConfigPage(m_bridge, m_pages);
    m_pages->addWidget(m_config);
}

// 导航切换：QStackedWidget 换页 + 顶栏标题/面包屑同步（kPages 与页面堆栈同序，
// 导航 index 即页面 index——两者由 setupPages 顺序保证一致）
void MainWindow::onNavChanged(int index) {
    if (index < 0 || index >= static_cast<int>(std::size(kPages))) {
        return;  // 防御：导航初始为空/越界（理论不可达，currentRowChanged 恒为有效行）
    }
    m_pages->setCurrentIndex(index);
    m_pageTitle->setText(QString::fromUtf8(kPages[index].title));
    m_crumbText->setText(QStringLiteral("本机 / 通信服务器 / %1")
                             .arg(QString::fromUtf8(kPages[index].crumb)));
}

void MainWindow::onStartClicked() {
    if (m_bridge->isRunning()) {
        return;  // 运行中（按钮互斥已禁用，防御重复触发）
    }
    if (!m_bridge->startServer()) {
        handleStartFailure();  // 启动失败分级处理（对话框 + 状态栏反馈）
        return;
    }
    // 成功路径由 serverStarted 信号驱动（onServerStarted：指示切换 + 状态栏反馈）
}

void MainWindow::onStopClicked() {
    m_bridge->stopServer();  // 幂等；同步等待网络资源释放后返回，停止完成走 serverStopped
}

// 启动成功：状态指示「运行中」+ 按钮互斥 + 状态栏反馈（含监听端口——从实例卡配置读取，
// 此处反馈简短信息，端口细节在总览页实例卡展示）
void MainWindow::onServerStarted() {
    setStatusIndicator(true);
    statusBar()->showMessage(QStringLiteral("服务器已启动"), 5000);
}

// 已停止：状态指示「已停止」+ 按钮互斥 + 状态栏反馈
void MainWindow::onServerStopped() {
    setStatusIndicator(false);
    statusBar()->showMessage(QStringLiteral("服务器已停止"), 5000);
}

// 启动失败分级（ticket 04 定案 + spec 用户故事 13）：
// ①配置校验错误 → 错误对话框 + 详细原因 + 拒绝启动（fail-fast，GUI 停留已停止态，
//   用户改配置后重新点击启动）；
// ②端口绑定失败 → 对话框显示冲突信息，「重试」按钮——用户改配置后重试（再次 start），
//   取消则保持已停止；
// ③引擎初始化失败 → 对话框 + 退出码 1（进程退出）；
// 不做自动重试（掩盖配置错误——ticket 04）。
void MainWindow::handleStartFailure() {
    const nexalink::StartError& err = m_bridge->lastStartError();
    switch (err.kind) {
    case nexalink::StartErrorKind::Config: {
        // 配置错误：fail-fast——显示原因后拒绝启动（GUI 不退出，用户可修配置后重试，
        // 与端口冲突的「重试」路径一致但无自动重试按钮，防掩盖配置错误）
        QMessageBox::critical(this, QStringLiteral("启动失败：配置错误"),
                              QString::fromStdString(err.message) +
                                  QStringLiteral("\n\n请修改配置文件后重新启动。"));
        break;
    }
    case nexalink::StartErrorKind::PortConflict: {
        // 端口冲突：可改配置后重试（对话框「重试」再次触发启动；「取消」保持已停止）
        QMessageBox box(QMessageBox::Critical, QStringLiteral("启动失败：端口冲突"),
                        QString::fromStdString(err.message) +
                            QStringLiteral("\n\n请修改 server.json 中的端口后重试。"),
                        QMessageBox::NoButton, this);
        box.addButton(QStringLiteral("重试"), QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() && box.buttonRole(box.clickedButton()) == QMessageBox::AcceptRole) {
            onStartClicked();  // 重试：用户改配置后点击，再次走完整启动流程
        }
        break;
    }
    case nexalink::StartErrorKind::Init:
    default: {
        // 初始化失败：对话框 + 退出码 1（spec：初始化失败退出码 1）
        QMessageBox::critical(this, QStringLiteral("启动失败：初始化错误"),
                              QString::fromStdString(err.message));
        qApp->exit(1);
        break;
    }
    }
    // 状态栏反馈：命令失败不静默吞错（ticket 04：命令失败经反馈到界面状态栏）
    statusBar()->showMessage(QStringLiteral("启动失败：%1")
                                 .arg(QString::fromStdString(err.message)), 8000);
}

// 状态指示切换：圆点颜色（QSS 背景色，运行绿/停止红）+ 文本 + 启动/停止按钮互斥
void MainWindow::setStatusIndicator(bool running) {
    m_statusDot->setStyleSheet(QStringLiteral("border-radius: 5px; background: %1;")
                                   .arg(running ? QStringLiteral("#41d17d")
                                                : QStringLiteral("#ff6577")));
    m_statusText->setText(running ? QStringLiteral("运行中") : QStringLiteral("已停止"));
    m_startButton->setEnabled(!running);
    m_stopButton->setEnabled(running);
}
