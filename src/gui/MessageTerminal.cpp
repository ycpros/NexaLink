/**
 * @file MessageTerminal.cpp
 * @brief 彩色标签消息终端实现：三色标签富文本行渲染 + 滚动控制 + 行数上限。
 *
 * @project NexaLink Server
 */

#include "MessageTerminal.h"

#include <QColor>
#include <QFont>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QVBoxLayout>

namespace {

// 方向标签颜色（暗色主题下对比度校验：绿 #41d17d 与总览运行绿一致 / 蓝 #4da3ff /
// 黄 #e6b422 与日志搜索高亮黄一致——标签语义与全局视觉语言统一）
const char* kTagColor(nexalink::MessageDirection direction) {
    switch (direction) {
    case nexalink::MessageDirection::Rx:
        return "#41d17d";  // 接收：绿（与顶栏运行状态圆点同色系）
    case nexalink::MessageDirection::Tx:
        return "#4da3ff";  // 发送：蓝（预留方向，当前无生产者）
    case nexalink::MessageDirection::Sys:
        return "#e6b422";  // 系统：黄（事件/警告语义，与日志高亮色统一）
    }
    return "#41d17d";  // 不可达（枚举全覆盖，防编译器未穷尽警告）
}

// 方向标签文本（三态；TX 预留——当前无生产者，标签与过滤下拉保持完整）
const char* kTagText(nexalink::MessageDirection direction) {
    switch (direction) {
    case nexalink::MessageDirection::Rx:
        return "RX";
    case nexalink::MessageDirection::Tx:
        return "TX";
    case nexalink::MessageDirection::Sys:
        return "SYS";
    }
    return "RX";  // 不可达
}

}  // namespace

MessageTerminal::MessageTerminal(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_edit = new QPlainTextEdit(this);
    // accessibleName：Qt 控件默认无 UIA 名称（无障碍缺陷），多终端并存时自动化/无障碍
    // 工具靠此名区分控件（ticket 18 先例：QComboBox/QLineEdit 同名补齐）
    m_edit->setAccessibleName(QStringLiteral("消息终端"));
    m_edit->setReadOnly(true);
    // 行数上限：内置裁剪（research 3.3：setMaximumBlockCount + 追加为高效日志查看器；
    // 防内存无限增长——默认 1000，页面层可按需调大）
    m_edit->setMaximumBlockCount(1000);
    m_edit->setPlaceholderText(QStringLiteral("消息行将显示在此"));
    layout->addWidget(m_edit);
}

// 追加一行：富文本渲染（标签着色 + 时间 + 正文）+ 滚动控制
void MessageTerminal::appendLine(nexalink::MessageDirection direction, const QString& timeText,
                                 const QString& body) {
    renderLine(direction, timeText, body);
    // 滚动控制：暂停滚动时保持滚动条位置（日志继续追加，仅不自动滚底——
    // 与 LogsPage 暂停滚动语义一致）
    if (!m_pauseScroll) {
        m_edit->verticalScrollBar()->setValue(m_edit->verticalScrollBar()->maximum());
    }
}

// 清空全部行（监控页「清空」与过滤重建共用；清空后新行继续追加）
void MessageTerminal::clear() {
    m_edit->clear();
}

void MessageTerminal::setMaximumBlockCount(int count) {
    m_edit->setMaximumBlockCount(count);
}

void MessageTerminal::setPauseScroll(bool paused) {
    m_pauseScroll = paused;
}

// 富文本行渲染：QTextCursor 定位文档尾 → 分段插入（标签粗体着色 / 时间与正文默认格式）。
// beginEditBlock/endEditBlock 包裹：一次文档重排而非逐段（高频消息流不卡界面）
void MessageTerminal::renderLine(nexalink::MessageDirection direction, const QString& timeText,
                                 const QString& body) {
    QTextCursor cursor(m_edit->document());
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    // 步骤 1：方向标签（[RX] 形式，粗体 + 方向色）
    QTextCharFormat tagFormat;
    tagFormat.setForeground(QColor(QString::fromUtf8(kTagColor(direction))));
    tagFormat.setFontWeight(QFont::Bold);
    cursor.insertText(QStringLiteral("[%1] ").arg(QString::fromUtf8(kTagText(direction))), tagFormat);
    // 步骤 2：时间戳 + 正文（默认格式；空正文不插入尾随空格）
    cursor.insertText(timeText + QStringLiteral("  "), QTextCharFormat());
    if (!body.isEmpty()) {
        cursor.insertText(body, QTextCharFormat());
    }
    cursor.insertText(QStringLiteral("\n"), QTextCharFormat());
    cursor.endEditBlock();
}
