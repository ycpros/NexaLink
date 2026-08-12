/**
 * @file MonitorPage.h
 * @brief 管理控制台消息监控页：hex 流式终端（方向标签/时间戳/Msg 名/Seq/Len/截断 hex + 结果描述）
 * + 过滤（消息 ID/客户端 ID 子串 + 方向下拉）+ 暂停滚动 + 清空 + 「已丢弃 N 条」提示。
 *
 * spec 用户故事 35：消息监控页实时查看业务消息（方向/时间戳/报文 hex），按消息 ID/客户端 ID/
 * 方向过滤。数据源 = 引擎消息行事件（EngineBridge::messageLine，限速放行）+ 统计快照
 * （EngineBridge::statsSnapshot，「已丢弃 N 条」随快照更新）。
 * 过滤语义（与 LogsPage 级别过滤同哲学）：作用于追加与历史——切换过滤条件时按当前条件重建
 * 终端文本；历史行结构保留（方向/时间戳/消息 ID/来源/正文），重建时逐行判定。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

#include <cstdint>  // uint16_t（历史行消息 ID）
#include <vector>

#include "engine.h"  // MessageLineEvent / StatsSnapshot（槽参数类型）

#include "QtMetaTypes.h"  // 事件负载元类型声明（moc 拼接 TU 中先于引擎桥展开，见该头注释）

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

class MessageTerminal;

// 消息监控页（QWidget 页面；挂载于主窗口 QStackedWidget）。
// 线程安全：QWidget 约束——消息行/统计快照经 EngineBridge 信号（queued）在 GUI 线程处理；
// 页面数据（历史行/过滤状态）仅 GUI 线程访问。
// 设计要点：
// - 展示行性能有界：截断 hex 由引擎侧组装（前 64B + 省略标记），GUI 零计算；
// - 历史行上限 5000（与日志页同量级）；过滤重建成本 = 5000 行 × 子串判定，可接受；
// - 「已丢弃 N 条」：限速丢弃累计（快照字段），N=0 隐藏——正常运行不占位；
// - 暂停滚动/清空与 LogsPage 语义一致；清空不清已丢弃提示（引擎状态，随快照继续更新）。
class MonitorPage : public QWidget {
    Q_OBJECT

public:
    // 构造。parent: 父控件（QObject 归属；MainWindow 挂载于页面堆栈时传堆栈，无特殊生命周期语义）
    explicit MonitorPage(QWidget* parent = nullptr);

public slots:
    // 消息行（限速放行）：入历史 + 按当前过滤条件判定是否入终端
    void onMessageLine(const nexalink::MessageLineEvent& line);

    // 统计快照（1s 一次）：「已丢弃 N 条」提示更新（限速丢弃累计，N=0 隐藏）
    void onStatsSnapshot(const nexalink::StatsSnapshot& snap);

    // 服务器已停止：丢弃提示隐藏（无新快照更新；历史行保留——与日志页保留历史语义一致）
    void onServerStopped();

private:
    // 历史行（过滤重建数据源；字段按过滤判定需要保留——方向/消息 ID/来源/正文）
    struct MonitorLine {
        nexalink::MessageDirection direction;  // 方向（方向过滤判定）
        uint16_t msgId;                        // 消息 ID（消息 ID 子串过滤判定源）
        QString sourceClientId;                // 来源客户端 ID（客户端 ID 子串过滤判定）
        QString body;                          // 行正文（共用格式化产物，重建直接复用）
        uint64_t timestampMs;                  // 事件时刻（服务器毫秒时钟，展示用）
    };

    // 构建工具行（消息 ID 过滤 + 客户端 ID 过滤 + 方向下拉 + 暂停滚动 + 清空 + 已丢弃提示）
    void setupToolBar();
    // 过滤判定（方向精确 + 消息 ID/客户端 ID 大小写不敏感子串；追加与历史重建共用）
    bool passesFilter(const MonitorLine& line) const;
    // 按当前过滤条件重建终端文本（切换过滤/清空后恢复——作用于全部历史行）
    void rebuildDocument();
    // 历史行裁剪（与终端行数上限一致）
    void trimToLimit();
    // 终端追加一行（时间戳格式化 + 彩色标签组件渲染）
    void appendToTerminal(const MonitorLine& line);

    // 行数上限（历史保留 + 终端显示；QPlainTextEdit 内置裁剪同值，防内存无限增长）
    static constexpr size_t kMaxMonitorLines = 5000;

    std::vector<MonitorLine> m_allLines;  // 历史行（过滤重建数据源；行数上限裁剪）

    MessageTerminal* m_terminal = nullptr;     // 彩色标签终端（RX/TX/SYS 三色）
    QLineEdit* m_msgIdFilter = nullptr;        // 消息 ID 子串过滤（十六进制形式，大小写不敏感）
    QLineEdit* m_clientFilter = nullptr;       // 客户端 ID 子串过滤（大小写不敏感）
    QComboBox* m_directionFilter = nullptr;    // 方向下拉（全部/RX/TX/SYS）
    QCheckBox* m_pauseCheck = nullptr;         // 暂停滚动（追加不自动滚底）
    QPushButton* m_clearButton = nullptr;      // 清空（历史 + 终端）
    QLabel* m_droppedLabel = nullptr;          // 「已丢弃 N 条」提示（超限时可见，随快照更新）
};
