/**
 * @file Theme.cpp
 * @brief 全局暗色主题实现：Fusion 风格 + 手写暗色 QPalette + 少量点缀 QSS。
 *
 * @project NexaLink Server
 */

#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QString>

// 暗色基调（深蓝灰）：与原型暗色页一致（research 5.2：Fusion 完全按 palette 渲染，
// 设置 Window/Base/Text/Highlight 等角色即可；QSS 只做点缀——分组框/卡片圆角与内边距）
namespace {

// 卡片/分组框圆角与内边距的点缀样式（Fusion 默认分组框为直角描边，加圆角与暗底区分层级；
// 全局一条样式规则，主题切换维护成本低）
const char kGroupBoxStyle[] =
    "QGroupBox { border: 1px solid #2d3642; border-radius: 6px; margin-top: 12px; padding: 8px; }"
    "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }";

// 统计卡（StatCard，QFrame 子类）卡片样式：暗底 + 圆角。
// 选择器必须为 QFrame#statCard（QFrame 及子类命中；StatCard 继承 QFrame 即为此——
// 若用 QWidget#statCard 则不匹配，code review spec 轴裁定）
const char kStatCardStyle[] =
    "QFrame#statCard { background: #1b222c; border: 1px solid #2d3642; border-radius: 8px; }";

}  // namespace

void applyDarkTheme(QApplication& app) {
    // 步骤 1：Fusion 风格（原生 Windows 风格不理会自定义 palette，暗色必须 Fusion，research 5.2）
    app.setStyle(QStringLiteral("Fusion"));

    // 步骤 2：暗色 QPalette——按角色逐项设置（Window/Base/AlternateBase/Text/Button/Highlight/
    // HighlightedText + Disabled 组；工具栏/表格/输入框/滚动条均从这些角色取色）
    QPalette palette;
    const QColor window(0x14, 0x1a, 0x22);       // 窗口背景（深蓝灰，页面底色）
    const QColor base(0x11, 0x16, 0x1e);         // 输入/表格基底（比窗口更深一档，层次区分）
    const QColor alternateBase(0x1b, 0x22, 0x2c);  // 表格交替行底色
    const QColor text(0xd8, 0xdf, 0xe8);         // 主文本（浅灰白）
    const QColor button(0x1f, 0x27, 0x33);       // 按钮底色
    const QColor highlight(0x2d, 0x6b, 0xc4);    // 选中高亮（蓝）
    const QColor disabledText(0x5a, 0x64, 0x72);  // 禁用文本（暗灰）

    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, alternateBase);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::PlaceholderText, disabledText);
    palette.setColor(QPalette::Button, button);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::Highlight, highlight);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::ToolTipBase, button);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Link, QColor(0x4d, 0xa3, 0xff));  // 链接蓝（与流量图 TX 线一致）
    // Disabled 组：禁用控件文本与边框弱化（如停止按钮未启动时的外观）
    palette.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x33, 0x3d, 0x4a));

    app.setPalette(palette);

    // 步骤 3：点缀 QSS（分组框圆角 + 统计卡暗底；全局生效，全页面一致）
    app.setStyleSheet(QString::fromLatin1(kGroupBoxStyle) + QString::fromLatin1(kStatCardStyle));
}
