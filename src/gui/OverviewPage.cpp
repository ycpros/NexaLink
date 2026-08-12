/**
 * @file OverviewPage.cpp
 * @brief 总览页实现：布局搭建 + 快照/事件/消息行三轨数据刷新。
 *
 * @project NexaLink Server
 */

#include "OverviewPage.h"

#include <QDateTime>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTableView>
#include <QThread>
#include <QVBoxLayout>

#include "config/ConfigPaths.h"  // configFilePath（配置路径平台无关拼接）
#include "config/ServerConfig.h"  // loadServerConfig（实例卡静态字段读取）
#include "protocol/MessageRegistry.h"  // lookupMessageName（消息名映射）

#include "ClientsTableModel.h"
#include "EngineBridge.h"
#include "Format.h"
#include "StatCard.h"
#include "TrafficChart.h"

// 系统事件区事件类型 → 中文描述（展示词汇与 CONTEXT.md 会话事件语义一致）
static const char* eventTypeText(nexalink::SessionEventType type) {
    switch (type) {
    case nexalink::SessionEventType::Connected: return "连接建立";
    case nexalink::SessionEventType::Disconnected: return "断开";
    case nexalink::SessionEventType::HeartbeatTimeout: return "心跳超时断开";
    }
    return "未知事件";
}

OverviewPage::OverviewPage(const QString& configDir, QWidget* parent)
    : QWidget(parent), m_configDir(configDir) {
    // 页面布局（自上而下）：统计卡一行 → 实例卡/流量图一行 → 最近客户端/消息终端一行 →
    // 系统事件区；页面垂直空间按内容比例分配（实例卡行 1 / 下部行 2 / 事件区 1）
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);

    // 步骤 0：统计卡部件（后续布局行引用）
    setupStatCards();

    // 步骤 1：四张统计卡一行（等宽均分）
    auto* statRow = new QHBoxLayout;
    statRow->setSpacing(8);
    statRow->addWidget(m_onlineCard, 1);
    statRow->addWidget(m_connectionsCard, 1);
    statRow->addWidget(m_rxRateCard, 1);
    statRow->addWidget(m_txRateCard, 1);
    rootLayout->addLayout(statRow);

    // 步骤 2：实例卡 / 流量图一行（实例卡固定宽度，流量图拉伸占余）
    auto* midRow = new QHBoxLayout;
    midRow->setSpacing(8);
    auto* instanceGroup = buildInstanceCard();
    midRow->addWidget(instanceGroup, 0);
    auto* trafficGroup = buildTrafficCard();
    midRow->addWidget(trafficGroup, 1);
    rootLayout->addLayout(midRow, 1);

    // 步骤 3：最近客户端表 / 实时消息终端一行（表 3/5，终端 2/5）
    auto* lowerRow = new QHBoxLayout;
    lowerRow->setSpacing(8);
    lowerRow->addWidget(buildClientsCard(), 3);
    lowerRow->addWidget(buildMessageTerminal(), 2);
    rootLayout->addLayout(lowerRow, 2);

    // 步骤 4：系统事件区（底部全宽，垂直拉伸 1）
    rootLayout->addWidget(buildEventArea(), 1);
}

// 统计卡构建：四张卡片（在线客户端/连接数/接收速率/发送速率；数值与副文本由快照驱动）
void OverviewPage::setupStatCards() {
    m_onlineCard = new StatCard(QStringLiteral("在线客户端"), this);
    m_connectionsCard = new StatCard(QStringLiteral("当前连接数"), this);
    m_rxRateCard = new StatCard(QStringLiteral("接收速率"), this);
    m_txRateCard = new StatCard(QStringLiteral("发送速率"), this);
}

