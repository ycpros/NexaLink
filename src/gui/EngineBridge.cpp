/**
 * @file EngineBridge.cpp
 * @brief 引擎桥实现：回调 → 信号转发（queued）+ 命令转发引擎 API。
 *
 * @project NexaLink Server
 */

#include "EngineBridge.h"

#include <QMetaType>  // qRegisterMetaType（queued 信号参数类型注册）

EngineBridge::EngineBridge(const QString& configDir, QObject* parent)
    : QObject(parent), m_configDir(configDir) {
    // 元类型运行期注册：须在第一次 connect（queued 信号投递）之前完成——
    // 本构造在 MainWindow 接线 connect 之前执行（research 4.2：缺省运行时错误）
    qRegisterMetaType<nexalink::SessionEvent>();
    qRegisterMetaType<nexalink::StatsSnapshot>();
    qRegisterMetaType<nexalink::MessageLineEvent>();
    qRegisterMetaType<nexalink::LogLineEvent>();
    // 批量日志行（std::vector 内建元类型：元素已注册，queued 投递按元素拷贝构造 vector 副本）
    qRegisterMetaType<std::vector<nexalink::LogLineEvent>>();

    // 引擎事件订阅：回调在引擎内部线程触发，函数体仅发信号（Qt 跨线程 AutoConnection
    // 自动转 queued 投递 GUI 线程；回调快速返回，不阻塞 poller——engine.h 线程安全语义）。
    // 注意：信号参数为 const 引用，queued 投递时按已注册元类型拷贝副本，线程安全
    m_engine.addSessionEventCallback([this](const nexalink::SessionEvent& ev) {
        emit sessionEvent(ev);
    });
    m_engine.addStatsSnapshotCallback([this](const nexalink::StatsSnapshot& snap) {
        emit statsSnapshot(snap);
    });
    m_engine.addMessageLineCallback([this](const nexalink::MessageLineEvent& line) {
        emit messageLine(line);
    });
    m_engine.addLogLineCallback([this](const std::vector<nexalink::LogLineEvent>& lines) {
        emit logLines(lines);
    });
}

EngineBridge::~EngineBridge() {
    // GUI 关闭时序：先清空引擎事件订阅（回调不再触发），Engine 成员析构自动 stop
    //（幂等；网络资源在 GUI 线程析构路径释放——Engine 已按此设计）
    m_engine.clearSessionEventCallbacks();
    m_engine.clearStatsSnapshotCallbacks();
    m_engine.clearMessageLineCallbacks();
    m_engine.clearLogLineCallbacks();
}

bool EngineBridge::startServer() {
    // 启动：配置目录（--config-dir 覆盖；空 = 缺省 exe 同目录——Engine::start 语义）。
    // 引擎 API 任意线程可调（engine.h），GUI 线程直接调用即可；失败详情结构化返回
    //（配置错误/端口冲突/初始化失败——启动失败分级对话框数据源，ticket 04 定案）
    if (!m_engine.start(m_configDir.toStdString())) {
        m_lastError = m_engine.lastStartError();
        return false;
    }
    m_lastError = {};  // 启动成功：复位失败详情（engine.h：成功后重置为 None）
    setRunning(true);
    emit serverStarted();
    return true;
}

void EngineBridge::stopServer() {
    m_engine.stop();  // 幂等（未运行无动作）；同步等待网络资源释放后返回
    setRunning(false);
    emit serverStopped();
}

void EngineBridge::kickClient(const QString& clientId) {
    m_engine.kickClient(clientId.toStdString());
}

// 报文记录导出（GUI 线程调用；引擎在调用线程同步回调——快照为锁内拷贝，可直接触碰 Qt 组件。
// 回调式返回：GUI 侧传 lambda 捕获页面上下文格式化写文件）
void EngineBridge::exportRecordings(const nexalink::RecordFilter& filter,
                                    nexalink::Engine::RecordExportCallback cb) {
    m_engine.exportRecordings(filter, std::move(cb));
}

// 报文记录开关查询（引擎侧单一数据源；未启动返回 false——缓冲恒空）
bool EngineBridge::isRecordingEnabled() const {
    return m_engine.isRecordingEnabled();
}

// 路由配置快照查询（引擎侧单一数据源；未启动返回 nullopt——配置生命周期 = 运行期，
// 消息路由页 serverStarted 后拉取，页面只读展示）
std::optional<nexalink::RouteConfig> EngineBridge::routeConfig() const {
    return m_engine.routeConfig();
}

// 路由规则保存：经引擎 API 校验 + 写回（GUI 线程调用；失败返回定位错误——页面弹框数据源。
// 引擎侧封装（updateRoutes）已保证：校验复用启动校验链、失败不写盘、.bak 备份 + 原子写）
std::optional<nexalink::ConfigFieldError> EngineBridge::saveRouteRules(
    const std::vector<nexalink::RouteRule>& rules) {
    return m_engine.updateRoutes(m_configDir.toStdString(), rules);
}

// 服务器配置保存：经引擎 API 校验 + 写回（GUI 线程调用；失败返回定位错误——页面弹框 +
// 表单标红数据源。引擎侧封装（updateServerConfig）已保证：校验复用启动校验链
//（validateServerConfig）、失败不写盘、.bak 备份 + 原子写、损坏文件从零构造）
std::optional<nexalink::ConfigFieldError> EngineBridge::saveServerConfig(
    const nexalink::ServerConfig& cfg) {
    return m_engine.updateServerConfig(m_configDir.toStdString(), cfg);
}

bool EngineBridge::isRunning() const {
    return m_running;
}

const nexalink::StartError& EngineBridge::lastStartError() const {
    return m_lastError;
}

void EngineBridge::setRunning(bool running) {
    m_running = running;
}
