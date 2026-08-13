/**
 * @file MonitorPage.cpp
 * @brief 消息监控页实现：hex 流式终端 + 过滤（消息 ID/客户端 ID 子串 + 方向下拉）+ 暂停滚动/
 * 清空/导出（CSV + hex 原文文件）/「已丢弃 N 条」提示。
 *
 * @project NexaLink Server
 */

#include "MonitorPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>  // QDateTime（CSV 时间列：毫秒时间戳 → 本地时间）
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>  // QPlainTextEdit（rebuildDocument 滚底访问内嵌终端）
#include <QPushButton>
#include <QScrollBar>  // QScrollBar（重建滚底）
#include <QTextStream>  // QTextStream（CSV/hex 文件写；UTF-8 + BOM 显式声明）
#include <QVBoxLayout>

#include "EngineBridge.h"
#include "Format.h"
#include "MessageTerminal.h"

MonitorPage::MonitorPage(EngineBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge) {
    // 页面布局：工具行（过滤/暂停/清空/导出/丢弃提示）+ 彩色标签终端（垂直拉伸占余）
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);
    setupToolBar();
    m_terminal = new MessageTerminal(this);
    m_terminal->setMaximumBlockCount(static_cast<int>(kMaxMonitorLines));
    rootLayout->addWidget(m_terminal, 1);
}

// 工具行：消息 ID 过滤 + 客户端 ID 过滤 + 方向下拉 + 暂停滚动 + 清空 + 导出 + 「已丢弃 N 条」提示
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

    // 导出按钮（ticket 22：单按钮导出，范围 = 页面当前过滤后的缓冲——实时流只到监控，
    // 完整报文进记录缓冲，导出即诊断出口；流程见 onExportClicked）
    m_exportButton = new QPushButton(QStringLiteral("导出"), this);
    m_exportButton->setAccessibleName(QStringLiteral("导出"));
    toolbar->addWidget(m_exportButton);
    // 导出按钮 → 页面: 选路径 → 取过滤后缓冲快照 → 勾选 hex → 写 CSV/hex 文件
    connect(m_exportButton, &QPushButton::clicked, this, &MonitorPage::onExportClicked);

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
    // 步骤 2：消息 ID 子串（十六进制展示形式，大小写不敏感）
    const QString msgIdText = m_msgIdFilter->text().trimmed();
    if (!msgIdText.isEmpty()) {
        const QString hexText = nexalink_gui::formatMsgIdHex(line.msgId);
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

// ---- 导出（ticket 22：单按钮导出，范围 = 页面当前过滤后的缓冲）----

// 导出流程（spec 用户故事 35 导出 CSV/hex；ticket 03 导出格式定案：
// CSV 元数据行（时间/方向/会话/消息名/长度）+ 可选完整报文 hex 原文文件）：
// 步骤 1：QFileDialog 选 CSV 保存路径（取消即中止）；
// 步骤 2：经引擎导出 API 取缓冲快照（方向精确匹配交给引擎；消息 ID/客户端 ID 子串页内二次过滤，
//   子串是展示层语义——引擎 API 精确匹配，界面所见即所得由本页过滤保证）；
// 步骤 3：空快照分支——记录未开启（server.json 开关）提示「报文记录未开启」（spec：未开启时
//   导出为空并提示）；开启但无匹配提示「无匹配记录」；
// 步骤 4：勾选框「含完整报文 hex」（缺省勾选）→ 写 CSV 元数据 + 可选 hex 原文文件；
// 步骤 5：状态栏反馈（导出条数 + 路径；命令反馈不静默吞错）
void MonitorPage::onExportClicked() {
    // 步骤 1：CSV 保存路径（缺省文件名带时间戳——导出文件可辨识；取消 = 中止导出）。
    // DontUseNativeDialog（Qt 对话框替代 Windows XAML 对话框）：UIA 自动化验收需驱动保存
    // 流程——Win11 XAML 保存对话框在本机五路输入（Invoke/ENTER/SPACE/真实鼠标/SendMessage）
    // 全灭不可驱动（ticket 22 验收补测调试），Qt 对话框为标准控件全可控；暗色主题下
    // 视觉与整体一致（Fusion palette 统一）
    const QString csvPath = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出报文记录 CSV"), QString(),
        QStringLiteral("CSV 文件 (*.csv)"), nullptr, QFileDialog::DontUseNativeDialog);
    if (csvPath.isEmpty()) {
        return;  // 用户取消：不提示（对话框取消是正常操作路径）
    }
    // 步骤 2：取过滤后缓冲快照（回调同步执行——引擎 API 语义，锁内拷贝后回调调用线程）。
    // 方向过滤交引擎精确匹配（下拉「全部」= 不过滤；SYS 恒无记录——诚实空）；
    // 消息 ID/客户端 ID 子串在步骤 2.5 页内过滤
    nexalink::RecordFilter filter;
    const int dirIndex = m_directionFilter->currentIndex();
    if (dirIndex != 0) {
        filter.direction = static_cast<nexalink::MessageDirection>(dirIndex - 1);
    }
    std::vector<nexalink::RecordedMessage> rows;
    m_bridge->exportRecordings(filter, [&rows](const std::vector<nexalink::RecordedMessage>& snap) {
        rows = snap;
    });
    // 步骤 2.5：页内二次过滤（消息 ID/客户端 ID 子串，与 passesFilter 同语义）
    std::vector<nexalink::RecordedMessage> filtered;
    filtered.reserve(rows.size());
    for (const auto& entry : rows) {
        if (matchesPageFilters(entry)) {
            filtered.push_back(entry);
        }
    }
    // 步骤 3：空快照分支——未开启记录 vs 无匹配记录（区分提示，spec：未开启时导出为空并提示）
    if (filtered.empty()) {
        if (!isRecordingEnabled()) {
            QMessageBox::information(this, QStringLiteral("导出"),
                                     QStringLiteral("报文记录未开启"));
        } else {
            QMessageBox::information(this, QStringLiteral("导出"),
                                     QStringLiteral("缓冲中无匹配的记录"));
        }
        return;
    }
    // 步骤 4：勾选框「含完整报文 hex」（CSV 恒导出；取消对话框 = 中止导出）
    const std::optional<bool> withHex = requestHexExport();
    if (!withHex.has_value()) {
        return;  // 用户取消对话框：不写任何文件
    }
    if (!writeExportFiles(csvPath, *withHex, filtered)) {
        return;  // 写文件失败：writeExportFiles 已弹错误框（不静默吞错）
    }
    // 步骤 5：状态栏反馈（导出条数 + CSV 路径；hex 文件路径状态栏附注）
    emit statusMessage(QStringLiteral("已导出 %1 条报文记录到 %2")
                           .arg(static_cast<int>(filtered.size()))
                           .arg(QFileInfo(csvPath).fileName()));
}

