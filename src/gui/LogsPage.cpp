/**
 * @file LogsPage.cpp
 * @brief 系统日志页实现：日志流追加（过滤/裁剪/暂停滚动）+ 级别重建 + 搜索高亮 + 清空。
 *
 * @project NexaLink Server
 */

#include "LogsPage.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>

LogsPage::LogsPage(QWidget* parent) : QWidget(parent) {
    // 页面布局：工具行（级别过滤/搜索/暂停滚动/清空）+ 日志终端（垂直拉伸占余）
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    setupToolBar();

    m_terminal = new QPlainTextEdit(this);
    m_terminal->setReadOnly(true);
    // 行数上限：QPlainTextEdit 内置裁剪（research 3.3：setMaximumBlockCount + 追加为高效
    // 日志查看器；防内存无限增长，与 m_allLines 裁剪同值）
    m_terminal->setMaximumBlockCount(static_cast<int>(kMaxLogLines));
    m_terminal->setPlaceholderText(QStringLiteral("引擎与应用统一日志流将显示在此"));
    rootLayout->addWidget(m_terminal, 1);

    // 高亮格式（暗色主题下黄底黑字，与暗色 palette 对比清晰）
    m_highlightFormat.setBackground(QColor(QStringLiteral("#e6b422")));
    m_highlightFormat.setForeground(QColor(QStringLiteral("#1a1c22")));
}

// 工具行：级别过滤（DEBUG+ 到 ERROR）+ 搜索框 + 匹配计数 + 暂停滚动 + 清空
void LogsPage::setupToolBar() {
    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);

    // 级别过滤（默认 INFO——与 server.json logLevel 默认一致；过滤作用于追加与历史；
    // accessibleName：Qt 控件默认无 UIA 名称，无障碍工具/自动化依赖此名区分控件）
    m_levelFilter = new QComboBox(this);
    m_levelFilter->setAccessibleName(QStringLiteral("日志级别过滤"));
    m_levelFilter->addItem(QStringLiteral("级别：DEBUG"), static_cast<int>(nexalink::LogLevel::Debug));
    m_levelFilter->addItem(QStringLiteral("级别：INFO"), static_cast<int>(nexalink::LogLevel::Info));
    m_levelFilter->addItem(QStringLiteral("级别：WARN"), static_cast<int>(nexalink::LogLevel::Warn));
    m_levelFilter->addItem(QStringLiteral("级别：ERROR"), static_cast<int>(nexalink::LogLevel::Error));
    m_levelFilter->setCurrentIndex(1);  // INFO（默认显示级别）
    toolbar->addWidget(m_levelFilter);
    // 级别下拉 → 重建终端：过滤条件变化作用于全部历史行（QPlainTextEdit 无逐行隐藏 API）
    connect(m_levelFilter, &QComboBox::currentIndexChanged, this, [this](int) {
        onFilterLevelChanged();
    });

    // 搜索框（高亮匹配行内文本 + 匹配计数；不区分大小写；accessibleName 同级别过滤注释）
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索日志内容"));
    m_searchEdit->setAccessibleName(QStringLiteral("搜索日志内容"));
    m_searchEdit->setClearButtonEnabled(true);
    toolbar->addWidget(m_searchEdit, 1);
    // 搜索框 → 高亮：词变化即重跑匹配高亮（作用于当前显示的过滤后文本）
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_searchText = text.trimmed();
        applySearchHighlight();
    });

    // 匹配计数（无搜索词/无匹配时隐藏）
    m_matchLabel = new QLabel(this);
    m_matchLabel->setStyleSheet(QStringLiteral("color: #8a94a3; font-size: 11px;"));
    m_matchLabel->setVisible(false);
    toolbar->addWidget(m_matchLabel);

    // 暂停滚动（勾选后追加不自动滚底——滚动位置保持，日志继续追加）
    m_pauseCheck = new QCheckBox(QStringLiteral("暂停滚动"), this);
    toolbar->addWidget(m_pauseCheck);
    // 暂停滚动勾选 → 页面标记：追加路径按标记决定是否滚底
    connect(m_pauseCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_pauseScroll = checked;
    });

    // 清空（历史行 + 终端 + 高亮与计数）
    m_clearButton = new QPushButton(QStringLiteral("清空"), this);
    toolbar->addWidget(m_clearButton);
    // 清空按钮 → 全清：日志流继续追加（清空后从新日志重新积累）
    connect(m_clearButton, &QPushButton::clicked, this, [this]() {
        m_allLines.clear();
        m_highlights.clear();
        m_matchLabel->clear();
        m_matchLabel->setVisible(false);
        m_terminal->clear();
    });

    static_cast<QVBoxLayout*>(layout())->addLayout(toolbar);
}

