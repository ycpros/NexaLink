/**
 * @file ServerConfigPage.cpp
 * @brief 服务器配置页实现：两组表单卡片 + 工具条布局、磁盘加载、即时校验与保存写回流程。
 *
 * @project NexaLink Server
 */

#include "ServerConfigPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cstdint>  // uint32_t（最大包长解析缓存）
#include <string>

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：宽容提取（配置损坏时字段可读性）

#include "config/ConfigPaths.h"        // configFilePath（与引擎同源的路径拼接）
#include "config/JsonFileLoader.h"     // loadJsonFile（宽容提取读取——strict 校验失败后的兜底）
#include "config/ServerConfig.h"       // loadServerConfig / ServerConfig（磁盘加载，与启动同链）
#include "protocol/FrameCodec.h"       // kMinFrameSize（最大包长下限，与校验链同源）
#include "EngineBridge.h"

namespace {

// 未保存更改提示（编辑置位；橙色——与状态 pill 停止红同色系警示语义，RoutesPage 同款）
const char kDirtyHint[] = "● 未保存的更改";

// 保存成功提示（写回完成 → 重启生效，ADR 0004；绿色——与状态 pill 运行绿同色系确认语义）
const char kSavedHint[] = "已保存，重启后生效";

// 错误红（行内错误/横幅/字段红框共用——单一来源，视觉语义统一）
const char kErrorRed[] = "#ff6577";

// 错误横幅样式（加载失败/保存失败；红色警示——与行内错误红字同色）
const char kErrorBannerStyle[] =
    "QLabel { color: #ff6577; font-weight: 600; }";

// 工具条按钮样式（紧凑分隔：无边框 + 悬浮高亮——暗色主题下工具栏惯例，RoutesPage 同款）
const char kToolButtonStyle[] =
    "QPushButton { background: transparent; border: 1px solid #2d3642; border-radius: 4px;"
    "              padding: 4px 10px; color: #d6dee8; }"
    "QPushButton:hover { background: #1c242e; border-color: #3d4a58; }"
    "QPushButton:disabled { color: #55606d; border-color: #232b34; }";

// 工作线程说明（0 = 自动（CPU 核数）——ZLToolKit 池默认大小，灰字提示不占主行）
const char kWorkerHint[] = "0 = 自动（CPU 核数）";

// 最大包长输入上限（校验链 readInteger 范围上限 0xFFFFFFFF——超 QSpinBox 上限
// 2147483647，故用 QLineEdit + 行内校验；与 ServerConfig.cpp 校验链同源）
const uint32_t kMaxPacketUpper = 0xFFFFFFFFu;

// 宽容提取整数字段辅助：类型匹配 + 数值在字段合法范围内才取真实值，否则保持默认——
// get<T> 对越界值静默回绕（如 70000 → 4464），损坏字段必须显示默认值而非误导值
//（范围与 ServerConfig.cpp 校验链 readInteger 一致；表单可编辑，保存时校验链兜底）
template <typename T>
void lenientInteger(const nlohmann::json& j, const char* field, T& out, int64_t min, int64_t max) {
    if (j.contains(field) && j[field].is_number_integer()) {
        const int64_t v = j[field].get<int64_t>();
        if (v >= min && v <= max) {
            out = static_cast<T>(v);
        }
    }
}

}  // namespace

ServerConfigPage::ServerConfigPage(EngineBridge* bridge, QWidget* parent)
    : QWidget(parent), m_bridge(bridge) {
    // 页面布局：错误横幅（顶部）+ 两组表单卡片（左右分列）+ 底部工具条
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);
    rootLayout->setContentsMargins(8, 8, 8, 8);

    m_errorBanner = new QLabel(this);
    m_errorBanner->setStyleSheet(QString::fromLatin1(kErrorBannerStyle));
    m_errorBanner->setWordWrap(true);
    m_errorBanner->hide();  // 常态隐藏：加载/保存成功即清除
    rootLayout->addWidget(m_errorBanner);

    auto* cardsLayout = new QHBoxLayout;
    cardsLayout->setSpacing(8);
    cardsLayout->addWidget(buildNetworkCard(), 1);   // 网络设置（左）
    cardsLayout->addWidget(buildProtocolCard(), 1);  // 会话与协议（右）
    rootLayout->addLayout(cardsLayout, 1);
    rootLayout->addWidget(buildToolbar());

    // 初始加载：磁盘 server.json → 表单（严格校验失败走横幅 + 宽容填充——配置页是文件
    // 编辑界面，与运行状态无关，配置错误时仍可编辑修复）
    loadFromDisk();
    setDirty(false);  // 加载不是编辑（保存按钮初始禁用——没改无需保存）
}

