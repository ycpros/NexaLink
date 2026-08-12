/**
 * @file PlaceholderPage.cpp
 * @brief 占位页实现：居中图标 + 页面名 + 交付说明的静态布局。
 *
 * @project NexaLink Server
 */

#include "PlaceholderPage.h"

#include <QIcon>
#include <QLabel>
#include <QVBoxLayout>

PlaceholderPage::PlaceholderPage(const QString& iconPath, const QString& title,
                                 const QString& description, QWidget* parent)
    : QWidget(parent) {
    // 居中布局：图标（QRC）+ 页面名 + 交付说明；垂直居中拉伸
    auto* layout = new QVBoxLayout(this);
    layout->setAlignment(Qt::AlignCenter);
    layout->setSpacing(8);

    // 占位图标（页面语义图标，QRC 打包；48px 展示）
    auto* iconLabel = new QLabel(this);
    iconLabel->setPixmap(QIcon(iconPath).pixmap(48, 48));
    layout->addWidget(iconLabel, 0, Qt::AlignHCenter);

    // 页面名（大字标题；与顶栏页面标题一致）
    m_titleLabel = new QLabel(title, this);
    m_titleLabel->setAlignment(Qt::AlignHCenter);
    m_titleLabel->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: 600;"));
    layout->addWidget(m_titleLabel);

    // 交付说明（次行灰字：页面将提供的内容与交付切片；换行防长文本挤压布局）
    m_descLabel = new QLabel(description, this);
    m_descLabel->setAlignment(Qt::AlignHCenter);
    m_descLabel->setStyleSheet(QStringLiteral("color: #8a95a3;"));
    m_descLabel->setWordWrap(true);
    layout->addWidget(m_descLabel);
}
