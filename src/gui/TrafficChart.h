/**
 * @file TrafficChart.h
 * @brief 自绘实时流量图：QPainter 绘制最近 60 秒 RX/TX 折线（环形缓冲 + 合并刷新）。
 *
 * spec：实时流量图自绘 QPainter（Qt Charts 因 GPL-3.0-only 许可排除，research/qt-gui-facts.md 2）；
 * 数据源 = 统计快照（1s 一次）的 rx/tx 字节速率，环形缓冲容量 60（快照频率 1Hz × 60s），
 * 绘制由 100ms 定时器合并刷新（QWidget::update 本身合并同帧重绘，定时器再节流——research 4.3）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QTimer>
#include <QVector>
#include <QWidget>

// 实时流量图（自绘）。
// 线程安全：QWidget 约束——数据经槽（GUI 线程）写入，重绘在 GUI 线程 paintEvent；
// appendSample/reset 仅允许 GUI 线程调用（总览页槽链在 GUI 线程执行）。
class TrafficChart : public QWidget {
    Q_OBJECT

public:
    // 环形缓冲容量：最近 60 秒（快照 1 秒一次 → 60 个采样点，spec：最近 60 秒 RX/TX）
    static constexpr int kSamples = 60;

    explicit TrafficChart(QWidget* parent = nullptr);

    // 追加一对采样（rxBytesPerSec/txBytesPerSec: 引擎快照的全局字节速率）。
    // 写环形缓冲 + 触发合并刷新（数据与重绘解耦——本方法只改数据，paint 由定时器驱动）
    void appendSample(double rxBytesPerSec, double txBytesPerSec);

    // 清空全部样本（服务器重启时调用——流量窗口不跨越停机时长，spec：统计生命周期仅在线）
    void reset();

protected:
    // 自绘入口：背景网格 + Y 轴刻度 + RX/TX 折线 + 图例（paintEvent 全部逻辑）
    void paintEvent(QPaintEvent* event) override;

private:
    // 计算当前窗口的最大速率（Y 轴自适应上限；无样本返回 0）
    double maxRate() const;

    // 环形缓冲读写：m_head 指向下一个写入位置，m_count 为有效样本数（< kSamples 时为前部段）
    QVector<double> m_rx;   // RX 字节速率环形缓冲（B/s）
    QVector<double> m_tx;   // TX 字节速率环形缓冲（B/s）
    int m_head = 0;         // 写指针（环形覆盖；达到容量后覆盖最旧样本）
    int m_count = 0;        // 有效样本数（0 = 无样本；容量内单调递增）

    QTimer m_refreshTimer;  // 合并刷新定时器（100ms，Qt 自动合并同帧重绘——research 4.3 合并节流）
};
