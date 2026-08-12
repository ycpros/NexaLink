/**
 * @file ClientsTableModel.cpp
 * @brief 最近客户端表模型实现：快照全量同步 + 事件差量增删（批量通知包裹）。
 *
 * @project NexaLink Server
 */

#include "ClientsTableModel.h"

#include <QModelIndex>
#include <QString>
#include <QVariant>

#include <algorithm>  // std::find_if

#include "Format.h"

ClientsTableModel::ClientsTableModel(QObject* parent) : QAbstractTableModel(parent) {}

// 行键：IP + 端口（对端标识；快照行与事件行合并的依据）
QString ClientsTableModel::rowKey(const QString& ip, quint16 port) {
    return ip + QStringLiteral(":") + QString::number(port);
}

int ClientsTableModel::indexOf(const QString& key) const {
    for (size_t i = 0; i < m_rows.size(); ++i) {
        if (rowKey(m_rows[i].ip, m_rows[i].port) == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// 快照全量同步：快照 sessionStats = 当前全部在线会话（断开即弃）——更新/插入快照行、
// 移除快照中已消失的行；事件插入的占位行（未注册会话）按 (IP,端口) 合并填充 ID
void ClientsTableModel::applySnapshot(const nexalink::StatsSnapshot& snap) {
    // 步骤 1：逐快照行——已在模型则更新（dataChanged 通知指定行），否则插入（批量通知包裹）
    for (const auto& row : snap.sessionStats) {
        const QString ip = QString::fromStdString(row.peerIp);
        const QString key = rowKey(ip, row.peerPort);
        const int existing = indexOf(key);
        if (existing >= 0) {
            // 更新已有行（ID/类型可能由占位行的空变为已注册；字节/速率取快照现值）
            ClientRow& target = m_rows[static_cast<size_t>(existing)];
            target.clientId = QString::fromStdString(row.clientId);
            target.clientType = row.clientType;
            target.rxBytes = row.rxBytes;
            target.txBytes = row.txBytes;
            target.rxRate = row.rxBytesPerSec;
            target.txRate = row.txBytesPerSec;
            // 批量通知：指定行整行刷新（一次 dataChanged 覆盖全部列）
            emit dataChanged(index(existing, ColClientId), index(existing, ColTxRate));
        } else {
            // 插入新行（连接事件先到的占位行已被上面合并；此处为快照直见的新会话）
            const int rowIndex = static_cast<int>(m_rows.size());
            beginInsertRows(QModelIndex(), rowIndex, rowIndex);
            m_rows.push_back(ClientRow{QString::fromStdString(row.clientId), row.clientType, ip,
                                       row.peerPort, row.rxBytes, row.txBytes,
                                       row.rxBytesPerSec, row.txBytesPerSec});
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
// 下一快照按同键合并填充 ID/类型与统计——连接与注册之间无独立事件（ticket 12 裁定））
void ClientsTableModel::onSessionConnected(const QString& ip, quint16 port) {
    if (indexOf(rowKey(ip, port)) >= 0) {
        return;  // 已存在（快照先行到达）：不重复插入
    }
    const int rowIndex = static_cast<int>(m_rows.size());
    beginInsertRows(QModelIndex(), rowIndex, rowIndex);
    m_rows.push_back(ClientRow{QString(), static_cast<quint8>(nexalink::kClientTypeUnknown), ip,
                               port, 0, 0, 0, 0});
    endInsertRows();
}

// 会话断开事件（含心跳超时）：按 (IP,端口) 立即移除——快照 1s 才同步一次，
// 事件驱动的即时删除保证已断开会话不残留展示（ticket 17 验收：随会话事件增删）
void ClientsTableModel::onSessionDisconnected(const QString& ip, quint16 port) {
    const int rowIndex = indexOf(rowKey(ip, port));
    if (rowIndex < 0) {
        return;  // 行不存在（未注册占位已被快照移除等）：无需处理
    }
    beginRemoveRows(QModelIndex(), rowIndex, rowIndex);
    m_rows.erase(m_rows.begin() + rowIndex);
    endRemoveRows();
}

// 清空全部行（服务器停止；批量一次通知）
void ClientsTableModel::clearRows() {
    if (m_rows.empty()) {
        return;
    }
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

int ClientsTableModel::rowCount(const QModelIndex& parent) const {
    // 顶层行数 = 会话行数（嵌套索引无数据）
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int ClientsTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColCount;
}

QVariant ClientsTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<size_t>(index.row()) >= m_rows.size() || role != Qt::DisplayRole) {
        return QVariant();
    }
    const ClientRow& row = m_rows[static_cast<size_t>(index.row())];
    switch (index.column()) {
    case ColClientId:
        // 未注册会话 ID 为空：占位展示「未注册」（连接事件先于注册，快照行同理）
        return row.clientId.isEmpty() ? QVariant(QStringLiteral("未注册")) : QVariant(row.clientId);
    case ColIp:
        return QVariant(rowKey(row.ip, row.port));
    case ColType:
        // 类型列：注册载荷枚举中文名（未知/未注册由 formatClientType 归一为「—」）
        return QVariant(nexalink_gui::formatClientType(row.clientType));
    case ColStatus:
        return QVariant(QStringLiteral("在线"));  // 模型只含在线会话（断开即移除），恒在线
    case ColRxBytes:
        return QVariant(nexalink_gui::formatBytes(row.rxBytes));
    case ColTxBytes:
        return QVariant(nexalink_gui::formatBytes(row.txBytes));
    case ColRxRate:
        return QVariant(nexalink_gui::formatBytesPerSec(row.rxRate));
    case ColTxRate:
        return QVariant(nexalink_gui::formatBytesPerSec(row.txRate));
    default:
        return QVariant();
    }
}

QVariant ClientsTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    // 列标题（表头展示；行头不显示序号）
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal || section < 0 || section >= ColCount) {
        return QVariant();
    }
    switch (section) {
    case ColClientId: return QVariant(QStringLiteral("客户端 ID"));
    case ColIp: return QVariant(QStringLiteral("IP 地址"));
    case ColType: return QVariant(QStringLiteral("类型"));
    case ColStatus: return QVariant(QStringLiteral("状态"));
    case ColRxBytes: return QVariant(QStringLiteral("RX 累计"));
    case ColTxBytes: return QVariant(QStringLiteral("TX 累计"));
    case ColRxRate: return QVariant(QStringLiteral("RX 速率"));
    case ColTxRate: return QVariant(QStringLiteral("TX 速率"));
    default: return QVariant();
    }
}