// 服务器实例卡：两列网格（左标签右值）——静态字段（配置驱动，启动成功填充）4 行 +
// 动态字段（快照驱动，每秒刷新）5 行
QGroupBox* OverviewPage::buildInstanceCard() {
    auto* group = new QGroupBox(QStringLiteral("服务器实例"), this);
    auto* layout = new QGridLayout(group);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setVerticalSpacing(6);
    layout->setHorizontalSpacing(20);

    // 字段行构建辅助（row: 网格行；name: 字段名；value: 值标签输出；静态与动态共用布局）
    const auto addField = [&](int row, const QString& name, QLabel*& value) {
        auto* nameLabel = new QLabel(name, group);
        nameLabel->setStyleSheet(QStringLiteral("color: #8a94a3;"));  // 弱化标签色（暗色主题下）
        value = new QLabel(QStringLiteral("—"), group);
        layout->addWidget(nameLabel, row, 0, Qt::AlignLeft);
        layout->addWidget(value, row, 1, Qt::AlignRight);
    };
    // 静态字段：监听地址/端口/协议/工作线程（server.json，启动成功时读取）
    addField(0, QStringLiteral("监听地址"), m_listenAddrValue);
    addField(1, QStringLiteral("端口"), m_portsValue);
    addField(2, QStringLiteral("协议"), m_protocolValue);
    addField(3, QStringLiteral("工作线程"), m_threadsValue);
    // 动态字段：运行时长/平均与最大延迟/解析失败率/消息吞吐（快照驱动，spec 用户故事 3）
    addField(4, QStringLiteral("运行时长"), m_uptimeValue);
    addField(5, QStringLiteral("平均延迟"), m_latencyAvgValue);
    addField(6, QStringLiteral("最大延迟"), m_latencyMaxValue);
    addField(7, QStringLiteral("解析失败率"), m_failRateValue);
    addField(8, QStringLiteral("消息吞吐"), m_throughputValue);
    return group;
}