// 左侧「网络设置」卡片：监听地址/TCP 端口/UDP 端口/最大连接数/工作线程
//（原型 settings 页网络设置组；字段与 server.json 一一对应——只展示真实字段，Q8 定案）
QWidget* ServerConfigPage::buildNetworkCard() {
    auto* card = new QGroupBox(QStringLiteral("网络设置"), this);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(8);
    auto* form = new QFormLayout;
    form->setSpacing(8);

    // 监听地址（listenAddr；IPv4/IPv6 字符串，透传 ZLToolKit bind；非空即时校验）
    m_listenAddrEdit = new QLineEdit(card);
    m_listenAddrEdit->setAccessibleName(QStringLiteral("监听地址输入"));
    m_listenAddrError = new QLabel(card);
    m_listenAddrError->setStyleSheet(QStringLiteral("color: %1;").arg(QLatin1String(kErrorRed)));
    // 错误标签不设 accessibleName：UIA Name 优先取 accessibleName，设了动态错误文本
    // 不可见（UIA 按错误文本定位——RoutesPage 同款，ticket 24 调试落库）
    m_listenAddrError->hide();
    form->addRow(QStringLiteral("监听地址"), m_listenAddrEdit);
    form->addRow(QString(), m_listenAddrError);

    // TCP/UDP 端口（QSpinBox 1–65535 与校验链范围一致——范围错输不进去，无需行内错误）
    m_tcpPortSpin = new QSpinBox(card);
    m_tcpPortSpin->setRange(1, 65535);
    m_tcpPortSpin->setAccessibleName(QStringLiteral("TCP端口输入"));
    form->addRow(QStringLiteral("TCP 端口"), m_tcpPortSpin);
    m_udpPortSpin = new QSpinBox(card);
    m_udpPortSpin->setRange(1, 65535);
    m_udpPortSpin->setAccessibleName(QStringLiteral("UDP端口输入"));
    form->addRow(QStringLiteral("UDP 端口"), m_udpPortSpin);

    // 最大连接数（TCP 连接 + UDP peer 会话总数，超限拒连——校验链 1–1000000）
    m_maxConnSpin = new QSpinBox(card);
    m_maxConnSpin->setRange(1, 1000000);
    m_maxConnSpin->setAccessibleName(QStringLiteral("最大连接数输入"));
    form->addRow(QStringLiteral("最大连接数"), m_maxConnSpin);

    // 工作线程（0 = 自动（CPU 核数）；仅首次创建 poller 池前生效——灰字说明放控件旁）
    m_workerSpin = new QSpinBox(card);
    m_workerSpin->setRange(0, 256);
    m_workerSpin->setAccessibleName(QStringLiteral("工作线程输入"));
    auto* workerRow = new QHBoxLayout;
    workerRow->setSpacing(6);
    workerRow->addWidget(m_workerSpin);
    auto* workerHint = new QLabel(QString::fromUtf8(kWorkerHint), card);
    workerHint->setStyleSheet(QStringLiteral("color: #8a95a3;"));
    workerRow->addWidget(workerHint);
    workerRow->addStretch(1);
    form->addRow(QStringLiteral("工作线程"), workerRow);

    layout->addLayout(form);
    layout->addStretch(1);
    return card;
}

