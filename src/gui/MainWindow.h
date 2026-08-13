/**
 * @file MainWindow.h
 * @brief 管理控制台主窗口：侧边栏导航（品牌区 + 6 页导航 + 底部信息）+ 顶栏（页面标题/
 * 面包屑/状态 pill/启停按钮）+ QStackedWidget 页面切换 + 启动失败分级处理。
 *
 * spec：管理控制台六页（侧边栏 + 顶栏导航，信息架构与原型一致，视觉沿用 Fusion 暗色）；
 * 运行状态指示（运行中/已停止）并一键切换（用户故事 10）；启动失败分级（ticket 04 定案：
 * 配置错误 fail-fast 对话框 / 端口冲突可改配置后重试 / 初始化失败退出码 1）；
 * 命令失败反馈状态栏不静默吞错。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QMainWindow>

#include "engine.h"  // StartError（启动失败分级判定）

class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QStackedWidget;

class ClientsPage;
class EngineBridge;
class LogsPage;
class MonitorPage;
class OverviewPage;
class RoutesPage;
class ServerConfigPage;

// 管理控制台主窗口。
// 线程安全：QWidget 及其子类仅允许 GUI 线程使用（Qt 控件线程约束）；
// 引擎交互经 EngineBridge 信号槽（queued）在 GUI 线程串行化。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    // configDir: --config-dir 解析结果（空 = 使用缺省：可执行文件同目录）。
    // 创建引擎桥（Engine 实例）与全部页面并接线；初始状态 = 已停止（启动由用户触发）
    explicit MainWindow(const QString& configDir = QString(), QWidget* parent = nullptr);

    // 窗口关闭：停止服务器（幂等）后接受关闭（Engine 析构兜底释放，此处显式保证
    // 事件订阅先清空——引擎回调不再触达已销毁的页面对象）
    void closeEvent(QCloseEvent* event) override;

private slots:
    // 「启动服务器」按钮：经引擎桥启动；失败按 lastStartError 分级弹框（ticket 04）
    void onStartClicked();
    // 「停止服务器」按钮：经引擎桥停止（幂等）；完成后状态栏反馈
    void onStopClicked();

    // 启动成功：状态指示切换「运行中」+ 按钮互斥 + 状态栏反馈（含监听端口）
    void onServerStarted();
    // 已停止：状态指示切换「已停止」+ 按钮互斥 + 状态栏反馈
    void onServerStopped();

    // 导航切换（QListWidget::currentRowChanged）：QStackedWidget 换页 + 顶栏标题/面包屑同步
    void onNavChanged(int index);

private:
    // 构建侧边栏（品牌区 logo/产品名/副标 + 6 项导航 + 底部版本信息；图标取自 QRC）。
    // 返回侧边栏 widget（主布局添加；导航状态在 m_navList 成员维护）
    QWidget* buildSidebar();
    // 构建顶栏（页面标题 + 面包屑 + 状态 pill + 启动/停止按钮；挂入 m_topBar 成员）
    void setupTopBar();
    // 构建页面堆栈（QStackedWidget：总览/客户端管理/消息监控占位/消息路由占位/系统日志/服务器配置占位）
    void setupPages();
    // 启动失败分级处理（ticket 04：配置 fail-fast 对话框 / 端口冲突可重试 / 初始化失败退出码 1；
    // 不做自动重试——掩盖配置错误）
    void handleStartFailure();

    // 运行状态指示（GUI 线程维护；随 serverStarted/serverStopped 信号切换）
    void setStatusIndicator(bool running);

    QString m_configDir;         // 配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录）
    EngineBridge* m_bridge = nullptr;  // 引擎桥（GUI→引擎唯一通道；QObject 子对象）

    QWidget* m_topBar = nullptr;       // 顶栏容器（页面标题/面包屑/状态 pill/启停按钮）
    QListWidget* m_navList = nullptr;  // 侧边栏导航（6 项；currentRowChanged 驱动换页）
    QStackedWidget* m_pages = nullptr;   // 页面堆栈（与导航同序，index 一一对应）
    OverviewPage* m_overview = nullptr;  // 总览页（ticket 17 交付主体）
    ClientsPage* m_clients = nullptr;    // 客户端管理页（ticket 18：表格/搜索/过滤/断开）
    MonitorPage* m_monitor = nullptr;    // 消息监控页（ticket 21：hex 流式终端/过滤/暂停/清空）
    RoutesPage* m_routes = nullptr;      // 消息路由页（ticket 23：规则表五列 + 路由模型图，只读）
    LogsPage* m_logs = nullptr;          // 系统日志页（ticket 18：统一日志流/过滤/搜索）
    ServerConfigPage* m_config = nullptr;  // 服务器配置页（ticket 25：全字段表单 + 写回重启生效）

    QLabel* m_pageTitle = nullptr;  // 顶栏页面标题（随导航切换）
    QLabel* m_crumbText = nullptr;  // 顶栏面包屑（本机 / 通信服务器 / 页面名）
    QFrame* m_statusPill = nullptr; // 状态 pill 容器（圆点 + 文本；QSS 胶囊圆角）
    QLabel* m_statusDot = nullptr;  // 状态指示圆点（QSS 绘制：运行绿 / 停止红）
    QLabel* m_statusText = nullptr; // 状态指示文本（「运行中」/「已停止」）
    QPushButton* m_startButton = nullptr;  // 「启动服务器」按钮（顶栏；运行中禁用）
    QPushButton* m_stopButton = nullptr;   // 「停止服务器」按钮（顶栏；停止时禁用）
};
