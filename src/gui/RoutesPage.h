/**
 * @file RoutesPage.h
 * @brief 管理控制台消息路由页：路由规则表（五列 + 禁用行标灰）+ 在线编辑（新增/编辑/删除/
 * 启用禁用 → 保存写回 routes.json，重启生效）+ 路由模型示意（静态文本）。
 *
 * spec 用户故事 36（ticket 23 展示部分 + ticket 24 编辑部分）：左侧「消息路由规则」卡片
 * （规则表五列：优先级/消息/来源/目标/状态 + 工具条：新增/编辑/删除/启用禁用/保存 + 状态
 * 提示「未保存的更改」/「已保存，重启后生效」），右侧「路由模型」卡片（静态示意）。
 * 编辑模型（ticket 24 定案）：页面持有草稿（引擎快照拷贝 + 编辑操作就地修改），「保存」
 * 才经引擎 API 校验写回 routes.json（.bak 备份 + 原子写，重启生效——ADR 0004 不做热生效；
 * 运行中保存后引擎行为不变，以「重启后生效」提示弥合界面预期）。
 * 数据源 = 引擎路由配置快照（EngineBridge::routeConfig，serverStarted 后拉取——引擎侧查询
 * 而非重读磁盘；配置生命周期 = 运行期，serverStopped 后清空草稿与表格并提示）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

#include <optional>
#include <vector>

#include "router/RuleMatcher.h"  // RouteRule / RouteConfig（草稿与保存入参）

class QLabel;
class QPushButton;
class QTableView;

class EngineBridge;
class RoutesTableModel;

// 消息路由页（QWidget 页面；挂载于主窗口 QStackedWidget）。
// 线程安全：QWidget 约束——路由配置快照与草稿仅 GUI 线程访问（serverStarted 信号 queued
// 投递 GUI 线程拉取；保存经引擎 API 同步调用——写盘校验在调用线程完成，引擎侧无锁需求）。
class RoutesPage : public QWidget {
    Q_OBJECT

public:
    // 构造。bridge: 引擎桥（路由配置快照查询 + 规则保存通道；非拥有，主窗口生命周期内有效）
    explicit RoutesPage(EngineBridge* bridge, QWidget* parent = nullptr);

signals:
    // 操作结果反馈（保存成功/失败等；MainWindow 显示到状态栏——命令反馈不静默吞错，ticket 24）
    void statusMessage(const QString& message);

public slots:
    // 服务器启动成功：拉取路由配置快照 → 草稿 = 快照 → 规则表填充（编辑基准线；
    // 上次保存的「已保存，重启后生效」提示使命完成，随新快照复位）
    void onServerStarted();

    // 服务器已停止：清空草稿与规则表 + 显示提示（配置生命周期 = 运行期——停止后无配置
    // 可展示；未保存的草稿随之丢弃，诚实语义：停止前未保存 = 编辑未生效）
    void onServerStopped();

private slots:
    // 「新增规则」：编辑对话框（默认值）→ 接受后入草稿并稳定排序（同优先级保持添加顺序）
    void onAddRule();
    // 「编辑规则」：选中行 → 编辑对话框（当前值）→ 接受后替换草稿行
    void onEditRule();
    // 「删除规则」：确认对话框（规则摘要 + 保存后生效说明）→ 确认后移除草稿行
    void onDeleteRule();
    // 「启用/禁用」：切换选中行 enabled（消费 ticket 23 字段；表格标灰随草稿刷新）
    void onToggleEnabled();
    // 「保存」：草稿经引擎 API 校验写回 routes.json——成功提示「已保存，重启后生效」；
    // 失败弹框显示定位错误（field + reason，校验失败不写盘）
    void onSave();

private:
    // 构建左侧「消息路由规则」卡片（工具条 + 规则表视图 + 未启动提示）
    QWidget* buildRulesCard();
    // 构建右侧「路由模型」卡片（静态文本示意：来源会话→协议解码→消息分发→
    // 单播/组播/广播/本地处理——terminal 风格逐行文本，原型 routes 页路由模型区）
    QWidget* buildModelCard();
    // 提示可见性切换（未启动/已停止：显示「启动服务器后加载路由配置」；运行中：隐藏）
    void setHintVisible(bool visible);
    // 选中行刷新（表格重置后按行号恢复选中——编辑/切换/删除后的焦点保持；无则无选中）
    void selectRow(int row);
    // 当前选中行（无选中返回 -1；QTableView 单选模式，selectionModel 查询）
    int selectedRow() const;
    // 编辑状态同步（按钮使能 = 运行中 + 选中行（新增/保存例外）+ 保存按钮 = 运行中 + 有未保存更改）
    void updateButtons();
    // 未保存更改标记维护（dirty=true 显示「未保存的更改」；保存成功由调用方直接设置提示文本）
    void setDirty(bool dirty);
    // 规则摘要（删除确认对话框展示：优先级 / 消息名 / 来源 / 目标——展示形式与表格一致）
    QString ruleSummary(const nexalink::RouteRule& rule) const;
    // 草稿规则稳定排序（同优先级保持添加顺序——与引擎启动加载排序语义一致）
    void sortDraftRules();

    EngineBridge* m_bridge = nullptr;   // 引擎桥（快照查询 + 保存通道；非拥有）
    RoutesTableModel* m_model = nullptr;  // 规则表模型（草稿全量替换）
    QTableView* m_view = nullptr;         // 规则表视图（五列；单选模式——编辑操作定位行）
    QLabel* m_hintLabel = nullptr;        // 未启动提示（「启动服务器后加载路由配置」）
    std::optional<nexalink::RouteConfig> m_draft;  // 编辑草稿（= 引擎快照 + 编辑操作；保存后与磁盘一致）
    bool m_running = false;               // 服务器运行中（编辑/保存可用性；onServerStarted/Stopped 维护）
    bool m_dirty = false;                 // 有未保存的更改（编辑操作置位，保存成功/重新加载复位）
    QPushButton* m_addButton = nullptr;       // 「新增」按钮
    QPushButton* m_editButton = nullptr;      // 「编辑」按钮
    QPushButton* m_deleteButton = nullptr;    // 「删除」按钮
    QPushButton* m_toggleButton = nullptr;    // 「启用/禁用」按钮（文本随选中行状态动态）
    QPushButton* m_saveButton = nullptr;      // 「保存」按钮（有未保存更改才可用）
    QLabel* m_saveStateLabel = nullptr;       // 保存状态提示（未保存的更改 / 已保存，重启后生效）
};