// 右侧「会话与协议」卡片：心跳周期/断线阈值/最大包长/CRC 失败断开开关/解析失败阈值/
// 消息行限速/报文记录开关/日志级别/日志文件大小/日志文件份数
//（原型 settings 页会话与协议组——幻影字段（认证开关/协议版本）不出现，Q8 定案）
QWidget* ServerConfigPage::buildProtocolCard() {
    auto* card = new QGroupBox(QStringLiteral("会话与协议"), this);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(8);
    auto* form = new QFormLayout;
    form->setSpacing(8);

    // 心跳周期（秒；客户端主动心跳的预期周期——校验链 1–3600）
    m_heartbeatIntervalSpin = new QSpinBox(card);
    m_heartbeatIntervalSpin->setRange(1, 3600);
    m_heartbeatIntervalSpin->setSuffix(QStringLiteral(" 秒"));
    m_heartbeatIntervalSpin->setAccessibleName(QStringLiteral("心跳周期输入"));
    form->addRow(QStringLiteral("心跳周期"), m_heartbeatIntervalSpin);

    // 断线阈值（秒；超过即断开，须 ≥ 心跳周期——跨字段即时校验，与校验链同语义）
    m_heartbeatTimeoutSpin = new QSpinBox(card);
    m_heartbeatTimeoutSpin->setRange(1, 86400);
    m_heartbeatTimeoutSpin->setSuffix(QStringLiteral(" 秒"));
    m_heartbeatTimeoutSpin->setAccessibleName(QStringLiteral("断线阈值输入"));
    m_heartbeatTimeoutError = new QLabel(card);
    m_heartbeatTimeoutError->setStyleSheet(QStringLiteral("color: %1;").arg(QLatin1String(kErrorRed)));
    m_heartbeatTimeoutError->hide();
    form->addRow(QStringLiteral("断线阈值"), m_heartbeatTimeoutSpin);
    form->addRow(QString(), m_heartbeatTimeoutError);

    // 最大包长（字节；Len 字段上限——校验链 18–4294967295 超 QSpinBox 上限，QLineEdit +
    // 行内即时校验；placeholder 提示范围与输入格式）
    m_maxPacketEdit = new QLineEdit(card);
    m_maxPacketEdit->setPlaceholderText(QStringLiteral("18–4294967295"));
    m_maxPacketEdit->setAccessibleName(QStringLiteral("最大包长输入"));
    m_maxPacketError = new QLabel(card);
    m_maxPacketError->setStyleSheet(QStringLiteral("color: %1;").arg(QLatin1String(kErrorRed)));
    m_maxPacketError->hide();
    form->addRow(QStringLiteral("最大包长（字节）"), m_maxPacketEdit);
    form->addRow(QString(), m_maxPacketError);

    // CRC 失败断开开关（布尔；默认关——CRC 失败不计入升级断开计数）
    m_crcKickCheck = new QCheckBox(QStringLiteral("CRC 失败断开"), card);
    m_crcKickCheck->setAccessibleName(QStringLiteral("CRC失败断开开关"));
    form->addRow(QString(), m_crcKickCheck);

    // 解析失败阈值（连续 N 次失败断开，成功一帧清零——校验链 1–1000000）
    m_parseFailSpin = new QSpinBox(card);
    m_parseFailSpin->setRange(1, 1000000);
    m_parseFailSpin->setAccessibleName(QStringLiteral("解析失败阈值输入"));
    form->addRow(QStringLiteral("解析失败阈值"), m_parseFailSpin);

    // 消息行限速（条/秒；超限丢弃 + 计数——校验链 1–1000000）
    m_msgLineRateSpin = new QSpinBox(card);
    m_msgLineRateSpin->setRange(1, 1000000);
    m_msgLineRateSpin->setSuffix(QStringLiteral(" 条/秒"));
    m_msgLineRateSpin->setAccessibleName(QStringLiteral("消息行限速输入"));
    form->addRow(QStringLiteral("消息行限速"), m_msgLineRateSpin);

    // 报文记录开关（布尔；开启后按会话环形缓冲记录完整报文——导出 API 数据源）
    m_recordPayloadCheck = new QCheckBox(QStringLiteral("记录完整消息报文"), card);
    m_recordPayloadCheck->setAccessibleName(QStringLiteral("报文记录开关"));
    form->addRow(QString(), m_recordPayloadCheck);

    // 日志级别（下拉枚举——kLogLevels 单一来源：引擎校验链白名单同数组，增删级别只改
    // ServerConfig.h 一处；枚举约束替代行内校验）；日志滚动参数（文件大小/份数——
    // log 段含级别与滚动参数）
    m_logLevelCombo = new QComboBox(card);
    for (const char* level : nexalink::kLogLevels) {
        m_logLevelCombo->addItem(QString::fromUtf8(level));
    }
    m_logLevelCombo->setAccessibleName(QStringLiteral("日志级别选择"));
    form->addRow(QStringLiteral("日志级别"), m_logLevelCombo);
    m_logSizeSpin = new QSpinBox(card);
    m_logSizeSpin->setRange(1, 4096);
    m_logSizeSpin->setSuffix(QStringLiteral(" MB"));
    m_logSizeSpin->setAccessibleName(QStringLiteral("日志文件大小输入"));
    form->addRow(QStringLiteral("日志文件大小"), m_logSizeSpin);
    m_logCountSpin = new QSpinBox(card);
    m_logCountSpin->setRange(1, 1000);
    m_logCountSpin->setAccessibleName(QStringLiteral("日志文件份数输入"));
    form->addRow(QStringLiteral("日志文件份数"), m_logCountSpin);

    layout->addLayout(form);
    layout->addStretch(1);
    return card;
}

