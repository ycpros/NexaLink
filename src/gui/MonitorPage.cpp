/**
 * @file MonitorPage.cpp
 * @brief 消息监控页实现：hex 流式终端 + 过滤（消息 ID/客户端 ID 子串 + 方向下拉）+ 暂停滚动/
 * 清空/「已丢弃 N 条」提示。
 *
 * @project NexaLink Server
 */

#include "MonitorPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>  // QPlainTextEdit（rebuildDocument 滚底访问内嵌终端）
#include <QPushButton>
#include <QScrollBar>  // QScrollBar（重建滚底）
#include <QVBoxLayout>

#include "Format.h"
#include "MessageTerminal.h"

MonitorPage::MonitorPage(QWidget* parent) : QWidget(parent) {
    // 页面布局：工具行（过滤/暂停/清空/丢弃提示）+ 彩色标签终端（垂直拉伸占余）
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    setupToolBar();
    m_terminal = new MessageTerminal(this);
    m_terminal->setMaximumBlockCount(static_cast<int>(kMaxMonitorLines));
    rootLayout->addWidget(m_terminal, 1);
}

// 工具行：消息 ID 过滤 + 客户端 ID 过滤 + 方向下拉 + 暂停滚动 + 清空 + 「已丢弃 N 条」提示
void MonitorPage::setupToolBar() {
    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);

    // 消息 ID 子串过滤（十六进制形式 "0x1001" 匹配，大小写不敏感——输入 "1001"/"0x1001" 均可；
    // accessibleName：Qt 控件默认无 UIA 名称，无障碍工具/自动化依赖此名区分控件）
    m_msgIdFilter = new QLineEdit(this);
    m_msgIdFilter->setPlaceholderText(QStringLiteral("过滤消息 ID（如 1001）"));
    m_msgIdFilter->setAccessibleName(QStringLiteral("消息 ID 过滤"));
    m_msgIdFilter->setClearButtonEnabled(true);
    toolbar->addWidget(m_msgIdFilter, 1);
    // 过滤词变化 → 重建终端：过滤条件作用于全部历史行（QPlainTextEdit 无逐行隐藏 API）
    connect(m_msgIdFilter, &QLineEdit::textChanged, this, [this](const QString&) {
        rebuildDocument();
    });

    // 客户端 ID 子串过滤（大小写不敏感；SYS 行来源为会话注册身份）
    m_clientFilter = new QLineEdit(this);
    m_clientFilter->setPlaceholderText(QStringLiteral("过滤客户端 ID"));
    m_clientFilter->setAccessibleName(QStringLiteral("客户端 ID 过滤"));
    m_clientFilter->setClearButtonEnabled(true);
    toolbar->addWidget(m_clientFilter, 1);
    // 客户端 ID 过滤框 → 页面: 过滤词变化即按新条件重建终端（作用于全部历史行）
    connect(m_clientFilter, &QLineEdit::textChanged, this, [this](const QString&) {
        rebuildDocument();
    });

    // 方向下拉（全部/RX/TX/SYS；TX 预留——当前无生产者，选项保持完整——
    // 界面无 TX 数据时诚实显示空，后续切片接线即生效）
    m_directionFilter = new QComboBox(this);
    m_directionFilter->setAccessibleName(QStringLiteral("方向过滤"));
    m_directionFilter->addItem(QStringLiteral("方向：全部"), 0);
    m_directionFilter->addItem(QStringLiteral("方向：RX"), 1);
    m_directionFilter->addItem(QStringLiteral("方向：TX"), 2);
    m_directionFilter->addItem(QStringLiteral("方向：SYS"), 3);
    toolbar->addWidget(m_directionFilter);
    // 方向下拉 → 重建终端（数据项 = 枚举序 +1，见 passesFilter）
    connect(m_directionFilter, &QComboBox::currentIndexChanged, this, [this](int) {
        rebuildDocument();
    });

    // 暂停滚动（勾选后追加不自动滚底——滚动位置保持，消息继续追加）
    m_pauseCheck = new QCheckBox(QStringLiteral("暂停滚动"), this);
    toolbar->addWidget(m_pauseCheck);
    // 暂停滚动勾选 → 组件标记：追加路径按标记决定是否滚底
    connect(m_pauseCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_terminal->setPauseScroll(checked);
    });

    // 清空（历史 + 终端；已丢弃提示保留——引擎累计状态，随快照继续更新）
    m_clearButton = new QPushButton(QStringLiteral("清空"), this);
    toolbar->addWidget(m_clearButton);
    // 清空按钮 → 页面: 历史行与终端全清（新消息继续追加，从清空后重新积累）
    connect(m_clearButton, &QPushButton::clicked, this, [this]() {
        m_allLines.clear();
        m_terminal->clear();
    });

    // 「已丢弃 N 条」提示（限速丢弃累计；快照驱动，N=0 隐藏——正常运行不占位）
    m_droppedLabel = new QLabel(this);
    m_droppedLabel->setStyleSheet(QStringLiteral("color: #ff6577; font-size: 11px;"));
    m_droppedLabel->setVisible(false);
    toolbar->addWidget(m_droppedLabel);

    static_cast<QVBoxLayout*>(layout())->addLayout(toolbar);
}

