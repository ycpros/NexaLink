/**
 * @file MainWindow.h
 * @brief 管理控制台主窗口：MVP 骨架阶段的空窗口外壳。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QMainWindow>

// 管理控制台主窗口：当前仅承载窗口外壳（标题/默认尺寸），
// 只读三页（总览/客户端管理/系统日志）由后续 GUI 切片逐页填充。
// 线程安全：QWidget 及其子类仅允许 GUI 线程使用（Qt 控件线程约束）。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
};