// 底部工具条：保存状态提示（左）+ 恢复默认 + 保存（右；错误横幅挂页面根布局——见构造）
QWidget* ServerConfigPage::buildToolbar() {
    auto* toolbar = new QWidget(this);
    auto* layout = new QHBoxLayout(toolbar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    // 保存状态提示（「● 未保存的更改」/「已保存，重启后生效」；常态隐藏——见 setDirty/onSave）。
    // 不设 accessibleName：UIA Name 优先取 accessibleName，设了动态文本不可见（UIA 按文本定位）
    m_saveStateLabel = new QLabel(toolbar);
    layout->addWidget(m_saveStateLabel);
    layout->addStretch(1);

    m_restoreButton = new QPushButton(QStringLiteral("恢复默认"), toolbar);
    m_saveButton = new QPushButton(QStringLiteral("保存"), toolbar);
    for (QPushButton* button : {m_restoreButton, m_saveButton}) {
        button->setStyleSheet(QString::fromLatin1(kToolButtonStyle));
        layout->addWidget(button);
    }

    // 工具条按钮 → 本页面: 恢复默认（确认后写回内置默认值）/ 保存（校验 + 写回）
    connect(m_restoreButton, &QPushButton::clicked, this, &ServerConfigPage::onRestoreDefaults);
    connect(m_saveButton, &QPushButton::clicked, this, &ServerConfigPage::onSave);

    // 任一字段变化 → 未保存更改标记 + 即时校验（全部字段重算——字段少，全量简单确定；
    // QSpinBox/QComboBox/QCheckBox 范围或枚举已约束，行内校验只覆盖 QLineEdit 与跨字段）
    connect(m_listenAddrEdit, &QLineEdit::textChanged, this, [this]() { markEdited(); });
    connect(m_tcpPortSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_udpPortSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_maxConnSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_workerSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_heartbeatIntervalSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_heartbeatTimeoutSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_maxPacketEdit, &QLineEdit::textChanged, this, [this]() { markEdited(); });
    connect(m_crcKickCheck, &QCheckBox::toggled, this, [this](bool) { markEdited(); });
    connect(m_parseFailSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_msgLineRateSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_recordPayloadCheck, &QCheckBox::toggled, this, [this](bool) { markEdited(); });
    connect(m_logLevelCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { markEdited(); });
    connect(m_logSizeSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });
    connect(m_logCountSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int) { markEdited(); });

    return toolbar;
}

// 服务器启动成功：重新加载磁盘配置（引擎已加载新配置——页面显示权威值；未保存的编辑
// 随刷新丢弃，诚实语义：启动前未保存 = 编辑未生效——RoutesPage 同款）+ 复位保存提示
void ServerConfigPage::onServerStarted() {
    loadFromDisk();
    setDirty(false);  // 内部复位保存提示（dirty=false 清空隐藏）+ 按钮状态同步
}

// 「保存」：表单经引擎 API 校验 + 写回 server.json（引擎侧：校验复用启动校验链、
// 失败不写盘、.bak 备份 + 原子写、损坏文件从零构造）。成功 → 「已保存，重启后生效」
// 提示 + 重新加载表单（显示写回值）；失败 → 错误对话框（field 定位具体字段 + 中文详情）
void ServerConfigPage::onSave() {
    validateAll();  // 防御：保存按钮已禁用则理论不可达（非法输入无法提交）
    if (!m_dirty) {
        return;  // 防御：无未保存更改（按钮已禁用，理论不可达）
    }
    const auto err = m_bridge->saveServerConfig(collectConfig());
    if (err.has_value()) {
        finishSaveFailure(err, QStringLiteral("保存失败"), QStringLiteral("保存失败："),
                          QStringLiteral("服务器配置保存失败：%1"));
        return;
    }
    finishSaveSuccess(QStringLiteral("服务器配置已保存，重启后生效"));
}

// 「恢复默认」：确认对话框（重置全部字段为内置默认值 + 重启生效说明——防误触覆盖手调
// 参数）→ 确认后经引擎 API 写回内置默认值（ServerConfig{}——校验必然通过，防御兜底）
void ServerConfigPage::onRestoreDefaults() {
    if (!confirmRestoreDefaults()) {
        return;  // 取消：无动作
    }
    const auto err = m_bridge->saveServerConfig(nexalink::ServerConfig{});
    if (err.has_value()) {
        // 防御：内置默认值必合法（校验链理论不可达）；此路径为文件级错误（写盘失败）
        finishSaveFailure(err, QStringLiteral("恢复默认失败"), QStringLiteral("恢复默认失败："),
                          QStringLiteral("恢复默认配置失败：%1"));
        return;
    }
    finishSaveSuccess(QStringLiteral("服务器配置已恢复默认，重启后生效"));
}

// 从磁盘加载并填充表单：严格校验（loadServerConfig——与启动同一套校验链）成功 → 填充
// 真实值 + 清全部错误显示；失败 → 错误横幅（field + reason）+ 定位字段红框 + 宽容填充
//（损坏字段显示默认值——表单仍可编辑，保存修复闭环：免手编 JSON 承诺，ticket 25 验收）
void ServerConfigPage::loadFromDisk() {
    nexalink::ServerConfig cfg;
    const auto err = nexalink::loadServerConfig(
        nexalink::configFilePath(m_bridge->configDir().toStdString(), "server.json"), cfg);
    if (err.has_value()) {
        // 严格校验失败：横幅显示定位错误（field 空 = 文件级错误——JSON 语法/缺失）
        showFieldError(err->field, QString::fromStdString(err->reason),
                       QStringLiteral("配置文件错误："));
        applyConfig(lenientLoad());  // 宽容填充：可读字段取真实值，损坏字段默认值
        return;
    }
    clearErrors();
    applyConfig(cfg);
}

