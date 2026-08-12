/**
 * @file MainWindow.cpp
 * @brief 管理控制台主窗口实现：工具栏/页面接线/启动失败分级/关闭清理。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QVBoxLayout>

#include "ClientsPage.h"
#include "EngineBridge.h"
#include "LogsPage.h"
#include "OverviewPage.h"

MainWindow::MainWindow(const QString& configDir, QWidget* parent)
    : QMainWindow(parent), m_configDir(configDir) {
    // 窗口标题：产品名 + 角色（运行状态由工具栏指示，不占标题栏）
    setWindowTitle(QStringLiteral("NexaLink 管理控制台"));
    // 默认尺寸：骨架阶段取原型页面宽高比例，按三页布局自适应（跨平台纪律：不假设 DPI）
    resize(1100, 720);

    // 步骤 1：引擎桥（引擎事件 → Qt 信号；configDir 接线——ticket 16 挂账：
    // GUI 的 --config-dir 经 Engine::start 生效，此处为最终接线点）
    m_bridge = new EngineBridge(m_configDir, this);

    // 步骤 2：工具栏（状态指示 + 启动/停止）
    setupToolBar();

    // 步骤 3：页面承载（QTabWidget；三页——总览/客户端管理/系统日志，ticket 18 补齐后两页）
    auto* tabs = new QTabWidget(this);
    m_overview = new OverviewPage(m_configDir, tabs);
    tabs->addTab(m_overview, QIcon(QStringLiteral(":/icons/server.svg")),
                 QStringLiteral("总览"));
    m_clients = new ClientsPage(m_bridge, tabs);
    tabs->addTab(m_clients, QIcon(QStringLiteral(":/icons/clients.svg")),
                 QStringLiteral("客户端管理"));
    m_logs = new LogsPage(tabs);
    tabs->addTab(m_logs, QIcon(QStringLiteral(":/icons/logs.svg")),
                 QStringLiteral("系统日志"));
    setCentralWidget(tabs);

    // 步骤 4：引擎桥 → 页面信号接线（queued 投递 GUI 线程，数据流方向见各注释）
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

    // EngineBridge → LogsPage: 日志行批量（100ms 聚合），统一日志流追加（过滤/裁剪/暂停滚动）
    connect(m_bridge, &EngineBridge::logLines,
            m_logs, &LogsPage::onLogLines);

    // ClientsPage → MainWindow: 断开结果状态栏反馈（命令反馈不静默吞错）
    connect(m_clients, &ClientsPage::statusMessage,
            this, [this](const QString& message) {
                statusBar()->showMessage(message, 5000);
            });

    // 步骤 5：引擎桥 → 主窗口（状态指示 + 按钮互斥 + 状态栏反馈）
    // EngineBridge → MainWindow: 启动成功，切换「运行中」指示
    connect(m_bridge, &EngineBridge::serverStarted,
            this, &MainWindow::onServerStarted);
    // EngineBridge → MainWindow: 已停止，切换「已停止」指示
    connect(m_bridge, &EngineBridge::serverStopped,
            this, &MainWindow::onServerStopped);

    // 初始状态：已停止（启动由用户点击触发，spec 用户故事 1/10）
    setStatusIndicator(false);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // 关闭前停止服务器（幂等；停止不依赖事件循环，可直接调用）——
    // 事件订阅清空由 EngineBridge 析构完成（成员销毁顺序：页面先于桥，回调不再触达）
    m_bridge->stopServer();
    event->accept();
}

// 工具栏：状态指示（圆点 + 文本）+ 启动/停止动作（QRC 图标）
void MainWindow::setupToolBar() {
    auto* toolbar = addToolBar(QStringLiteral("服务器控制"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    // 状态指示：圆点（QSS 绘制，运行绿 #41d17d / 停止红 #ff6577，同原型状态点配色）
    m_statusDot = new QLabel(this);
    m_statusDot->setFixedSize(10, 10);
    m_statusDot->setStyleSheet(QStringLiteral(
        "border-radius: 5px; background: #ff6577;"));
    m_statusText = new QLabel(QStringLiteral("已停止"), this);
    toolbar->addWidget(m_statusDot);
    toolbar->addWidget(m_statusText);
    toolbar->addSeparator();

    // 启动动作（QRC 图标：play.svg；运行中禁用——状态互斥由 setStatusIndicator 维护）
    m_startAction = new QAction(QIcon(QStringLiteral(":/icons/play.svg")),
                                QStringLiteral("启动服务器"), this);
    // 工具栏动作 → 主窗口：点击「启动服务器」触发完整启动流程（成功走 serverStarted 信号反馈）
    connect(m_startAction, &QAction::triggered, this, &MainWindow::onStartClicked);
    toolbar->addAction(m_startAction);

    // 停止动作（QRC 图标：stop.svg；停止时禁用）
    m_stopAction = new QAction(QIcon(QStringLiteral(":/icons/stop.svg")),
                               QStringLiteral("停止服务器"), this);
    // 工具栏动作 → 主窗口：点击「停止服务器」触发停止流程（完成走 serverStopped 信号反馈）
    connect(m_stopAction, &QAction::triggered, this, &MainWindow::onStopClicked);
    toolbar->addAction(m_stopAction);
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
    if (running) {
        m_statusDot->setStyleSheet(QStringLiteral(
            "border-radius: 5px; background: #41d17d;"));
        m_statusText->setText(QStringLiteral("运行中"));
    } else {
        m_statusDot->setStyleSheet(QStringLiteral(
            "border-radius: 5px; background: #ff6577;"));
        m_statusText->setText(QStringLiteral("已停止"));
    }
    m_startAction->setEnabled(!running);
    m_stopAction->setEnabled(running);
}
