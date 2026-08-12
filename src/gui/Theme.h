/**
 * @file Theme.h
 * @brief 管理控制台全局主题：Fusion 风格 + 暗色 QPalette 应用入口。
 *
 * spec：Fusion 风格 + 暗色 QPalette（research/qt-gui-facts.md 5.2——原生 Windows 风格
 * 不理会自定义 palette，暗色必须 Fusion）。MVP 固定暗色，不跟随系统明暗切换（范围约束）。
 *
 * @project NexaLink Server
 */

#pragma once

class QApplication;

// 应用全局暗色主题（须在任何控件创建之前调用——QApplication 级样式与调色板生效时机，
// spec：Fusion 暗色主题与图标资源在全部页面一致）。
void applyDarkTheme(QApplication& app);
