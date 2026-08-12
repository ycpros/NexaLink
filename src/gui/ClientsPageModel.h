/**
 * @file ClientsPageModel.h
 * @brief 客户端管理页模型：QAbstractTableModel 全量同步 + 事件差量增删 + 搜索/过滤代理。
 *
 * spec：客户端管理页——在线会话表格（ID/IP/协议/分组/状态/连接时长/最后心跳/RX/TX，
 * QTableView + QAbstractTableModel 批量通知 + 节流）、搜索（ID/IP）、过滤（协议/状态）。
 * 同步语义与总览页 ClientsTableModel 同构（快照 1s 权威全量 + 会话事件差量），
 * 行键同为对端 (IP, 端口)；本模型增加身份/时序列（ticket 18 引擎快照扩展字段）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>
#include <QString>

#include <cstdint>
#include <vector>

#include "engine.h"  // StatsSnapshot（applySnapshot 数据源）

// 客户端会话状态（由「距最近心跳时长」与配置阈值派生；与引擎心跳判定口径一致——
// 引擎 WARN 阈值 = 2×心跳周期，断线阈值 = heartbeatTimeoutSec）
enum class SessionStatus {
    Online,           // 在线（心跳正常：距最近心跳 < 2×心跳周期）
    HeartbeatDelay,   // 心跳延迟（≥ 2×周期未心跳，引擎 WARN 区间——约两个周期未心跳先警告）
    HeartbeatAbnormal // 心跳异常（≥ 断线阈值未心跳——服务器即将/已主动断开）
};

// 客户端管理页行（快照行 + 事件占位行的合并视图；键 = 对端 (IP, 端口)，会话生命周期唯一）
struct ClientsPageRow {
    QString clientId;         // 客户端 ID（已注册；未注册/注册前为空串，展示「未注册」）
    quint8 clientType = 0xFF;  // 客户端类型（注册载荷枚举；0xFF = 未知/未注册——引擎未知哨兵同值）
    QString ip;               // 对端 IP（文本形式）
    quint16 port = 0;         // 对端端口
    QString protocol;         // 会话协议（"TCP"/"UDP"；快照/事件字段）
    QString groupName;        // 注册分组（未注册为空串，展示「—」）
    quint64 connectedAtMs = 0;    // 会话建立时刻（服务器毫秒时钟；连接时长派生源）
    quint64 lastHeartbeatMs = 0;  // 最近心跳时刻（服务器毫秒时钟；状态/最后心跳派生源）
    quint64 rxBytes = 0;      // 接收字节累计（完整线上帧口径，引擎快照原样）
    quint64 txBytes = 0;      // 发送字节累计
};

// 客户端管理页模型：列 = 客户端 ID / IP / 协议 / 类型 / 分组 / 状态 / 连接时长 / 最后心跳 /
// RX 累计 / TX 累计（spec 用户故事 6 列集 + ticket 20 类型列——注册载荷枚举中文名，未注册「—」；
// 状态/时长/心跳为派生列——由快照 timestampMs 与配置阈值计算，引擎只给原始值）。
// 同步语义（均在 GUI 线程串行调用）：
// - 快照到达（1s，节流）：以快照 sessionStats 为权威全量同步——新增行插入、已有行按 (IP,端口)
//   更新（dataChanged 批量通知）、快照中消失的行移除（断开即弃）；
// - 会话事件：Connected → 按 (IP,端口) 插入占位行（协议随事件携带，ticket 18 扩展），
//   待下一快照填充 ID；Disconnected/HeartbeatTimeout → 按 (IP,端口) 立即移除。
// 线程安全：模型只允许 GUI 线程操作（视图随模型变更重绘）。
class ClientsPageModel : public QAbstractTableModel {
    Q_OBJECT

public:
    // 列序（headerData/data 共用；新增列改此处 + data 分发）
    enum Column {
        ColClientId = 0,  // 客户端 ID（未注册显示「未注册」）
        ColIp,            // 对端 IP 地址（含端口，如 "192.168.1.101:52144"）
        ColProtocol,      // 会话协议（TCP/UDP）
        ColType,          // 客户端类型（注册载荷枚举中文名；未注册显示「—」）
        ColGroup,         // 注册分组（未注册显示「—」）
        ColStatus,        // 状态（在线/心跳延迟/心跳异常，派生）
        ColConnectedAt,   // 连接时长（派生：快照时刻 − 会话建立时刻）
        ColLastHeartbeat, // 最后心跳（派生：距快照时刻的相对时长）
        ColRxBytes,       // 接收字节累计
        ColTxBytes,       // 发送字节累计
        ColCount,         // 列数（哨兵）
    };

    explicit ClientsPageModel(QObject* parent = nullptr);

    // 心跳状态判定阈值（服务器启动成功时从 server.json 读取注入：
    // intervalSec → WARN 阈值 2×、timeoutSec → 断线阈值；与引擎判定口径一致）
    void setHeartbeatConfig(uint32_t intervalSec, uint32_t timeoutSec);

    // 快照同步（statsSnapshot 信号槽；每秒一次，全量权威）
    void applySnapshot(const nexalink::StatsSnapshot& snap);

    // 会话连接事件（Connected；clientId 注册前为空，占位行待快照填充；协议随事件携带）
    void onSessionConnected(const nexalink::SessionEvent& ev);
    // 会话断开事件（Disconnected / HeartbeatTimeout；立即移除，防已断开会话残留展示）
    void onSessionDisconnected(const QString& ip, quint16 port);

    // 清空全部行（服务器停止时调用——统计生命周期断开即弃，窗口不跨越停机时长）
    void clearRows();

    // 过滤代理取数访问器（ClientsPageFilterProxy::filterAcceptsRow 经强转调用）
    QString clientIdAt(int row) const;
    QString ipAt(int row) const;
    QString protocolAt(int row) const;
    SessionStatus statusAt(int row) const;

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
    // 状态派生（nowMs: 快照时间戳；与引擎判定口径一致，见枚举注释）
    SessionStatus statusOf(const ClientsPageRow& row, uint64_t nowMs) const;
    // 状态展示文本（数据/过滤代理共用）
    static QString statusText(SessionStatus status);

    std::vector<ClientsPageRow> m_rows;  // 行数据（顺序 = 会话出现顺序；视图只读展示）
    uint64_t m_nowMs = 0;                // 最新快照时间戳（状态/时长/心跳派生基准；仅 GUI 线程）
    uint64_t m_warnMs = 6000;            // 心跳延迟判定阈值（毫秒；2×心跳周期，setHeartbeatConfig 注入）
    uint64_t m_timeoutMs = 10000;        // 心跳异常判定阈值（毫秒；断线阈值，setHeartbeatConfig 注入）
};

// 客户端管理页过滤代理（搜索 ID/IP 子串 + 协议过滤 + 状态过滤；组合语义 = 全部条件同时成立）。
// 过滤作用于行（filterAcceptsRow 惰性判定），源模型数据不删改——切换条件即时生效
class ClientsPageFilterProxy : public QSortFilterProxyModel {
    Q_OBJECT

public:
    explicit ClientsPageFilterProxy(QObject* parent = nullptr);

    // 搜索词（客户端 ID / IP 子串，不区分大小写；空 = 不过滤）
    void setSearchText(const QString& text);
    // 协议过滤（"TCP"/"UDP"；空 = 全部协议）
    void setProtocolFilter(const QString& protocol);
    // 状态过滤（-1 = 全部状态；否则按 SessionStatus 枚举值）
    void setStatusFilter(int status);

protected:
    // 行过滤判定（source 模型行数据：搜索词匹配 ID/IP、协议匹配、状态匹配）
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

private:
    QString m_searchText;    // 搜索词（ID/IP 子串；空 = 不过滤）
    QString m_protocolFilter;  // 协议过滤（"TCP"/"UDP"；空 = 全部协议）
    int m_statusFilter = -1; // 状态过滤（-1 = 全部状态；SessionStatus 数值）
};