// 宽容填充（严格校验失败时的兜底）：JSON 解析成功 → 类型匹配字段取真实值、损坏/缺失
// 字段用默认值；JSON 语法非法/文件缺失 → 全默认（ServerConfig{}）——表单恒可编辑
nexalink::ServerConfig ServerConfigPage::lenientLoad() const {
    nexalink::ServerConfig cfg;
    nlohmann::json j;
    const std::string path =
        nexalink::configFilePath(m_bridge->configDir().toStdString(), "server.json");
    if (nexalink::loadJsonFile(path, j) || !j.is_object()) {
        return cfg;  // 文件级错误（缺失/JSON 语法非法）：全默认值
    }
    // 类型匹配 + 范围合法才取真实值（损坏/越界字段保持默认——只读提取，不抛异常；
    // 范围与校验链 readInteger 一致，越界值不静默回绕；逐字段与 server.json 键对应）
    if (j.contains("listenAddr") && j["listenAddr"].is_string() &&
        !j["listenAddr"].get<std::string>().empty()) {
        cfg.listenAddr = j["listenAddr"].get<std::string>();
    }
    lenientInteger(j, "tcpPort", cfg.tcpPort, 1, 65535);
    lenientInteger(j, "udpPort", cfg.udpPort, 1, 65535);
    lenientInteger(j, "workerThreads", cfg.workerThreads, 0, 256);
    lenientInteger(j, "maxConnections", cfg.maxConnections, 1, 1000000);
    lenientInteger(j, "heartbeatIntervalSec", cfg.heartbeatIntervalSec, 1, 3600);
    lenientInteger(j, "heartbeatTimeoutSec", cfg.heartbeatTimeoutSec, 1, 86400);
    lenientInteger(j, "maxPacketBytes", cfg.maxPacketBytes,
                   static_cast<int64_t>(nexalink::kMinFrameSize),
                   static_cast<int64_t>(kMaxPacketUpper));
    if (j.contains("crcFailureKick") && j["crcFailureKick"].is_boolean()) {
        cfg.crcFailureKick = j["crcFailureKick"].get<bool>();
    }
    lenientInteger(j, "parseFailureKickThreshold", cfg.parseFailureKickThreshold, 1, 1000000);
    lenientInteger(j, "messageLineRateLimit", cfg.messageLineRateLimit, 1, 1000000);
    if (j.contains("recordMessagePayload") && j["recordMessagePayload"].is_boolean()) {
        cfg.recordMessagePayload = j["recordMessagePayload"].get<bool>();
    }
    // log 段（嵌套对象；半截段/类型损坏缺项用默认值——宽容提取不整体拒绝，保存时校验链兜底）
    if (j.contains("log") && j["log"].is_object()) {
        const nlohmann::json& log = j["log"];
        if (log.contains("level") && log["level"].is_string() &&
            !log["level"].get<std::string>().empty()) {
            cfg.logLevel = log["level"].get<std::string>();
        }
        lenientInteger(log, "fileMaxSizeMB", cfg.logFileMaxSizeMB, 1, 4096);
        lenientInteger(log, "fileMaxCount", cfg.logFileMaxCount, 1, 1000);
    }
    return cfg;
}

// 表单 → ServerConfig（字段已即时校验，恒为合法值；maxPacketBytes 取校验缓存——
// 见 validateAll/m_maxPacketBytesValue）
nexalink::ServerConfig ServerConfigPage::collectConfig() const {
    nexalink::ServerConfig cfg;
    cfg.listenAddr = m_listenAddrEdit->text().trimmed().toStdString();
    cfg.tcpPort = static_cast<uint16_t>(m_tcpPortSpin->value());
    cfg.udpPort = static_cast<uint16_t>(m_udpPortSpin->value());
    cfg.maxConnections = static_cast<uint32_t>(m_maxConnSpin->value());
    cfg.workerThreads = static_cast<uint32_t>(m_workerSpin->value());
    cfg.heartbeatIntervalSec = static_cast<uint32_t>(m_heartbeatIntervalSpin->value());
    cfg.heartbeatTimeoutSec = static_cast<uint32_t>(m_heartbeatTimeoutSpin->value());
    cfg.maxPacketBytes = m_maxPacketBytesValue;  // 即时校验缓存（校验通过才可保存）
    cfg.crcFailureKick = m_crcKickCheck->isChecked();
    cfg.parseFailureKickThreshold = static_cast<uint32_t>(m_parseFailSpin->value());
    cfg.messageLineRateLimit = static_cast<uint32_t>(m_msgLineRateSpin->value());
    cfg.recordMessagePayload = m_recordPayloadCheck->isChecked();
    cfg.logLevel = m_logLevelCombo->currentText().toStdString();
    cfg.logFileMaxSizeMB = static_cast<uint32_t>(m_logSizeSpin->value());
    cfg.logFileMaxCount = static_cast<uint32_t>(m_logCountSpin->value());
    return cfg;
}

