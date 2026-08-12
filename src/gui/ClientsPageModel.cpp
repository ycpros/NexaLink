/**
 * @file ClientsPageModel.cpp
 * @brief 客户端管理页模型实现：快照全量同步 + 事件差量增删 + 状态派生 + 过滤代理判定。
 *
 * @project NexaLink Server
 */

#include "ClientsPageModel.h"

#include <QColor>
#include <QModelIndex>
#include <QVariant>

#include <algorithm>  // std::find_if

#include "Format.h"

ClientsPageModel::ClientsPageModel(QObject* parent) : QAbstractTableModel(parent) {}

// 心跳状态判定阈值注入（服务器启动成功时从 server.json 读取；与引擎口径一致：
// WARN = 2×心跳周期（onManager 判定），断线阈值 = heartbeatTimeoutSec）
void ClientsPageModel::setHeartbeatConfig(uint32_t intervalSec, uint32_t timeoutSec) {
    m_warnMs = static_cast<uint64_t>(intervalSec) * 2000ULL;
    m_timeoutMs = static_cast<uint64_t>(timeoutSec) * 1000ULL;
}

// 行键：IP + 端口（对端标识；快照行与事件行合并的依据，同总览页模型先例）
QString ClientsPageModel::rowKey(const QString& ip, quint16 port) {
    return ip + QStringLiteral(":") + QString::number(port);
}

