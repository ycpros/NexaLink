/**
 * @file StatCard.h
 * @brief 总览页统计卡部件：标题 + 大数值 + 副文本（在线客户端/连接数/接收速率/发送速率复用）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QFrame>

class QLabel;

// 统计卡：固定布局（上标题、中大号数值、下副文本），暗色卡片样式由全局 QSS 提供
//（Theme.cpp 的 QFrame#statCard 规则——QFrame 是 QSS 类型选择器可命中的容器基类，
// QWidget 不匹配 QFrame 选择器，code review spec 轴发现）。
// 数值经 setValue 整串更新（格式化在调用方完成，口径与单位随调用方——Format.h 统一）。
// 线程安全：QWidget 约束——仅 GUI 线程使用。
class StatCard : public QFrame {
    Q_OBJECT

public:
    // title: 卡片标题（如 "在线客户端"）；parent: 所属页面
    explicit StatCard(const QString& title, QWidget* parent = nullptr);

    // 更新数值与副文本（value 为主数值文本，如 "12"；sub 为副文本，如 "TCP 8 / UDP 4"）
    void setValue(const QString& value, const QString& sub);

private:
    QLabel* m_title = nullptr;  // 标题标签（小号、弱化色）
    QLabel* m_value = nullptr;  // 主数值标签（大号、加粗）
    QLabel* m_sub = nullptr;    // 副文本标签（小号、弱化色）
};