// 消息行（限速放行）：入历史（过滤重建数据源）→ 按当前过滤条件判定是否入终端。
// 时间戳用事件自带服务器毫秒时钟（引擎权威时刻），正文用共用格式化（Msg 名/Seq/Len/hex/detail）
void MonitorPage::onMessageLine(const nexalink::MessageLineEvent& line) {
    MonitorLine ml;
    ml.direction = line.direction;
    ml.msgId = line.msgId;
    ml.sourceClientId = QString::fromStdString(line.sourceClientId);
    ml.body = nexalink_gui::formatMessageLineBody(line);
    ml.timestampMs = line.timestampMs;
    m_allLines.push_back(std::move(ml));
    trimToLimit();
    if (passesFilter(m_allLines.back())) {
        appendToTerminal(m_allLines.back());
    }
}

// 统计快照（1s 一次）：「已丢弃 N 条」提示随快照更新（限速丢弃累计——
// 有损展示如实提示，spec：消息行推送超限时界面显示「已丢弃 N 条」）
void MonitorPage::onStatsSnapshot(const nexalink::StatsSnapshot& snap) {
    if (snap.messageLinesDropped > 0) {
        m_droppedLabel->setText(QStringLiteral("已丢弃 %1 条")
                                    .arg(static_cast<qlonglong>(snap.messageLinesDropped)));
        m_droppedLabel->setVisible(true);
    }
}

// 服务器已停止：丢弃提示隐藏（无新快照更新；历史行保留——与日志页保留历史语义一致）
void MonitorPage::onServerStopped() {
    m_droppedLabel->setVisible(false);
    m_droppedLabel->clear();
}

// 过滤判定（追加与历史重建共用；方向精确匹配 + 消息 ID/客户端 ID 大小写不敏感子串）。
// 消息 ID 匹配十六进制展示形式 "0x1001"（不匹配载荷 hex——输入与消息 ID 域对齐，
// 避免载荷字节误命中）；客户端 ID 匹配 sourceClientId（SYS 行来源为注册身份，未注册为空）
bool MonitorPage::passesFilter(const MonitorLine& line) const {
    // 步骤 1：方向过滤（下拉 index 0 = 全部恒放行；1–3 = 枚举序 +1，精确匹配）
    const int dirIndex = m_directionFilter->currentIndex();
    if (dirIndex != 0 && static_cast<int>(line.direction) != dirIndex - 1) {
        return false;
    }
    // 步骤 2：消息 ID 子串（十六进制形式，大小写不敏感）
    const QString msgIdText = m_msgIdFilter->text().trimmed();
    if (!msgIdText.isEmpty()) {
        const QString hexText = QStringLiteral("0x%1").arg(line.msgId, 4, 16, QLatin1Char('0'));
        if (!hexText.contains(msgIdText, Qt::CaseInsensitive)) {
            return false;
        }
    }
    // 步骤 3：客户端 ID 子串（大小写不敏感；无来源（未注册 SYS 行）时仅空过滤词放行）
    const QString clientText = m_clientFilter->text().trimmed();
    if (!clientText.isEmpty() &&
        !line.sourceClientId.contains(clientText, Qt::CaseInsensitive)) {
        return false;
    }
    return true;
}

// 重建终端文本：清空 → 按当前过滤条件逐行判定追加（作用于全部历史行——过滤条件变化
// 即生效，与 LogsPage 级别重建同哲学；5000 行上限下重建成本可接受）。
// 重建即滚底（用户主动切换过滤，最新行可见；与 LogsPage::rebuildDocument 一致——
// 暂停滚动是追加行为，重建不受暂停标记影响）
void MonitorPage::rebuildDocument() {
    m_terminal->clear();
    for (const auto& line : m_allLines) {
        if (passesFilter(line)) {
            appendToTerminal(line);
        }
    }
    m_terminal->textEdit()->verticalScrollBar()->setValue(
        m_terminal->textEdit()->verticalScrollBar()->maximum());
}

// 历史行裁剪：超出上限删最旧（终端 setMaximumBlockCount 同步裁剪显示；两处上限一致）
void MonitorPage::trimToLimit() {
    if (m_allLines.size() <= kMaxMonitorLines) {
        return;
    }
    m_allLines.erase(m_allLines.begin(),
                     m_allLines.begin() +
                         static_cast<ptrdiff_t>(m_allLines.size() - kMaxMonitorLines));
}

// 终端追加一行：时间戳（事件自带服务器时钟）→ 彩色标签组件渲染（方向着色）
void MonitorPage::appendToTerminal(const MonitorLine& line) {
    m_terminal->appendLine(line.direction, nexalink_gui::formatMessageTime(line.timestampMs),
                           line.body);
}