// 配置填充表单（加载/保存成功刷新共用）：逐控件回填 + 最大包长文本化 + 日志级别索引化。
// 编程填充期间屏蔽控件信号（blockSignals——否则 setValue/setText 会触发 markEdited 误判
// 为用户编辑：保存成功后刷新会把「已保存」提示覆盖为「未保存的更改」）；不置 dirty
//（调用方维护未保存更改语义——加载不是编辑）
void ServerConfigPage::applyConfig(const nexalink::ServerConfig& cfg) {
    // 屏蔽全部输入控件信号（fieldWidgets 单一来源——否则 setValue/setText 触发 markEdited
    // 误判为用户编辑：保存成功后刷新会把「已保存」提示覆盖为「未保存的更改」）
    for (QWidget* w : fieldWidgets()) {
        w->blockSignals(true);
    }
    m_listenAddrEdit->setText(QString::fromStdString(cfg.listenAddr));
    m_tcpPortSpin->setValue(cfg.tcpPort);
    m_udpPortSpin->setValue(cfg.udpPort);
    m_maxConnSpin->setValue(static_cast<int>(cfg.maxConnections));
    m_workerSpin->setValue(static_cast<int>(cfg.workerThreads));
    m_heartbeatIntervalSpin->setValue(static_cast<int>(cfg.heartbeatIntervalSec));
    m_heartbeatTimeoutSpin->setValue(static_cast<int>(cfg.heartbeatTimeoutSec));
    m_maxPacketEdit->setText(QString::number(cfg.maxPacketBytes));
    m_crcKickCheck->setChecked(cfg.crcFailureKick);
    m_parseFailSpin->setValue(static_cast<int>(cfg.parseFailureKickThreshold));
    m_msgLineRateSpin->setValue(static_cast<int>(cfg.messageLineRateLimit));
    m_recordPayloadCheck->setChecked(cfg.recordMessagePayload);
    const int levelIndex = m_logLevelCombo->findText(QString::fromStdString(cfg.logLevel));
    m_logLevelCombo->setCurrentIndex(levelIndex >= 0 ? levelIndex : 0);  // 未知值回退 info
    m_logSizeSpin->setValue(static_cast<int>(cfg.logFileMaxSizeMB));
    m_logCountSpin->setValue(static_cast<int>(cfg.logFileMaxCount));
    // 恢复信号（屏蔽期间积攒的状态变化不补发——下次用户输入重新触发 markEdited）
    for (QWidget* w : fieldWidgets()) {
        w->blockSignals(false);
    }
}

// 即时校验入口（任一输入变化触发）：重算字段错误文本 → 行内红字标签显隐 + 「保存」使能。
// 解析结果（maxPacketBytes 值）同步缓存——collectConfig 直接取缓存，组装零校验。
// QSpinBox/QComboBox 范围或枚举已约束控件层（输不进去），行内校验只覆盖 QLineEdit 与跨字段
void ServerConfigPage::validateAll() {
    // 输入变化 = 用户在修改：清除保存失败遗留的字段红框（新输入可能已修复，红框误导）
    clearFieldOutlines();
    const QString listenAddrError = validateListenAddr();
    const QString maxPacketError = validateMaxPacketBytes();
    // 断线阈值跨字段校验（心跳周期变化可能使阈值失配——恒重算，与校验链同语义）
    const QString timeoutError =
        m_heartbeatTimeoutSpin->value() < m_heartbeatIntervalSpin->value()
            ? QStringLiteral("取值范围错误：不能小于心跳周期")
            : QString();
    // 行内红字错误（空文本隐藏；UIA Name = 错误文本——验收脚本按文本定位）
    m_listenAddrError->setText(listenAddrError);
    m_listenAddrError->setVisible(!listenAddrError.isEmpty());
    m_maxPacketError->setText(maxPacketError);
    m_maxPacketError->setVisible(!maxPacketError.isEmpty());
    m_heartbeatTimeoutError->setText(timeoutError);
    m_heartbeatTimeoutError->setVisible(!timeoutError.isEmpty());
    // 「保存」使能 = 有未保存更改 + 全部字段合法（即时校验语义：非法输入无法提交——
    // 保存往返零失败；引擎侧校验链兜底理论不可达，契约仍在，ticket 25）
    m_saveButton->setEnabled(m_dirty && listenAddrError.isEmpty() && maxPacketError.isEmpty() &&
                             timeoutError.isEmpty());
}

