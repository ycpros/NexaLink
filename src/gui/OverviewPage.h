/**
 * @file OverviewPage.h
 * @brief 管理控制台总览页：统计卡/服务器实例卡/实时流量图/最近客户端表/实时消息终端/系统事件区。
 *
 * spec：总览（4 统计卡 + 服务器实例卡 + 自绘流量图 + 最近客户端表 + 实时消息终端 +
 * 系统事件区）——本页为 ticket 17 交付主体。数据源 = 引擎三轨推送（EngineBridge 信号）：
 * 统计快照（1s）驱动统计卡/实例卡/流量图/客户端表/丢弃计数，会话事件（即推）驱动
 * 客户端表增删与系统事件区，消息行（限速放行）驱动实时消息终端。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QElapsedTimer>
#include <QWidget>

#include "engine.h"  // SessionEvent / StatsSnapshot / MessageLineEvent（槽参数类型）

#include "QtMetaTypes.h"  // 事件负载元类型声明（moc 拼接 TU 中先于引擎桥展开，见该头注释）

class QGroupBox;
class QLabel;
class QPlainTextEdit;

class ClientsTableModel;
class StatCard;
class TrafficChart;

// 总览页（QWidget 页面；挂载于主窗口 QTabWidget）。
// 线程安全：QWidget 约束——全部槽经 EngineBridge 信号（queued）在 GUI 线程执行，
// 页面数据（快照窗口状态/客户端模型/终端文本）仅 GUI 线程访问。
class OverviewPage : public QWidget {
    Q_OBJECT

public:
    // configDir: --config-dir 解析结果（空 = 缺省 exe 同目录）；启动成功后实例卡
    // 静态字段（监听地址/端口/线程数）从该目录的 server.json 读取展示
    explicit OverviewPage(const QString& configDir, QWidget* parent = nullptr);

public slots:
    // 统计快照（1s 一次）：4 统计卡 + 实例卡动态字段（运行时长/延迟/失败率/吞吐）+
    // 流量图追加采样 + 客户端表全量同步 + 「已丢弃 N 条」提示
    void onStatsSnapshot(const nexalink::StatsSnapshot& snap);

    // 会话事件（即推）：最近客户端表增删 + 系统事件区追加
    void onSessionEvent(const nexalink::SessionEvent& ev);

    // 消息行（限速放行）：实时消息终端追加（消息名映射 + 结果描述）
    void onMessageLine(const nexalink::MessageLineEvent& line);

    // 服务器启动成功：运行时长起算 + 实例卡静态字段读取 + 失败率窗口/流量图重置
    void onServerStarted();

    // 服务器已停止：动态字段清零 + 客户端表/流量图清空（统计生命周期断开即弃）
    void onServerStopped();

private:
    // 构建四张统计卡（在线客户端/连接数/接收速率/发送速率；布局一行均分）
    void setupStatCards();
    // 构建服务器实例卡分组（静态字段：监听地址/端口/协议/线程数；动态字段：运行时长/延迟/失败率/吞吐）
    QGroupBox* buildInstanceCard();
    // 构建实时流量图分组（自绘折线图：环形缓冲 + 合并刷新，最近 60 秒 RX/TX）
    QGroupBox* buildTrafficCard();
    // 构建最近客户端表分组（QTableView + ClientsTableModel）
    QGroupBox* buildClientsCard();
    // 构建实时消息终端分组（限速展示 + 「已丢弃 N 条」提示行）
    QGroupBox* buildMessageTerminal();
    // 构建系统事件区分组（会话事件终端）
    QGroupBox* buildEventArea();

    // 启动成功后从 server.json 读取实例卡静态字段（监听地址/端口/协议/线程数）
    // 与消息终端限速提示（messageLineRateLimit 可配，提示同步配置值）；
    // 读取失败保留原值（引擎启动成功时文件必可读，此路径为防御）
    void loadInstanceInfo(const QString& configDir);

    // 快照行求和聚合（累计字节/消息；onStatsSnapshot 与 currentParseFailRate 共用，
    // 口径单一来源——全局累计 = 全会话行求和）
    static void sessionTotals(const nexalink::StatsSnapshot& snap, uint64_t& rxBytes,
                              uint64_t& txBytes, uint64_t& rxMsgs);

    // 数据窗口重置（启动成功/停止共用：流量图/客户端表/丢弃提示/失败率窗口
    // 不跨越停机时长——spec：统计生命周期仅在线会话）
    void resetDataWindows();

    // 快照窗口的解析失败率（ticket 03 口径：帧解析失败数 / 总帧数（1s 窗口）；
    // 总帧数 = 成功帧（全局 rxMsgs 差值）+ 失败帧（parseFailures 差值）——
    // 引擎快照无窗口内总帧数导出，GUI 侧由相邻快照差值计算（窗口状态 = 成员 prev 值），
    // 口径与 spec 一致）
    double currentParseFailRate(const nexalink::StatsSnapshot& snap) const;

    // 消息名展示（内置名称映射；未知 ID 显示 "0xXXXX" 原始形式，spec：监控显示）
    static QString formatMessageName(uint16_t msgId);

    QString m_configDir;  // 配置目录（实例卡静态字段读取；Engine::start 同源）

    // 统计卡（4 张）
    StatCard* m_onlineCard = nullptr;    // 在线客户端卡
    StatCard* m_connectionsCard = nullptr;  // 连接数卡（TCP+UDP）
    StatCard* m_rxRateCard = nullptr;    // 接收速率卡
    StatCard* m_txRateCard = nullptr;    // 发送速率卡

    // 实例卡动态字段（快照驱动）
    QLabel* m_uptimeValue = nullptr;     // 运行时长
    QLabel* m_latencyAvgValue = nullptr; // 平均处理延迟
    QLabel* m_latencyMaxValue = nullptr; // 最大处理延迟
    QLabel* m_failRateValue = nullptr;   // 解析失败率
    QLabel* m_throughputValue = nullptr; // 消息吞吐

    // 实例卡静态字段（配置驱动；启动成功时填充）
    QLabel* m_listenAddrValue = nullptr; // 监听地址
    QLabel* m_portsValue = nullptr;      // TCP/UDP 端口
    QLabel* m_protocolValue = nullptr;   // 协议（TCP + UDP）
    QLabel* m_threadsValue = nullptr;    // 工作线程数

    TrafficChart* m_trafficChart = nullptr;   // 实时流量图
    ClientsTableModel* m_clientsModel = nullptr;  // 最近客户端表模型
    QLabel* m_messageHintLabel = nullptr;  // 消息终端限速提示（启动成功时同步配置阈值）
    QLabel* m_droppedLabel = nullptr;     // 「已丢弃 N 条」提示（超限时可见）
    QPlainTextEdit* m_messageTerminal = nullptr;  // 实时消息终端
    QPlainTextEdit* m_eventTerminal = nullptr;    // 系统事件区终端

    QElapsedTimer m_uptime;               // 运行时长计时（onServerStarted 起算/停止失效）

    // 失败率窗口状态（仅 GUI 线程访问；相邻快照差值计算）
    uint64_t m_prevParseFailures = 0;     // 上一快照的解析失败累计
    uint64_t m_prevRxMsgs = 0;            // 上一快照的全局接收消息累计（成功帧，sessionStats 求和）
    bool m_hasPrevSnapshot = false;       // 已有上一快照（首帧无窗口，失败率显示 0）
};
