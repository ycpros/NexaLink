/**
 * @file LogsPage.h
 * @brief 管理控制台系统日志页：引擎与应用统一日志流 + 级别过滤/搜索/暂停滚动/清空/行数上限。
 *
 * spec：系统日志页（用户故事 9）——引擎与应用统一日志流经自定义输出通道进入界面（引擎 GUI
 * 日志通道批量回调 → EngineBridge 信号），QPlainTextEdit + 最大行数上限（research 3.3），
 * 级别过滤（DEBUG+ 到 ERROR）、搜索、暂停滚动、清空。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QList>            // QList<QTextCursor>（搜索高亮区域集合）
#include <QTextCharFormat>  // QTextCharFormat（高亮格式成员）
#include <QTextCursor>      // QTextCursor（高亮区域位置记录）
#include <QWidget>

#include <vector>

#include "engine.h"  // LogLineEvent（槽参数类型）

#include "QtMetaTypes.h"  // 事件负载元类型声明（moc 拼接 TU 中先于引擎桥展开，见该头注释）

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

// 系统日志页（QWidget 页面；挂载于主窗口 QTabWidget）。
// 线程安全：QWidget 约束——日志行经 EngineBridge 信号（queued）在 GUI 线程追加；
// 历史行保留在页面内（m_allLines），日志通道跨服务器启停存活（引擎级），页面不随启停清空。
// 设计要点：
// - 行数上限：终端 setMaximumBlockCount（QPlainTextEdit 内置裁剪）+ m_allLines 同步裁剪；
// - 级别过滤作用于追加与历史（切换级别时按过滤行重建文本——5000 行上限下重建成本可接受，
//   QPlainTextEdit 无逐行隐藏 API，重建是规格兼容的过滤实现）；
// - 搜索：QTextDocument::find 遍历高亮全部匹配 + 计数（高亮位置由 Qt 随文本变更维护）；
// - 暂停滚动：追加时滚动条位置保持（日志继续追加，仅不自动滚底）。
class LogsPage : public QWidget {
    Q_OBJECT

public:
    explicit LogsPage(QWidget* parent = nullptr);

public slots:
    // 日志行批量（100ms 聚合窗口；追加 + 行数裁剪；暂停滚动时保持滚动位置）
    void onLogLines(const std::vector<nexalink::LogLineEvent>& lines);

private:
    // 构建工具行（级别过滤 + 搜索 + 匹配计数 + 暂停滚动 + 清空）
    void setupToolBar();
    // 级别切换：按当前过滤级别重建终端文本（作用于全部历史行，重建后重新高亮）
    void onFilterLevelChanged();
    // 重建终端文本（级别过滤 + 滚到底部 + 重新搜索高亮）
    void rebuildDocument();
    // 搜索高亮：清除旧高亮 → 遍历 find 高亮全部匹配 → 更新匹配计数
    void applySearchHighlight();
    // 历史行裁剪（m_allLines 与终端显示上限一致）
    void trimToLimit();

    // 行数上限（终端显示 + 历史行保留；QPlainTextEdit 内置裁剪同值，防内存无限增长）
    static constexpr size_t kMaxLogLines = 5000;

    std::vector<nexalink::LogLineEvent> m_allLines;  // 历史行保留（级别重建数据源；行数上限裁剪）

    QPlainTextEdit* m_terminal = nullptr;  // 日志终端（只读；行数上限内置裁剪）
    QComboBox* m_levelFilter = nullptr;    // 级别过滤（DEBUG+ 到 ERROR）
    QLineEdit* m_searchEdit = nullptr;     // 搜索框（高亮匹配 + 计数）
    QLabel* m_matchLabel = nullptr;        // 匹配计数（无搜索词/无匹配时隐藏）
    QCheckBox* m_pauseCheck = nullptr;     // 暂停滚动（追加不自动滚底）
    QPushButton* m_clearButton = nullptr;  // 清空（历史行 + 终端 + 高亮）

    // 当前级别过滤阈值（≥ 阈值显示，默认 INFO——与 server.json logLevel 默认一致；
    // 数值与 nexalink::LogLevel 枚举序对应，初值用强转而非魔法数）
    int m_filterLevel = static_cast<int>(nexalink::LogLevel::Info);
    bool m_pauseScroll = false;  // 暂停滚动标记（追加时保持滚动位置）
    QString m_searchText;        // 搜索词（高亮用；空 = 不高亮）
    QList<QTextCursor> m_highlights;     // 已高亮的匹配区域（恢复默认格式用；Qt 维护位置有效性）
    QTextCharFormat m_highlightFormat;   // 高亮格式（背景色标记匹配区域）
};