// 记录开关状态：引擎侧查询（单一数据源——避免重读磁盘 server.json 与引擎实际状态分叉；
// 引擎未启动返回 false：缓冲恒空，提示未开启比「无匹配」更诚实）
bool MonitorPage::isRecordingEnabled() const {
    return m_bridge->isRecordingEnabled();
}

// 页内二次过滤：消息 ID 子串（十六进制展示形式，大小写不敏感——与 passesFilter 步骤 2 同语义）
// + 客户端 ID 子串（大小写不敏感——与 passesFilter 步骤 3 同语义；记录条目无来源空串场景，
// RX/TX 均为注册会话身份）；方向已由引擎导出 API 精确匹配，此处不再判定
bool MonitorPage::matchesPageFilters(const nexalink::RecordedMessage& entry) const {
    const QString msgIdText = m_msgIdFilter->text().trimmed();
    if (!msgIdText.isEmpty()) {
        const QString hexText = nexalink_gui::formatMsgIdHex(entry.msgId);
        if (!hexText.contains(msgIdText, Qt::CaseInsensitive)) {
            return false;
        }
    }
    const QString clientText = m_clientFilter->text().trimmed();
    if (!clientText.isEmpty() &&
        !QString::fromStdString(entry.clientId).contains(clientText, Qt::CaseInsensitive)) {
        return false;
    }
    return true;
}

