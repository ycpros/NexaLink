/**
 * @file RoutesTableModel.cpp
 * @brief 路由规则表模型实现：路由配置快照 → 预格式化五列行 + 禁用行标灰。
 *
 * @project NexaLink Server
 */

#include "RoutesTableModel.h"

#include <QBrush>
#include <QColor>
#include <QStringList>

#include <string>  // std::string（来源/目标格式化入参）

#include "Format.h"  // formatMessageName（消息 ID → 名称展示，单一来源）

namespace {

// 目标元素展示（组名 → "GROUP:组名" 前缀，与来源列同一展示形式——原型规则表 GROUP:AIR
// 形式；"ALL" 广播关键字原样；其余为客户端 ID 原样）。
// 组名判定依赖组列表（groups 快照），与来源列共用（ticket 23：目标数组合并显示）
QString formatTarget(const std::string& target, const std::unordered_set<std::string>& groups) {
    if (groups.count(target) != 0) {
        return QStringLiteral("GROUP:") + QString::fromStdString(target);
    }
    return QString::fromStdString(target);
}

// 来源展示三态（ticket 23：来源显示客户端 ID/组名/ANY）：空或 "*" = ANY；
// 组名（在组列表）→ "GROUP:组名"；否则按客户端 ID 原样
QString formatSource(const std::optional<std::string>& src,
                     const std::unordered_set<std::string>& groups) {
    if (!src.has_value() || *src == "*") {
        return QStringLiteral("ANY");
    }
    if (groups.count(*src) != 0) {
        return QStringLiteral("GROUP:") + QString::fromStdString(*src);
    }
    return QString::fromStdString(*src);
}

// 禁用行前景色（标灰）：暗色主题下的禁用态可辨识灰（0x8a95a3——与占位页描述灰字同色系；
// 启用行返回默认前景——视图取 palette 文本色，不覆写）
QBrush disabledForeground() {
    return QBrush(QColor(0x8a, 0x95, 0xa3));
}

}  // namespace

RoutesTableModel::RoutesTableModel(QObject* parent)
    : QAbstractTableModel(parent) {}

// 应用路由配置快照：预格式化全部规则行（组名判定用 groups 集合——来源/目标展示数据源；
// 规则表已按优先级升序排序（loadRoutesConfig 保证），行顺序即展示顺序）
void RoutesTableModel::applyRouteConfig(const nexalink::RouteConfig& cfg) {
    beginResetModel();
    m_rows.clear();
    m_rows.reserve(cfg.rules.size());
    for (const nexalink::RouteRule& rule : cfg.rules) {
        RuleRow row;
        row.priority = QString::number(rule.priority);
        // 消息列：通配 "*"（nullopt）显示 "*"（全部消息）；具体 ID 显示名称形式
        //（"0x1001 PositionUpdate"——与消息监控页同源展示，Format.h 单一来源）
        row.msgId = rule.msgId.has_value()
                        ? nexalink_gui::formatMessageName(*rule.msgId)
                        : QStringLiteral("*");
        row.source = formatSource(rule.src, cfg.groups);
        // 目标列：数组合并显示（", " 连接；组名 GROUP: 前缀 / ALL 原样 / 客户端 ID 原样）
        QStringList targetParts;
        targetParts.reserve(static_cast<int>(rule.targets.size()));
        for (const std::string& target : rule.targets) {
            targetParts.append(formatTarget(target, cfg.groups));
        }
        row.targets = targetParts.join(QStringLiteral(", "));
        row.enabled = rule.enabled;  // 启用状态（ticket 23：禁用行标灰 + 状态列）
        m_rows.push_back(std::move(row));
    }
    endResetModel();
}

// 清空全部行（服务器停止：配置生命周期 = 运行期，停止后无配置可展示）
void RoutesTableModel::clearRows() {
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

int RoutesTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int RoutesTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColCount;
}

// 单元格数据：展示文本（DisplayRole）+ 禁用行前景色（ForegroundRole——
// 禁用行整体标灰，ticket 23 验收；启用行返回默认，视图取 palette 文本色）
QVariant RoutesTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size())) {
        return QVariant();
    }
    const RuleRow& row = m_rows[static_cast<size_t>(index.row())];
    if (role == Qt::ForegroundRole) {
        // 禁用行标灰（全部列统一——禁用规则整体可辨识）
        return row.enabled ? QVariant() : QVariant(disabledForeground());
    }
    if (role != Qt::DisplayRole) {
        return QVariant();
    }
    switch (index.column()) {
    case ColPriority:
        return row.priority;
    case ColMsgId:
        return row.msgId;
    case ColSource:
        return row.source;
    case ColTargets:
        return row.targets;
    case ColStatus:
        // 状态列文本（「启用」/「禁用」；颜色由行前景色统一标灰）
        return row.enabled ? QStringLiteral("启用") : QStringLiteral("禁用");
    default:
        return QVariant();
    }
}

QVariant RoutesTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    // 表头（五列与原型一致：优先级/消息/来源/目标/状态；横向表头显示）
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return QVariant();
    }
    switch (section) {
    case ColPriority:
        return QStringLiteral("优先级");
    case ColMsgId:
        return QStringLiteral("消息");
    case ColSource:
        return QStringLiteral("来源");
    case ColTargets:
        return QStringLiteral("目标");
    case ColStatus:
        return QStringLiteral("状态");
    default:
        return QVariant();
    }
}
