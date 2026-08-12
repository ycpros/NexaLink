/**
 * @file MainWindow.h
 * @brief 管理控制台主窗口：MVP 骨架阶段的空窗口外壳。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QMainWindow>
#include <QString>

// 管理控制台主窗口：当前仅承载窗口外壳（标题/默认尺寸）与配置目录（--config-dir 解析结果），
// 只读三页（总览/客户端管理/系统日志）由后续 GUI 切片逐页填充。
// 线程安全：QWidget 及其子类仅允许 GUI 线程使用（Qt 控件线程约束）。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    // configDir: --config-dir 解析结果（空 = 使用缺省：可执行文件同目录）。
    // 骨架阶段仅保存；引擎启动接线（Engine::start(configDir)）随 GUI 引擎桥切片（ticket 17）消费
    explicit MainWindow(const QString& configDir = QString(), QWidget* parent = nullptr);

private:
    QString m_configDir;  // 配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录，ticket 17 接线点）
};
