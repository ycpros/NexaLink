/**
 * @file ClientsTableModel.h
 * @brief 总览页最近客户端表模型：QAbstractTableModel + 快照全量同步 + 会话事件差量增删。
 *
 * spec：总览页最近客户端表（QTableView + QAbstractTableModel，research 3——每格独立
 * QTableWidgetItem 内存爆炸，自定义模型惰性取数）；数据源 = 统计快照 sessionStats 行
 * （每秒全量）+ 会话事件（连接/断开/心跳超时，即推差量——ticket 17 验收：随会话事件增删）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QAbstractTableModel>
#include <QString>

#include <cstdint>
#include <vector>

#include "engine.h"  // StatsSnapshot（applySnapshot 数据源）

// 最近客户端表行（快照行 + 事件占位行的合并视图；键 = 对端 (IP, 端口)，会话生命周期唯一）
struct ClientRow {
    QString clientId;     // 客户端 ID（已注册；未注册/注册前为空串，展示「未注册」）
    quint8 clientType = 0xFF;  // 客户端类型（注册载荷枚举；0xFF = 未知/未注册——引擎未知哨兵同值）
    QString ip;           // 对端 IP（文本形式）
    quint16 port = 0;     // 对端端口
    quint64 rxBytes = 0;  // 接收字节累计（完整线上帧口径，引擎快照原样）
    quint64 txBytes = 0;  // 发送字节累计
    quint64 rxRate = 0;   // 接收字节速率（1s 窗口）
    quint64 txRate = 0;   // 发送字节速率
};

// 最近客户端表模型：列 = 客户端 ID / IP 地址 / 类型 / 状态 / RX 累计 / TX 累计 / RX 速率 / TX 速率
//（类型列数据源 = 快照行 clientType，未注册显示「—」——ticket 20；
// 状态列由行在线语义派生——本模型只含在线会话，断开即移除，恒显示「在线」，
// spec 用户故事 4 会话摘要列集；协议/最后心跳两列引擎事件未暴露，挂账 ticket 17 裁定 2）。
// 同步语义（均在 GUI 线程串行调用）：
// - 快照到达（1s）：以快照 sessionStats 为权威全量同步——新增行插入、已有行按 (IP,端口)
//   更新、快照中消失的行移除（断开即弃，spec：统计生命周期仅在线会话）；
// - 会话事件：Connected（clientId 注册前为空，无法直接成行）→ 按 (IP,端口) 插入占位行，
//   待下一快照填充 ID；Disconnected/HeartbeatTimeout → 按 (IP,端口) 立即移除
//   （快照尚未更新的窗口内不显示已断开会话）。
// 线程安全：模型只允许 GUI 线程操作（视图随模型变更重绘）。
class ClientsTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    // 列序（headerData/data 共用；新增列改此处 + data 分发）
    enum Column {
        ColClientId = 0,  // 客户端 ID（未注册显示「未注册」）
        ColIp,            // 对端 IP 地址（含端口，如 "192.168.1.101:52144"）
        ColType,          // 客户端类型（注册载荷枚举中文名；未注册显示「—」）
        ColStatus,        // 状态（在线；行存在即在线——断开即移除的派生语义）
        ColRxBytes,       // 接收字节累计
        ColTxBytes,       // 发送字节累计
        ColRxRate,        // 接收字节速率
        ColTxRate,        // 发送字节速率
        ColCount,         // 列数（哨兵）
    };

    explicit ClientsTableModel(QObject* parent = nullptr);

    // 快照同步（statsSnapshot 信号槽；每秒一次，全量权威）
    void applySnapshot(const nexalink::StatsSnapshot& snap);

    // 会话连接事件（Connected；clientId 注册前为空，占位行待快照填充）
    void onSessionConnected(const QString& ip, quint16 port);
    // 会话断开事件（Disconnected / HeartbeatTimeout；立即移除，防已断开会话残留展示）
    void onSessionDisconnected(const QString& ip, quint16 port);

    // 清空全部行（服务器停止时调用——统计生命周期断开即弃，窗口不跨越停机时长）
    void clearRows();

    // QAbstractTableModel 虚函数（模型只读；视图惰性取数，行数与数据解耦）
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    // 行键（对端标识：IP + 端口；会话生命周期唯一，事件与快照合并的依据）
    static QString rowKey(const QString& ip, quint16 port);
    // 按键定位行号（-1 = 不存在）
    int indexOf(const QString& key) const;

    std::vector<ClientRow> m_rows;  // 行数据（顺序 = 会话出现顺序；视图只读展示）
};
