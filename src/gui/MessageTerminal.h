/**
 * @file MessageTerminal.h
 * @brief 彩色标签消息终端组件：RX/TX/SYS 三色标签 + 时间戳富文本行（总览页与消息监控页共用）。
 *
 * ticket 21 定案（grilling Q10-4）：彩色标签终端做，总览页实时消息终端与消息监控页共用组件。
 * 渲染约定：方向标签三色粗体（RX 绿 / TX 蓝 / SYS 黄，暗色主题对比度校验），
 * 时间戳与正文默认色；行数上限内置裁剪（防内存无限增长）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

#include "engine.h"  // MessageDirection（标签着色判定）

class QPlainTextEdit;

// 彩色标签消息终端（QWidget 容器，内嵌 QPlainTextEdit）。
// 线程安全：QWidget 约束——仅 GUI 线程调用（数据经 EngineBridge 信号 queued 投递）。
// 纯展示组件：不感知消息行事件结构，行内容由调用方格式化（nexalink_gui::formatMessageLineBody）；
// 过滤/历史重建属页面层职责（消息监控页），本组件只负责「渲染一行 + 滚动 + 行数上限」。
class MessageTerminal : public QWidget {
    Q_OBJECT

public:
    // 构造。parent: 父控件（QObject 归属；总览页/监控页实例化时传页面，无特殊生命周期语义）
    explicit MessageTerminal(QWidget* parent = nullptr);

    // 追加一行（方向标签 + 时间戳 + 正文；方向标签三色粗体）。
    // timeText: 时间戳展示文本（如 formatMessageTime 产物 "12:00:01.234"）；
    // body: 行正文（消息监控/总览页共用格式化）；暂停滚动时保持滚动位置。
    // 行数上限内置裁剪（超限删最旧行）。
    void appendLine(nexalink::MessageDirection direction, const QString& timeText,
                    const QString& body);

    // 清空全部行
    void clear();

    // 行数上限（QPlainTextEdit 内置裁剪；默认 1000——与日志终端同量级）
    void setMaximumBlockCount(int count);

    // 暂停滚动标记（勾选后追加不自动滚底；日志继续追加，仅保持滚动位置）。
    // 页面层持勾选框状态（消息监控页；总览页不提供暂停，恒滚底）
    void setPauseScroll(bool paused);

    // 内嵌终端（只读；布局/样式扩展用）
    QPlainTextEdit* textEdit() const { return m_edit; }

private:
    // 富文本行渲染（QTextCursor + QTextCharFormat 逐段插入——QPlainTextEdit 的 document
    // 支持字符级格式；beginEditBlock/endEditBlock 包一次重排）
    void renderLine(nexalink::MessageDirection direction, const QString& timeText,
                    const QString& body);

    QPlainTextEdit* m_edit = nullptr;  // 终端（只读；行数上限内置裁剪）
    bool m_pauseScroll = false;        // 暂停滚动标记（追加时保持滚动位置）
};