// 监听地址校验（与校验链 readString 同语义：空串 → Range——地址非法（不可 bind）由
// 启动时 ZLToolKit 报错兜底，配置页只拦空串与启动校验同判）
QString ServerConfigPage::validateListenAddr() {
    if (m_listenAddrEdit->text().trimmed().isEmpty()) {
        return QStringLiteral("取值范围错误：不能为空");
    }
    return QString();
}

// 最大包长校验（与校验链 readInteger 同语义：整数 + 范围 [kMinFrameSize, 0xFFFFFFFF]——
// 解析成功缓存值，collectConfig 直接取）
QString ServerConfigPage::validateMaxPacketBytes() {
    const std::string text = m_maxPacketEdit->text().trimmed().toStdString();
    if (text.empty()) {
        return QStringLiteral("类型错误：应为整数");
    }
    try {
        // stoul 全量解析（无前导空白语义——trimmed 已去除）+ 范围检查与校验链一致
        size_t pos = 0;
        const unsigned long v = std::stoul(text, &pos);
        if (pos != text.size() || v < static_cast<unsigned long>(nexalink::kMinFrameSize) ||
            v > static_cast<unsigned long>(kMaxPacketUpper)) {
            return QStringLiteral("取值范围错误：应在 %1–%2 之间")
                .arg(nexalink::kMinFrameSize)
                .arg(kMaxPacketUpper);
        }
        m_maxPacketBytesValue = static_cast<uint32_t>(v);
        return QString();
    } catch (const std::exception&) {
        // stoul 解析失败（非数字/溢出）：类型/范围错误归一行内提示
        return QStringLiteral("取值范围错误：应在 %1–%2 之间")
            .arg(nexalink::kMinFrameSize)
            .arg(kMaxPacketUpper);
    }
}

// 保存失败字段定位：校验链字段名 → 对应控件红框 + 错误横幅（prefix + field: reason；
// field 空 = 文件级错误（JSON 语法/写盘失败），省略 ": " 前缀避免双冒号——RoutesPage 同款）
void ServerConfigPage::showFieldError(const std::string& field, const QString& reason,
                                      const QString& prefix) {
    m_errorBanner->setText(
        prefix + (field.empty() ? reason : QString::fromStdString(field) + ": " + reason));
    m_errorBanner->show();
    QWidget* target = fieldWidget(field);
    if (target) {
        // 红框定位（错误红单一来源——行内错误/横幅/红框视觉语义统一）
        target->setStyleSheet(QStringLiteral("border: 1px solid %1;").arg(QLatin1String(kErrorRed)));
    }
}

// 校验链字段名 → 表单控件（红框定位；未知字段返回 nullptr——只显示横幅）。
// 与 ServerConfig.h 字段名一一对应（log 嵌套段定位到最内层控件：log.level → 级别下拉）
QWidget* ServerConfigPage::fieldWidget(const std::string& field) const {
    if (field == "listenAddr") {
        return m_listenAddrEdit;
    }
    if (field == "tcpPort") {
        return m_tcpPortSpin;
    }
    if (field == "udpPort") {
        return m_udpPortSpin;
    }
    if (field == "workerThreads") {
        return m_workerSpin;
    }
    if (field == "maxConnections") {
        return m_maxConnSpin;
    }
    if (field == "heartbeatIntervalSec") {
        return m_heartbeatIntervalSpin;
    }
    if (field == "heartbeatTimeoutSec") {
        return m_heartbeatTimeoutSpin;
    }
    if (field == "maxPacketBytes") {
        return m_maxPacketEdit;
    }
    if (field == "crcFailureKick") {
        return m_crcKickCheck;
    }
    if (field == "parseFailureKickThreshold") {
        return m_parseFailSpin;
    }
    if (field == "messageLineRateLimit") {
        return m_msgLineRateSpin;
    }
    if (field == "recordMessagePayload") {
        return m_recordPayloadCheck;
    }
    if (field == "log.level") {
        return m_logLevelCombo;
    }
    if (field == "log.fileMaxSizeMB") {
        return m_logSizeSpin;
    }
    if (field == "log.fileMaxCount") {
        return m_logCountSpin;
    }
    return nullptr;  // 未知字段（log 段级错误等）：仅横幅显示
}

// 全部输入控件集合（applyConfig 信号屏蔽/恢复与 clearFieldOutlines 共用——单一来源，
// 增删字段只改此处；混合子类指针统一按 QWidget 返回）
std::vector<QWidget*> ServerConfigPage::fieldWidgets() const {
    return {m_listenAddrEdit, m_tcpPortSpin, m_udpPortSpin, m_maxConnSpin, m_workerSpin,
            m_heartbeatIntervalSpin, m_heartbeatTimeoutSpin, m_maxPacketEdit, m_crcKickCheck,
            m_parseFailSpin, m_msgLineRateSpin, m_recordPayloadCheck, m_logLevelCombo,
            m_logSizeSpin, m_logCountSpin};
}

