/**
 * @file EngineBridge.h
 * @brief 引擎桥：引擎事件（三类回调）→ Qt 信号跨线程投递，GUI→引擎命令转发。
 *
 * 职责边界（spec 管理控制台：引擎→GUI 事件回调包装为 Qt 信号（queued connection，
 * 自定义类型注册元类型）；GUI→引擎命令经引擎 API 异步投递 poller 线程）：
 * - 独占持有 nexalink::Engine 实例（单进程：GUI 与引擎同进程，Engine 生命周期随桥）；
 * - 引擎三类事件回调（poller 线程触发）内发信号——QObject 跨线程 AutoConnection
 *   自动转 queued 投递 GUI 线程（research/qt-gui-facts.md 4）；
 * - 引擎事件负载类型注册元类型（Q_DECLARE_METATYPE + qRegisterMetaType，queued 信号
 *   参数拷贝的前提，research 4.2）；
 * - GUI→引擎命令（启动/停止/断开）直接调引擎公共 API（engine.h 声明任意线程可调，
 *   kickClient 内部经 EventPoller::async 投递——发送纪律在引擎侧保证）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QObject>
#include <QString>

#include <optional>  // routeConfig 返回类型（nullopt = 未启动）/ saveRouteRules 错误返回
#include <vector>

#include "engine.h"  // nexalink::Engine / SessionEvent / StatsSnapshot / MessageLineEvent / StartError / RouteConfig

#include "QtMetaTypes.h"  // 引擎事件负载元类型声明（Q_DECLARE_METATYPE 单一来源，见该头注释）

// 引擎桥（QObject，GUI 线程创建与使用）。
// 线程安全：本对象及信号槽仅 GUI 线程使用；引擎回调在引擎内部线程（会话 poller/管理 poller）
// 触发，发信号由 Qt 自动转 queued（回调须快速返回——发信号即返回，不阻塞 poller）。
class EngineBridge : public QObject {
    Q_OBJECT

public:
    // configDir: --config-dir 解析结果（空 = 缺省可执行文件同目录；Engine::start 消费，
    // ticket 16 挂账接线点——GUI 侧配置目录经此传入引擎）
    explicit EngineBridge(const QString& configDir, QObject* parent = nullptr);

    // 析构：先清空引擎事件订阅（GUI 关闭时调用语义，engine.h），Engine 析构自动 stop
    ~EngineBridge() override;

    // 启动服务器（GUI 线程调用；成功发射 serverStarted 并置运行状态，失败返回 false，
    // 详情经 lastStartError 读取——启动失败分级对话框数据源）
    bool startServer();

    // 停止服务器（幂等；Engine::stop 同步等待网络资源释放，完成后发射 serverStopped）
    void stopServer();

    // 按客户端 ID 断开会话（GUI「断开所选」；引擎侧跨线程安全，内部经事件循环投递会话 poller 执行）
    void kickClient(const QString& clientId);

    // 报文记录导出（GUI 线程调用；过滤条件（会话/消息 ID/方向）取环形缓冲快照，
    // 回调式返回——引擎在调用线程同步回调（快照为锁内拷贝），GUI 侧格式化写文件；
    // 记录未开启 / 引擎未启动 / 无匹配 → 回调空快照，页面按引擎开关查询区分提示）
    void exportRecordings(const nexalink::RecordFilter& filter,
                          nexalink::Engine::RecordExportCallback cb);

    // 报文记录开关当前状态（引擎侧查询——导出提示「报文记录未开启」数据源；
    // 未启动返回 false：缓冲恒空，提示未开启比「无匹配」更诚实）
    bool isRecordingEnabled() const;

    // 路由配置快照（运行期 routes.json 解析结果；消息路由页数据源——serverStarted 后拉取，
    // 页面只读展示；未启动返回 nullopt——配置生命周期 = 运行期，停止后无配置可展示。
    // 引擎侧查询而非重读磁盘（同 isRecordingEnabled 哲学——避免运行期配置改动与
    // 引擎实际状态分叉，引擎即权威）
    std::optional<nexalink::RouteConfig> routeConfig() const;

    // 路由规则保存（消息路由页「保存」按钮路径）：编辑结果经引擎 API 校验 + 写回 routes.json
    //（.bak 备份 + 原子写 + 键序保持，重启生效——ADR 0004 不做热生效）。
    // rules: 编辑后的完整规则表（页面草稿；顺序 = 展示顺序 = 优先级升序）。
    // 返回 nullopt = 写盘成功；否则为校验/写盘错误（field 定位到具体规则字段如
    // "rules[2].msgId"，页面保存失败对话框数据源；校验失败不写盘：失败时磁盘文件未改动）。
    // 与运行状态无关（停止时亦可保存）
    std::optional<nexalink::ConfigFieldError> saveRouteRules(
        const std::vector<nexalink::RouteRule>& rules);

    // 服务器配置保存（服务器配置页「保存」/「恢复默认」按钮路径）：经引擎 API 校验 +
    // 写回 server.json（.bak 备份 + 原子写 + 键序保持，重启生效——ADR 0004 不做热生效）。
    // cfg: 编辑后的完整配置（页面表单组装：全部真实字段，spec：只展示真实字段——
    // 认证开关/协议版本等幻影字段不在配置模型中）。
    // 返回 nullopt = 写盘成功；否则为校验/写盘错误（field 定位到具体字段如
    // "tcpPort" / "heartbeatTimeoutSec" / "log.level"，页面保存失败对话框 + 表单标红数据源；
    // 校验失败不写盘：失败时磁盘文件未改动）。与运行状态无关（停止时亦可保存——恢复
    // 默认后重启生效语义覆盖两种状态）
    std::optional<nexalink::ConfigFieldError> saveServerConfig(const nexalink::ServerConfig& cfg);

    // 配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录；页面启动成功读 server.json 的路径来源）
    QString configDir() const { return m_configDir; }

    // 运行状态指示（运行中/已停止；startServer 成功置 true / stopServer 置 false）
    bool isRunning() const;

    // 最近一次 startServer 失败的详情（失败后读取；startServer 成功时复位为 None）
    const nexalink::StartError& lastStartError() const;

signals:
    // 会话事件（连接/断开/心跳超时；poller 线程回调 → queued 投递 GUI 线程）
    void sessionEvent(const nexalink::SessionEvent& ev);

    // 统计快照（管理 poller 1s 一次；总览页统计卡/实例卡/流量图/客户端表/丢弃计数数据源）
    void statsSnapshot(const nexalink::StatsSnapshot& snap);

    // 消息行（会话 poller；限速放行后触发，实时消息终端数据源）
    void messageLine(const nexalink::MessageLineEvent& line);

    // 日志行批量（管理 poller 100ms 聚合窗口；系统日志页数据源——引擎日志流经 GUI 通道入界面）
    void logLines(const std::vector<nexalink::LogLineEvent>& lines);

    // 服务器启动成功（运行状态指示切换「运行中」；实例卡读取配置/运行时长起算的时机）
    void serverStarted();

    // 服务器已停止（运行状态指示切换「已停止」；页面数据清空的时机）
    void serverStopped();

private:
    // 运行状态维护（start 成功置位 / stop 复位；引擎侧无公共状态查询，桥内单一来源）
    void setRunning(bool running);

    QString m_configDir;            // 配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录）
    nexalink::Engine m_engine;      // 引擎实例（独占持有；析构自动 stop 释放网络资源）
    nexalink::StartError m_lastError;  // 最近一次启动失败详情（startServer 失败后读取）
    bool m_running = false;         // 运行状态标记（仅 GUI 线程读写）
};