int ClientsPageModel::indexOf(const QString& key) const {
    for (size_t i = 0; i < m_rows.size(); ++i) {
        if (rowKey(m_rows[i].ip, m_rows[i].port) == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// 快照全量同步：快照 sessionStats = 当前全部在线会话（断开即弃）——更新/插入快照行、
// 移除快照中已消失的行；事件插入的占位行（未注册会话）按 (IP,端口) 合并填充 ID/分组。
// 节流 + 批量通知：快照 1s 一次（引擎侧节流），行更新一次 dataChanged 覆盖全部列
void ClientsPageModel::applySnapshot(const nexalink::StatsSnapshot& snap) {
    m_nowMs = snap.timestampMs;  // 派生基准推进（状态/连接时长/最后心跳随快照刷新）
    // 步骤 1：逐快照行——已在模型则更新（dataChanged 通知指定行），否则插入（批量通知包裹）
    for (const auto& row : snap.sessionStats) {
        const QString ip = QString::fromStdString(row.peerIp);
        const QString key = rowKey(ip, row.peerPort);
        const int existing = indexOf(key);
        if (existing >= 0) {
            // 更新已有行（ID/类型可能由占位行的空变为已注册；身份/统计取快照现值）
            ClientsPageRow& target = m_rows[static_cast<size_t>(existing)];
            target.clientId = QString::fromStdString(row.clientId);
            target.clientType = row.clientType;
            target.protocol = QString::fromStdString(row.protocol);
            target.groupName = QString::fromStdString(row.groupName);
            target.connectedAtMs = row.connectedAtMs;
            target.lastHeartbeatMs = row.lastHeartbeatMs;
            target.rxBytes = row.rxBytes;
            target.txBytes = row.txBytes;
            // 批量通知：指定行整行刷新（一次 dataChanged 覆盖全部列，视图一次重绘）
            emit dataChanged(index(existing, ColClientId), index(existing, ColTxBytes));
        } else {
            // 插入新行（连接事件先到的占位行已被上面合并；此处为快照直见的新会话）
            const int rowIndex = static_cast<int>(m_rows.size());
            beginInsertRows(QModelIndex(), rowIndex, rowIndex);
            m_rows.push_back(ClientsPageRow{
                QString::fromStdString(row.clientId), row.clientType, ip, row.peerPort,
                QString::fromStdString(row.protocol), QString::fromStdString(row.groupName),
                row.connectedAtMs, row.lastHeartbeatMs, row.rxBytes, row.txBytes});
            endInsertRows();
        }
    }
    // 步骤 2：移除快照中已消失的行（会话断开且事件未到达/事件键不匹配的兜底同步；
    // 反向遍历防删除时下标错位）
    for (int i = static_cast<int>(m_rows.size()) - 1; i >= 0; --i) {
        const QString key = rowKey(m_rows[static_cast<size_t>(i)].ip, m_rows[static_cast<size_t>(i)].port);
        bool found = false;
        for (const auto& row : snap.sessionStats) {
            if (rowKey(QString::fromStdString(row.peerIp), row.peerPort) == key) {
                found = true;
                break;
            }
        }
        if (!found) {
            beginRemoveRows(QModelIndex(), i, i);
            m_rows.erase(m_rows.begin() + i);
            endRemoveRows();
        }
    }
}

// 会话连接事件：按 (IP,端口) 插入占位行（注册前 clientId 为空，显示「未注册」、
// 类型为未知——连接事件在注册前（attachContext），类型待下一快照合并填充；
// 协议随事件携带——ticket 18 引擎扩展字段；分组/统计待下一快照合并填充）
void ClientsPageModel::onSessionConnected(const nexalink::SessionEvent& ev) {
    const QString ip = QString::fromStdString(ev.peerIp);
    if (indexOf(rowKey(ip, ev.peerPort)) >= 0) {
        return;  // 已存在（快照先行到达）：不重复插入
    }
    const int rowIndex = static_cast<int>(m_rows.size());
    beginInsertRows(QModelIndex(), rowIndex, rowIndex);
    m_rows.push_back(ClientsPageRow{QString(), static_cast<quint8>(nexalink::kClientTypeUnknown), ip,
                                    ev.peerPort, QString::fromStdString(ev.protocol), QString(),
                                    0, 0, 0, 0});
    endInsertRows();
}

// 会话断开事件（含心跳超时）：按 (IP,端口) 立即移除——快照 1s 才同步一次，
// 事件驱动的即时删除保证已断开会话不残留展示（ticket 18 验收：断开所选后表格随之移除）
void ClientsPageModel::onSessionDisconnected(const QString& ip, quint16 port) {
    const int rowIndex = indexOf(rowKey(ip, port));
    if (rowIndex < 0) {
        return;  // 行不存在（未注册占位已被快照移除等）：无需处理
    }
    beginRemoveRows(QModelIndex(), rowIndex, rowIndex);
    m_rows.erase(m_rows.begin() + rowIndex);
    endRemoveRows();
}

// 清空全部行（服务器停止；批量一次通知）
void ClientsPageModel::clearRows() {
    if (m_rows.empty()) {
        return;
    }
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

// 过滤代理取数访问器（ClientsPageFilterProxy 经 static_cast 强转调用；仅 GUI 线程）
QString ClientsPageModel::clientIdAt(int row) const {
    return static_cast<size_t>(row) < m_rows.size() ? m_rows[static_cast<size_t>(row)].clientId
                                                    : QString();
}

QString ClientsPageModel::ipAt(int row) const {
    return static_cast<size_t>(row) < m_rows.size() ? rowKey(m_rows[static_cast<size_t>(row)].ip,
                                                             m_rows[static_cast<size_t>(row)].port)
                                                    : QString();
}

QString ClientsPageModel::protocolAt(int row) const {
    return static_cast<size_t>(row) < m_rows.size() ? m_rows[static_cast<size_t>(row)].protocol
                                                    : QString();
}

SessionStatus ClientsPageModel::statusAt(int row) const {
    if (static_cast<size_t>(row) >= m_rows.size()) {
        return SessionStatus::Online;  // 越界防御（视图不会请求越界行）
    }
    return statusOf(m_rows[static_cast<size_t>(row)], m_nowMs);
}

// 状态派生（口径与引擎一致）：距最近心跳 < 2×周期 = 在线；< 断线阈值 = 心跳延迟；
// ≥ 断线阈值 = 心跳异常（服务器即将/已主动断开）。lastHeartbeatMs=0（占位行）按异常防御处理
SessionStatus ClientsPageModel::statusOf(const ClientsPageRow& row, uint64_t nowMs) const {
    if (row.lastHeartbeatMs == 0) {
        return SessionStatus::HeartbeatAbnormal;  // 占位行（事件先行、快照未达）：无心跳记录
    }
    const uint64_t elapsed = nowMs > row.lastHeartbeatMs ? nowMs - row.lastHeartbeatMs : 0;
    if (elapsed < m_warnMs) {
        return SessionStatus::Online;
    }
    if (elapsed < m_timeoutMs) {
        return SessionStatus::HeartbeatDelay;
    }
    return SessionStatus::HeartbeatAbnormal;
}

// 状态展示文本（数据/过滤代理共用）
QString ClientsPageModel::statusText(SessionStatus status) {
    switch (status) {
    case SessionStatus::Online: return QStringLiteral("在线");
    case SessionStatus::HeartbeatDelay: return QStringLiteral("心跳延迟");
    case SessionStatus::HeartbeatAbnormal: return QStringLiteral("心跳异常");
    }
    return QStringLiteral("在线");
}

// 最后心跳相对时长（距快照时刻：秒/分钟/小时，如 "3s 前" / "2m 前" / "1h 前"；运维直观判断活性）
static QString formatRelativeAgo(uint64_t elapsedMs) {
    const uint64_t seconds = elapsedMs / 1000;
    if (seconds < 60) {
        return QStringLiteral("%1s 前").arg(seconds);
    }
    if (seconds < 3600) {
        return QStringLiteral("%1m 前").arg(seconds / 60);
    }
    return QStringLiteral("%1h 前").arg(seconds / 3600);
}

int ClientsPageModel::rowCount(const QModelIndex& parent) const {
    // 顶层行数 = 会话行数（嵌套索引无数据）
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int ClientsPageModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColCount;
}

QVariant ClientsPageModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<size_t>(index.row()) >= m_rows.size()) {
        return QVariant();
    }
    const ClientsPageRow& row = m_rows[static_cast<size_t>(index.row())];
    if (role == Qt::ForegroundRole && index.column() == ColStatus) {
        // 状态列颜色（暗色主题下异常醒目：在线绿 / 延迟黄 / 异常红，同状态圆点配色）
        switch (statusOf(row, m_nowMs)) {
        case SessionStatus::Online: return QVariant(QColor(QStringLiteral("#41d17d")));
        case SessionStatus::HeartbeatDelay: return QVariant(QColor(QStringLiteral("#e6b422")));
        case SessionStatus::HeartbeatAbnormal: return QVariant(QColor(QStringLiteral("#ff6577")));
        }
        return QVariant();
    }
    if (role != Qt::DisplayRole) {
        return QVariant();
    }
    switch (index.column()) {
    case ColClientId:
        // 未注册会话 ID 为空：占位展示「未注册」（连接事件先于注册，快照行同理）
        return row.clientId.isEmpty() ? QVariant(QStringLiteral("未注册")) : QVariant(row.clientId);
    case ColIp:
        return QVariant(rowKey(row.ip, row.port));
    case ColProtocol:
        return QVariant(row.protocol);
    case ColType:
        // 类型列：注册载荷枚举中文名（未知/未注册由 formatClientType 归一为「—」）
        return QVariant(nexalink_gui::formatClientType(row.clientType));
    case ColGroup:
        return row.groupName.isEmpty() ? QVariant(QStringLiteral("—")) : QVariant(row.groupName);
    case ColStatus:
        return QVariant(statusText(statusOf(row, m_nowMs)));
    case ColConnectedAt:
        // 连接时长 = 快照时刻 − 会话建立时刻（占位行无建立时刻显示「—」）
        return row.connectedAtMs == 0
                   ? QVariant(QStringLiteral("—"))
                   : QVariant(nexalink_gui::formatDuration(
                         (m_nowMs > row.connectedAtMs ? m_nowMs - row.connectedAtMs : 0) / 1000));
    case ColLastHeartbeat:
        // 最后心跳 = 距快照时刻的相对时长（占位行无心跳记录显示「—」）
        return row.lastHeartbeatMs == 0
                   ? QVariant(QStringLiteral("—"))
                   : QVariant(formatRelativeAgo(
                         m_nowMs > row.lastHeartbeatMs ? m_nowMs - row.lastHeartbeatMs : 0));
    case ColRxBytes:
        return QVariant(nexalink_gui::formatBytes(row.rxBytes));
    case ColTxBytes:
        return QVariant(nexalink_gui::formatBytes(row.txBytes));
    default:
        return QVariant();
    }
}

QVariant ClientsPageModel::headerData(int section, Qt::Orientation orientation, int role) const {
    // 列标题（表头展示；行头不显示序号）
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal || section < 0 || section >= ColCount) {
        return QVariant();
    }
    switch (section) {
    case ColClientId: return QVariant(QStringLiteral("客户端 ID"));
    case ColIp: return QVariant(QStringLiteral("IP"));
    case ColProtocol: return QVariant(QStringLiteral("协议"));
    case ColType: return QVariant(QStringLiteral("类型"));
    case ColGroup: return QVariant(QStringLiteral("分组"));
    case ColStatus: return QVariant(QStringLiteral("状态"));
    case ColConnectedAt: return QVariant(QStringLiteral("连接时长"));
    case ColLastHeartbeat: return QVariant(QStringLiteral("最后心跳"));
    case ColRxBytes: return QVariant(QStringLiteral("RX 累计"));
    case ColTxBytes: return QVariant(QStringLiteral("TX 累计"));
    default: return QVariant();
    }
}

// ---- 过滤代理 ----

ClientsPageFilterProxy::ClientsPageFilterProxy(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);  // 源模型行变更时自动重滤（快照每秒更新与过滤条件并存）
}

