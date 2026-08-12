/**
 * @file MainWindow.h
 * @brief 管理控制台主窗口：工具栏（运行状态指示 + 启动/停止）+ 页面承载 + 启动失败分级处理。
 *
 * spec：GUI 上看到运行状态指示（运行中/已停止）并一键切换（用户故事 10）；
 * 启动失败分级（ticket 04 定案：配置错误 fail-fast 对话框 / 端口冲突可改配置后重试 /
 * 初始化失败退出码 1）；命令失败反馈状态栏不静默吞错。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QMainWindow>

#include "engine.h"  // StartError（启动失败分级判定）

class QAction;
class QLabel;

class ClientsPage;
class EngineBridge;
class LogsPage;
class OverviewPage;

// 管理控制台主窗口。
// 线程安全：QWidget 及其子类仅允许 GUI 线程使用（Qt 控件线程约束）；
// 引擎交互经 EngineBridge 信号槽（queued）在 GUI 线程串行化。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    // configDir: --config-dir 解析结果（空 = 使用缺省：可执行文件同目录）。
    // 创建引擎桥（Engine 实例）与总览页并接线；初始状态 = 已停止（启动由用户触发）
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

private:
    // 构建工具栏（状态指示圆点 + 文本 + 启动/停止动作，图标取自 QRC）
    void setupToolBar();
    // 启动失败分级处理（ticket 04：配置 fail-fast 对话框 / 端口冲突可重试 / 初始化失败退出码 1；
    // 不做自动重试——掩盖配置错误）
    void handleStartFailure();

    // 运行状态指示（GUI 线程维护；随 serverStarted/serverStopped 信号切换）
    void setStatusIndicator(bool running);

    QString m_configDir;         // 配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录）
    EngineBridge* m_bridge = nullptr;  // 引擎桥（GUI→引擎唯一通道；QObject 子对象）
    OverviewPage* m_overview = nullptr;  // 总览页（QTabWidget 首页，ticket 17 交付主体）
    ClientsPage* m_clients = nullptr;    // 客户端管理页（ticket 18：表格/搜索/过滤/断开）
    LogsPage* m_logs = nullptr;          // 系统日志页（ticket 18：统一日志流/过滤/搜索）

    QAction* m_startAction = nullptr;  // 「启动服务器」动作（工具栏；运行中禁用）
    QAction* m_stopAction = nullptr;   // 「停止服务器」动作（工具栏；停止时禁用）
    QLabel* m_statusDot = nullptr;     // 状态指示圆点（QSS 绘制：运行绿 / 停止红）
    QLabel* m_statusText = nullptr;    // 状态指示文本（「运行中」/「已停止」）
};
