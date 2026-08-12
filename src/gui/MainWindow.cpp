/**
 * @file MainWindow.cpp
 * @brief 管理控制台主窗口实现。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"

MainWindow::MainWindow(const QString& configDir, QWidget* parent)
    : QMainWindow(parent), m_configDir(configDir) {
    // 窗口标题：产品名 + 角色；后续切片在标题栏补充运行状态指示
    setWindowTitle(QStringLiteral("NexaLink 管理控制台"));
    // 默认尺寸：骨架阶段取原型页面宽高比例，后续按三页布局自适应（跨平台纪律：不假设 DPI）
    resize(1100, 720);
}