// 清除全部字段红框（输入变化/加载成功/保存成功后调用——避免错误视觉残留误导）
void ServerConfigPage::clearFieldOutlines() {
    for (QWidget* w : fieldWidgets()) {
        w->setStyleSheet(QString());  // 恢复默认样式（QSS 边框清除——暗色主题 palette 不受影响）
    }
}

// 清除全部错误显示（横幅 + 字段红框 + 行内错误标签——加载/保存成功后的干净态）
void ServerConfigPage::clearErrors() {
    clearFieldOutlines();
    m_errorBanner->hide();
    m_errorBanner->clear();
    m_listenAddrError->clear();
    m_listenAddrError->hide();
    m_maxPacketError->clear();
    m_maxPacketError->hide();
    m_heartbeatTimeoutError->clear();
    m_heartbeatTimeoutError->hide();
}

// 字段编辑入口（任一控件变化触发）：未保存更改标记（内部即时校验 + 按钮使能——
// 保存按钮 = 有未保存更改 + 即时校验通过，校验依赖 m_dirty，setDirty 后同步重算）
void ServerConfigPage::markEdited() {
    setDirty(true);
}

// 保存成功收尾（onSave/onRestoreDefaults 共用）：复位 dirty（保存按钮禁用——防重复保存）
// → 绿色「已保存，重启后生效」提示（常驻直至下次编辑/重启——重启生效语义的界面锚点，
// ADR 0004）→ 重新加载表单（显示写回值；不触碰「已保存」提示）→ 状态栏反馈
void ServerConfigPage::finishSaveSuccess(const QString& statusText) {
    setDirty(false);
    m_saveStateLabel->setText(QString::fromUtf8(kSavedHint));
    m_saveStateLabel->setStyleSheet(QStringLiteral("color: #41d17d;"));
    m_saveStateLabel->show();
    loadFromDisk();
    emit statusMessage(statusText);
}

// 保存失败反馈（onSave/onRestoreDefaults 共用）：弹框（field: reason——校验失败不写盘，
// 原文件未改动）+ 错误横幅 + 字段红框定位（ticket 25 验收：保存校验失败错误定位到具体
// 字段；field 为空 = 文件级错误（写盘失败），省略 ": " 前缀避免双冒号）+ 状态栏反馈
void ServerConfigPage::finishSaveFailure(const std::optional<nexalink::ConfigFieldError>& err,
                                         const QString& dialogTitle, const QString& bannerPrefix,
                                         const QString& statusPrefix) {
    std::string detailText;
    detailText = err->field.empty() ? err->reason : err->field + ": " + err->reason;
    const QString detail = QString::fromStdString(detailText);
    QMessageBox::warning(this, dialogTitle,
                         detail + QStringLiteral("\n\n原文件未改动。"));
    showFieldError(err->field, QString::fromStdString(err->reason), bannerPrefix);
    emit statusMessage(statusPrefix.arg(detail));
}

// 未保存更改标记维护：置位显示「● 未保存的更改」（橙色警示）；复位隐藏状态提示——
// 保存成功后的「已保存，重启后生效」由 onSave 直接设置（不经本函数，防覆盖）；
// 按钮状态随标记刷新（保存按钮 = 有未保存更改 + 即时校验通过——与运行状态无关，
// 服务器运行中允许保存，不阻止；保存成功后立即禁用，防重复保存；恢复默认始终可用）
void ServerConfigPage::setDirty(bool dirty) {
    m_dirty = dirty;
    if (dirty) {
        m_saveStateLabel->setText(QString::fromUtf8(kDirtyHint));
        m_saveStateLabel->setStyleSheet(QStringLiteral("color: #f0a04b;"));
        m_saveStateLabel->show();
    } else {
        m_saveStateLabel->clear();
        m_saveStateLabel->hide();
    }
    validateAll();  // 重算行内错误 + 保存按钮使能（读 m_dirty——未保存更改语义同步）
}

// 确认对话框（恢复默认：重置全部字段为内置默认值 + 重启生效说明——防误触覆盖手调参数）。
// 按钮显式中文「恢复默认/取消」（QMessageBox::question 的 Yes/No 依赖 Qt 翻译——主程序
// 未加载 qm 时为英文按钮，中文界面不协调；手动构造 addButton 文本明确，RoutesPage 先例）
bool ServerConfigPage::confirmRestoreDefaults() {
    QMessageBox box(QMessageBox::Question, QStringLiteral("恢复默认"),
                    QStringLiteral("确定恢复默认配置吗？\n\n全部字段将重置为内置默认值，"
                                   "保存并重启服务器后生效。"),
                    QMessageBox::NoButton, this);
    QPushButton* restoreButton = box.addButton(QStringLiteral("恢复默认"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(restoreButton);
    box.exec();
    return box.clickedButton() == restoreButton;
}