// 实时流量图分组：自绘 QPainter 折线图（环形缓冲 + 合并刷新，最近 60 秒 RX/TX）
QGroupBox* OverviewPage::buildTrafficCard() {
    auto* group = new QGroupBox(QStringLiteral("实时流量"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(8, 8, 8, 8);
    m_trafficChart = new TrafficChart(group);
    layout->addWidget(m_trafficChart);
    return group;
}

// 最近客户端表：QTableView + QAbstractTableModel（research 3：自定义模型惰性取数，
// 批量通知；数据源 = 快照 sessionStats + 会话事件差量增删）
QGroupBox* OverviewPage::buildClientsCard() {
    auto* group = new QGroupBox(QStringLiteral("最近客户端"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(8, 8, 8, 8);
    m_clientsModel = new ClientsTableModel(group);
    auto* view = new QTableView(group);
    view->setModel(m_clientsModel);
    view->horizontalHeader()->setStretchLastSection(true);
    view->verticalHeader()->setVisible(false);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setAlternatingRowColors(true);  // 暗色主题交替行底色（palette AlternateBase）
    layout->addWidget(view);
    return group;
}

// 实时消息终端：标题行（限速说明 + 「已丢弃 N 条」警示）+ QPlainTextEdit（行数上限）
QGroupBox* OverviewPage::buildMessageTerminal() {
    auto* group = new QGroupBox(QStringLiteral("实时消息"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(8, 8, 8, 8);

    // 标题行：左侧限速说明（spec：消息行限速默认 100 条/s，阈值 server.json 可配——
    // 提示文本在启动成功时按配置值更新，loadInstanceInfo），
    // 右侧「已丢弃 N 条」警示（限速丢弃累计，N=0 隐藏——正常运行不占位）
    auto* hintRow = new QHBoxLayout;
    m_messageHintLabel = new QLabel(QStringLiteral("限速展示（100 条/s，可配）"), group);
    m_messageHintLabel->setStyleSheet(QStringLiteral("color: #5a6472; font-size: 11px;"));
    hintRow->addWidget(m_messageHintLabel);
    hintRow->addStretch(1);
    m_droppedLabel = new QLabel(group);
    m_droppedLabel->setStyleSheet(QStringLiteral("color: #ff6577; font-size: 11px;"));
    m_droppedLabel->setVisible(false);
    hintRow->addWidget(m_droppedLabel);
    layout->addLayout(hintRow);

    m_messageTerminal = new QPlainTextEdit(group);
    m_messageTerminal->setReadOnly(true);
    // 行数上限：超限自动删旧行（research 3.3：setMaximumBlockCount + appendPlainText
    // 组合为高效日志查看器；防内存无限增长）
    m_messageTerminal->setMaximumBlockCount(1000);
    m_messageTerminal->setPlaceholderText(QStringLiteral("路由消息行将显示在此"));
    layout->addWidget(m_messageTerminal);
    return group;
}

// 系统事件区：会话事件终端（连接/断开/心跳超时即推展示；行数上限防增长）
QGroupBox* OverviewPage::buildEventArea() {
    auto* group = new QGroupBox(QStringLiteral("系统事件"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(8, 8, 8, 8);
    m_eventTerminal = new QPlainTextEdit(group);
    m_eventTerminal->setReadOnly(true);
    m_eventTerminal->setMaximumBlockCount(500);
    m_eventTerminal->setPlaceholderText(QStringLiteral("会话事件（连接/断开/心跳超时）将显示在此"));
    layout->addWidget(m_eventTerminal);
    return group;
}

// 统计快照刷新（1s）：统计卡/实例卡动态字段/流量图/客户端表/丢弃提示
void OverviewPage::onStatsSnapshot(const nexalink::StatsSnapshot& snap) {
    // 步骤 1：统计卡——在线客户端/连接数（TCP/UDP 分列副文本）/收发速率（累计副文本）
    m_onlineCard->setValue(QString::number(static_cast<qlonglong>(snap.onlineClients)),
                           QStringLiteral("已注册在线"));
    m_connectionsCard->setValue(QString::number(static_cast<qlonglong>(snap.connections)),
                                QStringLiteral("TCP %1 / UDP %2")
                                    .arg(static_cast<qlonglong>(snap.tcpConnections))
                                    .arg(static_cast<qlonglong>(snap.udpConnections)));
    // 累计收发 = 全会话累计求和（口径与引擎一致：字节为完整线上帧）
    uint64_t rxTotal = 0;
    uint64_t txTotal = 0;
    uint64_t rxMsgsTotal = 0;
    sessionTotals(snap, rxTotal, txTotal, rxMsgsTotal);
    m_rxRateCard->setValue(nexalink_gui::formatBytesPerSec(snap.rxBytesPerSec),
                           QStringLiteral("累计接收 %1").arg(nexalink_gui::formatBytes(rxTotal)));
    m_txRateCard->setValue(nexalink_gui::formatBytesPerSec(snap.txBytesPerSec),
                           QStringLiteral("累计发送 %1").arg(nexalink_gui::formatBytes(txTotal)));

    // 步骤 2：实例卡动态字段（口径与引擎快照字段一致：延迟微秒/吞吐路由前计数含丢弃）
    const uint64_t uptimeSec = m_uptime.isValid() ? static_cast<uint64_t>(m_uptime.elapsed() / 1000) : 0;
    m_uptimeValue->setText(nexalink_gui::formatDuration(uptimeSec));
    m_latencyAvgValue->setText(nexalink_gui::formatLatencyUs(snap.latencyAvgUs));
    m_latencyMaxValue->setText(nexalink_gui::formatLatencyUs(snap.latencyMaxUs));
    m_failRateValue->setText(nexalink_gui::formatRatePercent(currentParseFailRate(snap)));
    m_throughputValue->setText(nexalink_gui::formatMessagesPerSec(snap.throughputPerSec));

    // 步骤 3：流量图追加采样（全局收发字节速率；环形缓冲 60 点 = 最近 60 秒）
    m_trafficChart->appendSample(static_cast<double>(snap.rxBytesPerSec),
                                 static_cast<double>(snap.txBytesPerSec));

    // 步骤 4：最近客户端表全量同步（快照行 = 当前全部在线会话，断开即弃）
    m_clientsModel->applySnapshot(snap);

    // 步骤 5：「已丢弃 N 条」提示（消息行限速丢弃累计；spec：推送超限有损展示）
    if (snap.messageLinesDropped > 0) {
        m_droppedLabel->setText(QStringLiteral("已丢弃 %1 条")
                                    .arg(static_cast<qlonglong>(snap.messageLinesDropped)));
        m_droppedLabel->setVisible(true);
    }

    // 步骤 6：失败率窗口状态推进（相邻快照差值计算，首帧无窗口——m_hasPrevSnapshot 置位；
    // rxMsgsTotal 与步骤 1 同源（sessionTotals），当前快照的全局成功帧累计）
    m_prevParseFailures = snap.parseFailures;
    m_prevRxMsgs = rxMsgsTotal;
    m_hasPrevSnapshot = true;
}

// 会话事件（即推）：客户端表差量增删 + 系统事件区追加
void OverviewPage::onSessionEvent(const nexalink::SessionEvent& ev) {
    const QString ip = QString::fromStdString(ev.peerIp);
    // 客户端表差量：连接插入占位行（注册前 ID 为空，下一快照按对端键填充）；
    // 断开/心跳超时立即移除（ticket 17 验收：最近客户端表随会话事件增删）
    if (ev.type == nexalink::SessionEventType::Connected) {
        m_clientsModel->onSessionConnected(ip, ev.peerPort);
    } else {
        m_clientsModel->onSessionDisconnected(ip, ev.peerPort);
    }
    // 系统事件区：时间戳 + 事件类型 + 对端 + 客户端 ID（已注册）+ 断开原因
    QString line = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")) +
                   QStringLiteral("  ") + QString::fromUtf8(eventTypeText(ev.type)) +
                   QStringLiteral("  ") + ip + QStringLiteral(":") +
                   QString::number(ev.peerPort);
    if (!ev.clientId.empty()) {
        line += QStringLiteral("  [") + QString::fromStdString(ev.clientId) + QStringLiteral("]");
    }
    if (!ev.reason.empty()) {
        line += QStringLiteral("  — ") + QString::fromStdString(ev.reason);
    }
    m_eventTerminal->appendPlainText(line);
}

// 消息行（限速放行）：终端追加（时间戳 + 消息 ID 与名称 + 来源客户端 + 结果描述）
void OverviewPage::onMessageLine(const nexalink::MessageLineEvent& line) {
    m_messageTerminal->appendPlainText(
        QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")) +
        QStringLiteral("  ") + formatMessageName(line.msgId) + QStringLiteral("  ") +
        QString::fromStdString(line.sourceClientId) + QStringLiteral("  ") +
        QString::fromStdString(line.detail));
}

// 服务器启动成功：运行时长起算 + 实例卡静态字段读取 + 数据窗口重置（重启生效）
void OverviewPage::onServerStarted() {
    m_uptime.start();  // 运行时长自启动成功起算（引擎快照无启动时刻导出，GUI 侧计时）
    m_uptimeValue->setText(QStringLiteral("00:00:00"));
    loadInstanceInfo(m_configDir);
    resetDataWindows();
}

// 服务器停止：动态字段清零 + 数据窗口清空（「全部停摆」——数据流停止；
// 消息终端与系统事件区历史保留，与日志页保留历史的语义一致）
void OverviewPage::onServerStopped() {
    m_uptime.invalidate();
    m_uptimeValue->setText(QStringLiteral("00:00:00"));
    m_latencyAvgValue->setText(QStringLiteral("—"));
    m_latencyMaxValue->setText(QStringLiteral("—"));
    m_failRateValue->setText(QStringLiteral("—"));
    m_throughputValue->setText(QStringLiteral("—"));
    m_onlineCard->setValue(QStringLiteral("0"), QString());
    m_connectionsCard->setValue(QStringLiteral("0"), QString());
    m_rxRateCard->setValue(QStringLiteral("0 B/s"), QString());
    m_txRateCard->setValue(QStringLiteral("0 B/s"), QString());
    resetDataWindows();
}

// 数据窗口重置（启动成功/停止共用）：失败率窗口/流量图/客户端表/丢弃提示
// 不跨越停机时长（spec：统计生命周期仅在线会话）
void OverviewPage::resetDataWindows() {
    m_prevParseFailures = 0;
    m_prevRxMsgs = 0;
    m_hasPrevSnapshot = false;
    m_trafficChart->reset();
    m_clientsModel->clearRows();
    m_droppedLabel->setVisible(false);
    m_droppedLabel->clear();
}

// 实例卡静态字段：启动成功后从 server.json 读取（监听地址/端口/协议/线程数；
// 引擎启动成功即已校验同文件，读取失败路径为防御性处理）
void OverviewPage::loadInstanceInfo(const QString& configDir) {
    nexalink::ServerConfig cfg;
    if (nexalink::loadServerConfig(nexalink::configFilePath(configDir.toStdString(), "server.json"),
                                   cfg)) {
        return;  // 读取失败：保留「—」（防御；引擎启动成功时文件必可读）
    }
    m_listenAddrValue->setText(QString::fromStdString(cfg.listenAddr));
    m_portsValue->setText(QStringLiteral("TCP %1 / UDP %2").arg(cfg.tcpPort).arg(cfg.udpPort));
    // 协议：引擎恒双协议监听（spec：TCP/UDP 双协议监听，server.json 无协议开关字段）
    m_protocolValue->setText(QStringLiteral("TCP + UDP"));
    // 工作线程：0 = 自动（CPU 核数，EventPollerPool 默认池大小）；显示实际核数便于评估
    if (cfg.workerThreads == 0) {
        m_threadsValue->setText(QStringLiteral("自动（%1 核）").arg(QThread::idealThreadCount()));
    } else {
        m_threadsValue->setText(QString::number(cfg.workerThreads));
    }
    // 消息终端限速提示同步配置阈值（默认 100 条/s，可配——提示失真会误导运维，
    // code review spec 轴发现：硬编码提示与可配阈值漂移）
    m_messageHintLabel->setText(
        QStringLiteral("限速展示（%1 条/s，可配）").arg(cfg.messageLineRateLimit));
}

// 快照行求和聚合：全局累计 = 全会话行求和（onStatsSnapshot 与 currentParseFailRate 共用，
// 求和口径单一来源；字节为完整线上帧，消息数为解析成功帧数——引擎快照行字段口径）
void OverviewPage::sessionTotals(const nexalink::StatsSnapshot& snap, uint64_t& rxBytes,
                                 uint64_t& txBytes, uint64_t& rxMsgs) {
    rxBytes = 0;
    txBytes = 0;
    rxMsgs = 0;
    for (const auto& row : snap.sessionStats) {
        rxBytes += row.rxBytes;
        txBytes += row.txBytes;
        rxMsgs += row.rxMsgs;
    }
}

// 解析失败率（ticket 03 口径：帧解析失败数 / 总帧数（1s 窗口）；
// 总帧数 = 成功帧（全局 rxMsgs 差值）+ 失败帧（parseFailures 差值）；
// 无窗口（首帧）或无流量（分母 0）返回 0）
double OverviewPage::currentParseFailRate(const nexalink::StatsSnapshot& snap) const {
    if (!m_hasPrevSnapshot) {
        return 0.0;
    }
    // 窗口内失败帧数（快照累计差值；防计数器重置后负值）
    const uint64_t failDelta = snap.parseFailures >= m_prevParseFailures
                                   ? snap.parseFailures - m_prevParseFailures
                                   : 0;
    // 窗口内成功帧数（全局 rxMsgs 差值；sessionTotals 求和与 onStatsSnapshot 同源）
    uint64_t rxMsgs = 0;
    uint64_t rxBytesUnused = 0;
    uint64_t txBytesUnused = 0;
    sessionTotals(snap, rxBytesUnused, txBytesUnused, rxMsgs);
    const uint64_t okDelta = rxMsgs >= m_prevRxMsgs ? rxMsgs - m_prevRxMsgs : 0;
    const uint64_t total = failDelta + okDelta;
    if (total == 0) {
        return 0.0;  // 窗口内无帧（无流量）：失败率计 0，避免除零
    }
    return static_cast<double>(failDelta) / static_cast<double>(total);
}

// 消息名展示：内置名称映射（控制 + 业务示例，MessageRegistry 单一来源）；
// 未知 ID（用户自定义区等）显示 "0xXXXX" 原始形式（spec：监控显示）
QString OverviewPage::formatMessageName(uint16_t msgId) {
    const auto name = nexalink::lookupMessageName(msgId);
    if (name) {
        return QStringLiteral("0x%1 %2")
            .arg(msgId, 4, 16, QLatin1Char('0'))
            .arg(QString::fromUtf8(name->data(), static_cast<int>(name->size())));
    }
    return QStringLiteral("0x%1").arg(msgId, 4, 16, QLatin1Char('0'));
}
