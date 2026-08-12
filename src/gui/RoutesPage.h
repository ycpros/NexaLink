/**
 * @file RoutesPage.h
 * @brief 管理控制台消息路由页：路由规则表（只读五列 + 禁用行标灰）+ 路由模型示意（静态文本）。
 *
 * spec 用户故事 36 展示部分（ticket 23：页面只读，编辑随 24；grilling Q10-5 定案——
 * 路由模型图做静态文本组件）：左侧「消息路由规则」卡片（规则表五列：优先级/消息/来源/目标/
 * 状态，与原型一致；来源显示客户端 ID/组名/ANY，目标数组合并显示，禁用行标灰），
 * 右侧「路由模型」卡片（静态示意：来源会话→协议解码→消息分发→单播/组播/广播/本地处理）。
 * 数据源 = 引擎路由配置快照（EngineBridge::routeConfig，serverStarted 后拉取——引擎侧查询
 * 而非重读磁盘，避免运行期配置改动与引擎实际状态分叉；配置生命周期 = 运行期，
 * serverStopped 后清空并提示）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

class QLabel;
class QTableView;

class EngineBridge;
class RoutesTableModel;

// 消息路由页（QWidget 页面；挂载于主窗口 QStackedWidget）。
// 线程安全：QWidget 约束——路由配置快照在 serverStarted 信号（queued）于 GUI 线程拉取，
// 模型/视图仅 GUI 线程访问；页面只读（无写回、无编辑——编辑随 ticket 24）。
class RoutesPage : public QWidget {
    Q_OBJECT

public:
    // 构造。bridge: 引擎桥（路由配置快照查询通道；非拥有，主窗口生命周期内有效——
    // ClientsPage/MonitorPage 同模式）；parent: 父控件（MainWindow 挂载于页面堆栈时传堆栈）
    explicit RoutesPage(EngineBridge* bridge, QWidget* parent = nullptr);

public slots:
    // 服务器启动成功：拉取路由配置快照填充规则表（引擎加载的权威配置——routes.json 解析结果）
    void onServerStarted();

    // 服务器已停止：清空规则表 + 显示提示（配置生命周期 = 运行期，停止后无配置可展示）
    void onServerStopped();

private:
    // 构建左侧「消息路由规则」卡片（规则表视图 + 未启动提示）
    QWidget* buildRulesCard();
    // 构建右侧「路由模型」卡片（静态文本示意：来源会话→协议解码→消息分发→
    // 单播/组播/广播/本地处理——terminal 风格逐行文本，原型 routes 页路由模型区）
    QWidget* buildModelCard();
    // 提示可见性切换（未启动/已停止：显示「启动服务器后加载路由配置」；
    // 运行中：隐藏——表格即数据）
    void setHintVisible(bool visible);

    EngineBridge* m_bridge = nullptr;  // 引擎桥（路由配置快照通道；非拥有，主窗口生命周期内有效）
    RoutesTableModel* m_model = nullptr;  // 规则表模型（快照全量替换）
    QTableView* m_view = nullptr;         // 规则表视图（只读五列）
    QLabel* m_hintLabel = nullptr;        // 未启动提示（「启动服务器后加载路由配置」）
};
