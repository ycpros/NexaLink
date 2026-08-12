/**
 * @file StatCard.cpp
 * @brief 统计卡部件实现：三行固定布局 + 数值整串更新。
 *
 * @project NexaLink Server
 */

#include "StatCard.h"

#include <QLabel>
#include <QString>
#include <QVBoxLayout>

StatCard::StatCard(const QString& title, QWidget* parent) : QFrame(parent) {
    // 卡片容器：objectName 供全局 QSS 定位（Theme.cpp QFrame#statCard 暗底圆角规则；
    // 继承 QFrame 而非 QWidget——QSS 类型选择器只命中 QFrame 及其子类）
    setObjectName(QStringLiteral("statCard"));

    m_title = new QLabel(title, this);
    // 标题样式：小号 + 弱化色（palette PlaceholderText 色值，Theme.cpp 已设）
    m_title->setStyleSheet(QStringLiteral("font-size: 12px; color: #8a94a3;"));

    m_value = new QLabel(QStringLiteral("0"), this);
    // 主数值样式：大号加粗（原型 .stat .value：25px 700）
    m_value->setStyleSheet(QStringLiteral("font-size: 25px; font-weight: 700;"));

    m_sub = new QLabel(this);
    // 副文本样式：小号弱化（原型 .stat .sub：12px #9fb0c2）
    m_sub->setStyleSheet(QStringLiteral("font-size: 12px; color: #9fb0c2;"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(4);
    layout->addWidget(m_title);
    layout->addWidget(m_value);
    layout->addWidget(m_sub);
    // 四张统计卡等宽拉伸由父级 QHBoxLayout 控制（stretch 均分）
}

void StatCard::setValue(const QString& value, const QString& sub) {
    m_value->setText(value);
    m_sub->setText(sub);
}
