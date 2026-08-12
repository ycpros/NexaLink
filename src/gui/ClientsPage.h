/**
 * @file ClientsPage.h
 * @brief 管理控制台客户端管理页：在线会话表格 + 搜索/过滤 + 断开所选。
 *
 * spec：客户端管理页（用户故事 6/7/8）——在线会话表格（ID/IP/协议/分组/状态/连接时长/
 * 最后心跳/RX/TX，QTableView + 模型节流刷新）、搜索（ID/IP 子串）、过滤（协议/状态）、
 * 选中并断开所选客户端（引擎侧会话被断开，表格随之移除，操作有反馈——状态栏消息）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

#include "engine.h"  // SessionEvent / StatsSnapshot（槽参数类型）

#include "QtMetaTypes.h"  // 事件负载元类型声明（moc 拼接 TU 中先于引擎桥展开，见该头注释）

class QComboBox;
class QLineEdit;
class QPushButton;
class QTableView;

class ClientsPageFilterProxy;
class ClientsPageModel;
class EngineBridge;

// 客户端管理页（QWidget 页面；挂载于主窗口 QTabWidget）。
// 线程安全：QWidget 约束——全部槽经 EngineBridge 信号（queued）在 GUI 线程执行，
// 模型/过滤代理仅 GUI 线程访问；断开命令经引擎桥（引擎侧跨线程安全投递）。
class ClientsPage : public QWidget {
    Q_OBJECT

public:
    // bridge: 引擎桥（断开所选命令通道；非拥有指针，父窗口生命周期内恒有效）
    explicit ClientsPage(EngineBridge* bridge, QWidget* parent = nullptr);

signals:
    // 状态栏反馈请求（断开结果等；MainWindow 接到后经 statusBar 展示——命令反馈不静默吞错）
    void statusMessage(const QString& message);

public slots:
    // 统计快照（1s 一次）：模型全量同步（节流 + 批量通知，大列表刷新不卡顿）
    void onStatsSnapshot(const nexalink::StatsSnapshot& snap);

    // 会话事件（即推）：模型差量增删（占位行插入/断开立即移除）
    void onSessionEvent(const nexalink::SessionEvent& ev);

    // 服务器启动成功：心跳状态判定阈值从 server.json 注入 + 数据窗口重置
    void onServerStarted();

    // 服务器已停止：表格清空（统计生命周期断开即弃）+ 断开按钮复位
    void onServerStopped();

private:
    // 构建工具行（搜索框 + 协议/状态过滤 + 断开所选按钮）
    void setupToolBar();
    // 「断开所选」：选中行 → 源模型客户端 ID → 引擎断开 + 状态栏反馈
    void onKickClicked();
    // 选中变化：按钮可用性（未注册会话无 ID 可断，禁用）
    void onSelectionChanged();

    EngineBridge* m_bridge = nullptr;  // 引擎桥（断开命令通道；非拥有，主窗口生命周期内有效）
    ClientsPageModel* m_model = nullptr;          // 客户端表模型（快照/事件数据源）
    ClientsPageFilterProxy* m_proxy = nullptr;    // 过滤代理（搜索/协议/状态组合过滤）
    QTableView* m_view = nullptr;                 // 客户端表视图

    QLineEdit* m_searchEdit = nullptr;   // 搜索框（ID/IP 子串）
    QComboBox* m_protocolFilter = nullptr;  // 协议过滤（全部/TCP/UDP）
    QComboBox* m_statusFilter = nullptr;    // 状态过滤（全部/在线/心跳延迟/心跳异常）
    QPushButton* m_kickButton = nullptr;  // 「断开所选」按钮（未注册会话禁用）
};