// 日志行批量追加（100ms 聚合窗口）：历史保留 + 级别过滤拼接 + 批量插入 + 滚动控制。
// 批量插入用 beginEditBlock/endEditBlock 包裹——一次重排而非逐行（高频日志不卡界面）
void LogsPage::onLogLines(const std::vector<nexalink::LogLineEvent>& lines) {
    if (lines.empty()) {
        return;
    }
    // 步骤 1：历史行保留（级别重建数据源；行数上限裁剪与终端一致）
    m_allLines.insert(m_allLines.end(), lines.begin(), lines.end());
    trimToLimit();
    // 步骤 2：按当前级别过滤拼接（≥ 阈值显示；批量拼入一次插入）
    QString batch;
    for (const auto& line : lines) {
        if (static_cast<int>(line.level) >= m_filterLevel) {
            batch += QString::fromStdString(line.text) + QLatin1Char('\n');
        }
    }
    if (batch.isEmpty()) {
        return;  // 本批无符合级别行（如过滤 WARN 时到达 Debug 行）：不入终端
    }
    QTextCursor cursor(m_terminal->document());
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    cursor.insertText(batch);
    cursor.endEditBlock();
    // 步骤 3：滚动控制——暂停滚动时保持滚动条位置（日志继续追加，仅不自动滚底）
    if (!m_pauseScroll) {
        m_terminal->verticalScrollBar()->setValue(m_terminal->verticalScrollBar()->maximum());
    }
}

// 级别切换：过滤阈值更新 + 重建终端（作用于全部历史行——级别过滤「正确」的完整语义）
void LogsPage::onFilterLevelChanged() {
    m_filterLevel = m_levelFilter->currentData().toInt();
    rebuildDocument();
}

// 重建终端文本：按当前级别过滤 m_allLines 拼接 → setPlainText（一次重建，5000 行上限下
// 成本可接受）→ 滚到底部 → 重新搜索高亮（document 重建后旧高亮区域已失效）
void LogsPage::rebuildDocument() {
    QString text;
    for (const auto& line : m_allLines) {
        if (static_cast<int>(line.level) >= m_filterLevel) {
            text += QString::fromStdString(line.text) + QLatin1Char('\n');
        }
    }
    m_terminal->setPlainText(text);
    m_terminal->verticalScrollBar()->setValue(m_terminal->verticalScrollBar()->maximum());
    applySearchHighlight();
}

// 搜索高亮：清除旧高亮（恢复默认格式）→ 遍历 find 高亮全部匹配 → 更新匹配计数。
// 高亮区域位置由 QTextDocument 维护（追加/裁剪后自动调整，Qt 保证 QTextCursor 有效性；
// setPlainText 重建后旧区域失效——rebuildDocument 先清空再重跑本函数）
void LogsPage::applySearchHighlight() {
    // 步骤 1：恢复旧高亮区域的默认格式（QTextCharFormat 默认构造 = 文档默认格式）
    for (const QTextCursor& area : m_highlights) {
        QTextCursor cursor = area;
        cursor.setCharFormat(QTextCharFormat());
    }
    m_highlights.clear();
    m_matchLabel->clear();
    m_matchLabel->setVisible(false);
    if (m_searchText.isEmpty()) {
        return;  // 无搜索词：不高亮
    }
    // 步骤 2：遍历匹配（find 从上一次匹配尾部继续；默认大小写不敏感），逐处合并高亮格式
    QTextDocument* doc = m_terminal->document();
    QTextCursor cursor(doc);
    int count = 0;
    while (true) {
        cursor = doc->find(m_searchText, cursor);
        if (cursor.isNull()) {
            break;  // 无更多匹配（find 从指定位置起，到头返回空光标）
        }
        cursor.mergeCharFormat(m_highlightFormat);
        m_highlights.append(cursor);
        ++count;
    }
    // 步骤 3：匹配计数（有搜索词即有计数显示；0 条也显示——用户可见搜索无果）
    m_matchLabel->setText(QStringLiteral("匹配 %1 条").arg(count));
    m_matchLabel->setVisible(true);
}

// 历史行裁剪：m_allLines 超出上限删最旧（终端 setMaximumBlockCount 同步裁剪显示；
// 两处上限一致——内存与视图同步收敛）
void LogsPage::trimToLimit() {
    if (m_allLines.size() <= kMaxLogLines) {
        return;
    }
    m_allLines.erase(m_allLines.begin(),
                     m_allLines.begin() + static_cast<ptrdiff_t>(m_allLines.size() - kMaxLogLines));
}
