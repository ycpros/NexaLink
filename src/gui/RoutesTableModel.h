/**
 * @file RoutesTableModel.h
 * @brief 消息路由页规则表模型：只读五列（优先级/消息/来源/目标/状态），数据 = 引擎路由配置快照。
 *
 * spec 用户故事 36 展示部分（ticket 23）：规则表五列与原型一致——来源显示客户端 ID/组名/ANY
 * （组名带 GROUP: 前缀与同名客户端 ID 区分，原型展示形式），目标数组合并显示，禁用行标灰
 * （enabled=false，ticket 23 引擎字段）。数据源 = Engine::routeConfig 快照（serverStarted 后
 * 拉取，页面只读——编辑随 ticket 24）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QAbstractTableModel>
#include <QString>

#include <vector>

#include "router/RuleMatcher.h"  // RouteConfig（applyRouteConfig 数据源）

// 路由规则表模型：列 = 优先级 / 消息 / 来源 / 目标 / 状态（与原型规则表一致）。
// 行数据在 applyRouteConfig 时预格式化（规则条数少——数十条以内，格式化成本可忽略；
// 展示文本单一来源，data() 零计算）；禁用行前景色标灰（ForegroundRole 返回灰色——
// 0x8a95a3 与占位页描述灰字同色系，暗色主题下禁用态可辨识）。
// 线程安全：模型只允许 GUI 线程操作（全量替换 + 整表通知；视图随模型变更重绘）。
class RoutesTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    // 列序（headerData/data 共用；新增列改此处 + data 分发）
    enum Column {
        ColPriority = 0,  // 优先级（数值小优先；规则表已按优先级升序排序）
        ColMsgId,         // 消息（"0x1001 PositionUpdate" 名称形式 / "*" 通配全部消息）
        ColSource,        // 来源（ANY / "GROUP:组名" / 客户端 ID 原样）
        ColTargets,       // 目标（数组合并显示，", " 连接；组名带 GROUP: 前缀 / "ALL" 原样）
        ColStatus,        // 状态（「启用」/「禁用」；禁用行前景色标灰）
        ColCount,         // 列数（哨兵）
    };

    // 构造。parent: Qt 对象树父对象（页面持有模型时传页面，生命周期随页面）
    explicit RoutesTableModel(QObject* parent = nullptr);

    // 应用路由配置快照（serverStarted 后经 EngineBridge::routeConfig 拉取；全量替换 +
    // 整表通知——规则表规模小，重建成本可忽略）
    void applyRouteConfig(const nexalink::RouteConfig& cfg);

    // 清空全部行（服务器停止时调用——配置生命周期 = 运行期，停止后无配置可展示）
    void clearRows();

    // QAbstractTableModel 虚函数（模型只读；视图惰性取数）
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    // 规则展示行（applyRouteConfig 预格式化产物；展示文本与启用状态）
    struct RuleRow {
        QString priority;  // 优先级文本（数值，规则表已排序）
        QString msgId;     // 消息列（名称形式或 "*"）
        QString source;    // 来源列（ANY / GROUP:组名 / 客户端 ID）
        QString targets;   // 目标列（合并显示）
        bool enabled = true;  // 启用状态（状态列文本 + 前景色判定）
    };

    std::vector<RuleRow> m_rows;  // 行数据（顺序 = 引擎规则表顺序 = 优先级升序）
};
