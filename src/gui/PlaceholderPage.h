/**
 * @file PlaceholderPage.h
 * @brief 占位页组件：导航就位的未交付页面（消息监控/消息路由/服务器配置，随 21/23/25 填充）。
 *
 * 本切片（ticket 20 导航骨架）只交付导航信息架构与页面切换，三个后续页面以占位呈现——
 * 居中图标 + 页面名 + 交付说明；后续切片实现正式页面时替换构造即可，导航层无需改动。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QString>
#include <QWidget>

class QLabel;

// 占位页（QWidget 页面；挂载于主窗口 QStackedWidget）。
// 纯展示组件：无数据源、无槽；页面切换由导航层驱动，本组件仅渲染占位内容。
class PlaceholderPage : public QWidget {
    Q_OBJECT

public:
    // iconPath: 占位图标 QRC 路径（页面语义图标，如 :/icons/messages.svg）；
    // title: 页面名（顶栏标题同步展示）；description: 交付说明（页面将提供的内容与切片编号）
    explicit PlaceholderPage(const QString& iconPath, const QString& title,
                             const QString& description, QWidget* parent = nullptr);

private:
    QLabel* m_titleLabel = nullptr;    // 页面名（大字标题）
    QLabel* m_descLabel = nullptr;     // 交付说明（次行灰字）
};