// 询问是否附带 hex 原文文件：勾选框「含完整报文 hex」缺省勾选（ticket 22：CSV 元数据行一份 +
// 勾选框附 hex 原文文件一份）；取消对话框返回 nullopt（中止导出）
std::optional<bool> MonitorPage::requestHexExport() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("导出"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* hexCheck = new QCheckBox(QStringLiteral("含完整报文 hex"), &dialog);
    hexCheck->setChecked(true);  // 缺省勾选：完整报文 hex 是诊断主交付物
    layout->addWidget(hexCheck);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    // 对话框按钮 → 对话框: 确定接受 / 取消拒绝（标准对话框语义）
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;  // 取消：中止导出（对话框取消是正常操作路径，不提示）
    }
    return hexCheck->isChecked();
}

// 写导出文件：CSV 元数据行一份（时间/方向/会话/消息名/长度；UTF-8 BOM——Excel 中文
// 兼容约定）+ 可选 hex 原文文件一份（同名 _hex.txt，每行一条完整帧 hex，与 CSV 行序一一对应）。
// 失败（打开/写入错误）返回 false 并弹错误框（命令反馈不静默吞错）
bool MonitorPage::writeExportFiles(const QString& csvPath, bool withHex,
                                   const std::vector<nexalink::RecordedMessage>& rows) {
    // 步骤 1：写 CSV 元数据（表头 + 逐行：本地时间 / 方向 / 会话 / 消息名 / 载荷长度）
    QFile csvFile(csvPath);
    if (!csvFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("导出"),
                             QStringLiteral("无法写入 CSV 文件：%1").arg(csvPath));
        return false;
    }
    QTextStream csv(&csvFile);
    csv.setEncoding(QStringConverter::Utf8);
    csv << QChar(0xFEFF);  // UTF-8 BOM：Excel 打开中文 CSV 的兼容约定（Windows 默认 ANSI 解码）
    csv << QStringLiteral("时间,方向,会话,消息名,长度\n");
    for (const auto& entry : rows) {
        // 时间列：本地时区完整时间（yyyy-MM-dd HH:mm:ss.zzz——导出文件跨日可辨识，与实时
        // 终端 HH:mm:ss.zzz 展示分层）；方向列英文 RX/TX（机器可读）；消息名与监控页同源映射
        const QString timeText = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(entry.timestampMs))
                                     .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
        const QString directionText = entry.direction == nexalink::MessageDirection::Tx
                                          ? QStringLiteral("TX")
                                          : QStringLiteral("RX");
        csv << csvEscape(timeText) << QLatin1Char(',') << directionText << QLatin1Char(',')
            << csvEscape(QString::fromStdString(entry.clientId)) << QLatin1Char(',')
            << csvEscape(nexalink_gui::formatMessageName(entry.msgId)) << QLatin1Char(',')
            << entry.payloadLen << QLatin1Char('\n');
    }
    csv.flush();
    if (csvFile.error() != QFileDevice::NoError) {
        QMessageBox::warning(this, QStringLiteral("导出"),
                             QStringLiteral("写入 CSV 文件失败：%1").arg(csvPath));
        return false;
    }
    csvFile.close();
    // 步骤 2：写 hex 原文文件（同名 _hex.txt——与 CSV 行序一一对应；纯 ASCII 无需 BOM）
    if (withHex) {
        const QFileInfo info(csvPath);
        const QString hexPath = info.absolutePath() + QLatin1Char('/') + info.completeBaseName() +
                                QStringLiteral("_hex.txt");
        QFile hexFile(hexPath);
        if (!hexFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QMessageBox::warning(this, QStringLiteral("导出"),
                                 QStringLiteral("无法写入 hex 文件：%1").arg(hexPath));
            return false;
        }
        QTextStream hex(&hexFile);
        hex.setEncoding(QStringConverter::Utf8);
        for (const auto& entry : rows) {
            hex << QString::fromStdString(entry.fullFrameHex) << QLatin1Char('\n');
        }
        hex.flush();
        if (hexFile.error() != QFileDevice::NoError) {
            QMessageBox::warning(this, QStringLiteral("导出"),
                                 QStringLiteral("写入 hex 文件失败：%1").arg(hexPath));
            return false;
        }
    }
    return true;
}

// CSV 字段转义：字段含逗号/双引号/换行/回车时加引号并双写引号（RFC 4180；
// 字段值空间受控——时间/方向/会话 ID/消息名/长度均无逗号，防御性处理防未来扩展漂移）
QString MonitorPage::csvEscape(const QString& value) {
    if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) &&
        !value.contains(QLatin1Char('\n')) && !value.contains(QLatin1Char('\r'))) {
        return value;
    }
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}
