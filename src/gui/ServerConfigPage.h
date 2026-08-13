/**
 * @file ServerConfigPage.h
 * @brief 管理控制台服务器配置页：server.json 全字段表单（两组）+ 即时校验 + 保存写回重启生效 + 恢复默认。
 *
 * spec 用户故事 37（ticket 25）：左侧「网络设置」卡片（监听地址/TCP 端口/UDP 端口/最大连接数/
 * 工作线程）+ 右侧「会话与协议」卡片（心跳周期/断线阈值/最大包长/CRC 失败断开开关/解析失败
 * 阈值/消息行限速/报文记录开关/日志级别与滚动参数）+ 底部工具条（保存状态提示/恢复默认/保存）。
 * 只展示真实字段（Q8 定案）：认证开关/协议版本等幻影字段不出现——表单字段与 server.json
 * 一一对应（log 段含级别与滚动参数，UIA 验收）。
 * 编辑模型（ticket 25 定案，与消息路由页同哲学）：页面持有表单（磁盘文件编辑视图），
 * 「保存」经引擎 API 整体校验 + 写回 server.json（.bak 备份 + 原子写 + 键序保持，重启生效——
 * ADR 0004 不做热生效；服务器运行中允许保存，不阻止）。
 * 校验分工：QSpinBox/QComboBox 范围约束 + 行内即时校验（监听地址非空/最大包长整数范围/
 * 断线阈值 ≥ 心跳周期——错误文本与引擎校验链同文案同源）先行拦截；保存时引擎侧复用启动
 * 同一套校验链（validateServerConfig）兜底——校验失败不写盘，错误定位到具体字段（红框 +
 * 错误横幅），ticket 25 验收。
 * 数据源 = 磁盘 server.json（配置页是文件编辑界面，与运行状态无关：服务器配置错误无法启动
 * 时仍可编辑修复——严格校验加载失败走宽容填充 + 错误横幅，损坏文件可经保存从零构造修复）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QWidget>

#include <string>
#include <vector>

#include "engine.h"  // ServerConfig（表单组装/填充对象；引擎公共类型）

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

class EngineBridge;

// 服务器配置页（QWidget 页面；挂载于主窗口 QStackedWidget）。
// 线程安全：QWidget 约束——配置读写仅 GUI 线程访问（保存经引擎 API 同步调用——写盘校验
// 在调用线程完成，引擎侧无锁需求）。
class ServerConfigPage : public QWidget {
    Q_OBJECT

public:
    // 构造。bridge: 引擎桥（配置保存通道；非拥有，主窗口生命周期内有效）
    explicit ServerConfigPage(EngineBridge* bridge, QWidget* parent = nullptr);

signals:
    // 操作结果反馈（保存成功/失败等；MainWindow 显示到状态栏——命令反馈不静默吞错，ticket 24 先例）
    void statusMessage(const QString& message);

public slots:
    // 服务器启动成功：重新加载磁盘配置（引擎已加载新配置——页面显示权威值；未保存的编辑
    // 随刷新丢弃，诚实语义：启动前未保存 = 编辑未生效）+ 复位上次保存提示（使命已完成）
    void onServerStarted();

private slots:
    // 「保存」：表单经引擎 API 校验 + 写回 server.json——成功提示「已保存，重启后生效」+
    // 重新加载表单；失败弹框 + 错误横幅 + 定位字段红框（field + reason，校验失败不写盘）
    void onSave();
    // 「恢复默认」：确认对话框（写回内置默认值 + 重启生效说明）→ 确认后经引擎 API 写回
    // 内置默认值并刷新表单
    void onRestoreDefaults();

private:
    // 构建左侧「网络设置」卡片（监听地址/TCP 端口/UDP 端口/最大连接数/工作线程）
    QWidget* buildNetworkCard();
    // 构建右侧「会话与协议」卡片（心跳周期/断线阈值/最大包长/CRC 失败断开开关/解析失败
    // 阈值/消息行限速/报文记录开关/日志级别/日志文件大小/日志文件份数）
    QWidget* buildProtocolCard();
    // 构建底部工具条（保存状态提示 + 恢复默认 + 保存；错误横幅挂页面根布局，见构造）
    QWidget* buildToolbar();

    // 从磁盘加载并填充表单：严格校验（loadServerConfig——与启动同一套校验链）成功 →
    // 填充真实值 + 清全部错误显示；失败 → 错误横幅（field + reason）+ 定位字段红框 +
    // 宽容填充（损坏字段显示默认值——表单仍可编辑，保存修复闭环）。加载不置 dirty
    void loadFromDisk();
    // 宽容填充（严格校验失败时的兜底）：JSON 解析成功 → 类型匹配字段取真实值、损坏/缺失
    // 字段用默认值；JSON 语法非法 → 全默认（ServerConfig{}）
    nexalink::ServerConfig lenientLoad() const;
    // 表单 → ServerConfig（字段已即时校验，恒为合法值；maxPacketBytes 文本解析见 validateAll 缓存）
    nexalink::ServerConfig collectConfig() const;
    // 配置填充表单（加载/保存成功刷新共用；不置 dirty）
    void applyConfig(const nexalink::ServerConfig& cfg);

    // 即时校验入口（任一输入变化触发）：重算各字段错误文本 → 行内红字标签显隐 +
    // 「保存」按钮使能（全部字段合法才可保存——非法输入无法提交，保存往返零失败）
    void validateAll();
    // 监听地址校验（与校验链 readString 同语义：空串 → Range）
    QString validateListenAddr();
    // 最大包长校验（与校验链 readInteger 同语义：整数 + 范围 [kMinFrameSize, 0xFFFFFFFF]——
    // 超 QSpinBox 上限 2147483647，用 QLineEdit + 行内校验；解析值缓存 m_maxPacketBytesValue）
    QString validateMaxPacketBytes();
    // 断线阈值跨字段校验（与校验链同语义：须 ≥ 心跳周期——否则一过周期即超时，心跳机制失效）
    // 内联于 validateAll（心跳周期变化可能使阈值失配——恒重算，与校验链同判）

    // 保存失败字段定位：field（校验链字段名）→ 对应控件红框 + 错误横幅（prefix + field:
    // reason）。已知字段逐个匹配（与 ServerConfig.h 字段名一一对应）；未知/文件级（field
    // 空）只显示横幅
    void showFieldError(const std::string& field, const QString& reason, const QString& prefix);
    // 校验链字段名 → 表单控件（红框定位；未知字段返回 nullptr——只显示横幅）
    QWidget* fieldWidget(const std::string& field) const;
    // 全部输入控件集合（applyConfig 信号屏蔽/恢复与 clearFieldOutlines 共用——
    // 单一来源，增删字段只改一处；QLineEdit/QSpinBox/QComboBox/QCheckBox 统一按 QWidget 返回）
    std::vector<QWidget*> fieldWidgets() const;
    // 清除全部字段红框（输入变化/加载成功/保存成功后调用——避免错误视觉残留误导）
    void clearFieldOutlines();
    // 清除全部错误显示（横幅 + 字段红框 + 行内错误标签——加载/保存成功后的干净态）
    void clearErrors();

    // 字段编辑入口（任一控件变化触发）：未保存更改标记（内部即时校验 + 按钮使能）
    void markEdited();
    // 保存成功收尾（onSave/onRestoreDefaults 共用）：复位 dirty + 绿色「已保存，重启后
    // 生效」提示 + 重新加载表单（显示写回值）+ 状态栏反馈
    void finishSaveSuccess(const QString& statusText);
    // 保存失败反馈（onSave/onRestoreDefaults 共用）：弹框（field: reason）+ 错误横幅
    // 定位字段红框 + 状态栏反馈（校验失败不写盘，原文件未改动）
    void finishSaveFailure(const std::optional<nexalink::ConfigFieldError>& err,
                           const QString& dialogTitle, const QString& bannerPrefix,
                           const QString& statusPrefix);
    // 未保存更改标记维护（dirty=true 显示「● 未保存的更改」；保存成功由调用方直接设置提示文本）
    void setDirty(bool dirty);
    // 确认对话框（恢复默认：重置全部字段为内置默认值 + 重启生效说明——防误触覆盖手调参数）
    bool confirmRestoreDefaults();

    EngineBridge* m_bridge = nullptr;   // 引擎桥（保存通道；非拥有）

    // —— 网络设置（左卡）——
    QLineEdit* m_listenAddrEdit = nullptr;  // 监听地址（listenAddr；非空校验）
    QLabel* m_listenAddrError = nullptr;    // 监听地址行内错误（红字；空文本隐藏）
    QSpinBox* m_tcpPortSpin = nullptr;      // TCP 端口（tcpPort，1–65535）
    QSpinBox* m_udpPortSpin = nullptr;      // UDP 端口（udpPort，1–65535）
    QSpinBox* m_maxConnSpin = nullptr;      // 最大连接数（maxConnections，1–1000000）
    QSpinBox* m_workerSpin = nullptr;       // 工作线程（workerThreads，0–256；0 = 自动 CPU 核数）

    // —— 会话与协议（右卡）——
    QSpinBox* m_heartbeatIntervalSpin = nullptr;  // 心跳周期（heartbeatIntervalSec，1–3600 秒）
    QSpinBox* m_heartbeatTimeoutSpin = nullptr;   // 断线阈值（heartbeatTimeoutSec，1–86400 秒）
    QLabel* m_heartbeatTimeoutError = nullptr;    // 断线阈值行内错误（跨字段：须 ≥ 心跳周期）
    QLineEdit* m_maxPacketEdit = nullptr;         // 最大包长（maxPacketBytes，18–4294967295 字节；
                                                  // 超 QSpinBox 上限——QLineEdit + 行内校验）
    QLabel* m_maxPacketError = nullptr;           // 最大包长行内错误
    QCheckBox* m_crcKickCheck = nullptr;          // CRC 失败断开开关（crcFailureKick，布尔）
    QSpinBox* m_parseFailSpin = nullptr;          // 解析失败阈值（parseFailureKickThreshold，1–1000000）
    QSpinBox* m_msgLineRateSpin = nullptr;        // 消息行限速（messageLineRateLimit，1–1000000 条/秒）
    QCheckBox* m_recordPayloadCheck = nullptr;    // 报文记录开关（recordMessagePayload，布尔）
    QComboBox* m_logLevelCombo = nullptr;         // 日志级别（log.level；六枚举 trace..fatal）
    QSpinBox* m_logSizeSpin = nullptr;            // 日志文件大小（log.fileMaxSizeMB，1–4096 MB）
    QSpinBox* m_logCountSpin = nullptr;           // 日志文件份数（log.fileMaxCount，1–1000）

    // —— 工具条/提示 ——
    QLabel* m_errorBanner = nullptr;      // 错误横幅（加载失败/保存失败：field: reason 红字）
    QLabel* m_saveStateLabel = nullptr;   // 保存状态提示（● 未保存的更改 / 已保存，重启后生效）
    QPushButton* m_restoreButton = nullptr;  // 「恢复默认」按钮（写回内置默认值；始终可用）
    QPushButton* m_saveButton = nullptr;     // 「保存」按钮（未保存更改 + 即时校验通过才可用）

    bool m_dirty = false;  // 有未保存的更改（控件变化置位，加载/保存成功复位）
    uint32_t m_maxPacketBytesValue = 0;  // 最大包长解析值（校验通过时更新；collectConfig 直接取）
};