// 搜索词（ID/IP 子串；空 = 不过滤）；变更触发重滤（invalidateFilter 惰性判定）
void ClientsPageFilterProxy::setSearchText(const QString& text) {
    m_searchText = text.trimmed();
    invalidateFilter();
}

// 协议过滤（"TCP"/"UDP"；空 = 全部协议）
void ClientsPageFilterProxy::setProtocolFilter(const QString& protocol) {
    m_protocolFilter = protocol;
    invalidateFilter();
}

// 状态过滤（-1 = 全部状态；SessionStatus 数值）
void ClientsPageFilterProxy::setStatusFilter(int status) {
    m_statusFilter = status;
    invalidateFilter();
}

// 行过滤判定：搜索词匹配客户端 ID 或 IP（不区分大小写，子串）+ 协议匹配 + 状态匹配，
// 三个条件同时成立（组合过滤语义，spec：按 ID/IP 搜索和过滤）
bool ClientsPageFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const {
    Q_UNUSED(sourceParent);  // 顶层行过滤（嵌套索引无数据，仅顶层行参与判定）
    const auto* model = static_cast<const ClientsPageModel*>(sourceModel());
    if (!model) {
        return true;  // 源模型未接（初始化期）：全部放行
    }
    if (!m_searchText.isEmpty()) {
        const QString id = model->clientIdAt(sourceRow);
        const QString ip = model->ipAt(sourceRow);
        // 子串匹配（不区分大小写）：ID 或 IP（含端口显示文本）任一命中即通过
        if (!id.contains(m_searchText, Qt::CaseInsensitive) &&
            !ip.contains(m_searchText, Qt::CaseInsensitive)) {
            return false;
        }
    }
    if (!m_protocolFilter.isEmpty() && model->protocolAt(sourceRow) != m_protocolFilter) {
        return false;
    }
    if (m_statusFilter >= 0 &&
        static_cast<int>(model->statusAt(sourceRow)) != m_statusFilter) {
        return false;
    }
    return true;
}
