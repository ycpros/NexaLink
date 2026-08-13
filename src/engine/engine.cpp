/**
 * @file engine.cpp
 * @brief 引擎公共入口实现：生命周期（启动/停止）、事件订阅、断开会话与网络服务器接线。
 *
 * @project NexaLink Server
 */

#include "engine.h"

#include <future>      // promise/future（等待服务器对象析构完成）
#include <stdexcept>   // std::exception
#include <utility>     // move

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：静态断言用（骨架阶段接入验证）

#include "Network/TcpServer.h"   // toolkit::TcpServer（TCP 监听与会话分发）
#include "Network/UdpServer.h"   // toolkit::UdpServer（UDP 监听与会话分发）
#include "Poller/EventPoller.h"  // EventPollerPool（管理 poller 与工作线程池）
#include "Util/logger.h"         // 日志宏
#include "Util/util.h"           // toolkit::exeDir（默认配置目录）

#include "config/ClientsConfig.h"     // clients.json 加载与校验（可选元数据，缺失/空允许）
#include "config/ConfigPaths.h"       // configFilePath（配置路径平台无关拼接）
#include "config/ConfigWriter.h"      // writeJsonFileAtomic（写回原语：.bak 备份 + 原子写，ticket 24）
#include "config/JsonFileLoader.h"    // loadJsonFile（updateRoutes 读取现有 routes.json——有序读入保键序）
#include "config/ServerConfig.h"      // server.json 加载与校验
#include "log/GuiLogChannel.h"        // GUI 日志通道（缓冲/限频/批量分发，ticket 18 日志页数据管道）
#include "record/PayloadRecorder.h"   // PayloadRecorder（报文记录导出——exportSnapshot 完整定义）
#include "router/RuleMatcher.h"       // routes.json 加载与校验（组列表 + defaultAction + rules）
#include "session/ServerSession.h"    // ServerTcpSession / ServerUdpSession / SessionContext
#include "stats/Stats.h"              // StatsAggregator（统计聚合：快照 1s 构建与三轨推送①②③）

// 静态断言：vendored 版本须为 3.x（与 spec「nlohmann/json 单头」约定一致）
static_assert(NLOHMANN_JSON_VERSION_MAJOR >= 3, "vendored nlohmann/json 版本过低，需要 3.x");

namespace nexalink {

// 骨架阶段初始版本；后续切片完成核心功能后按里程碑递增
const char* const kEngineVersion = "0.1.0";

// 配置日志级别字符串 → ZLToolKit 级别（log 段校验已保证取值合法，ticket 15；
// fatal 归入 Error——ZLToolKit 无 fatal 级别，fatal 语义最接近错误）
static toolkit::LogLevel logLevelFromConfig(const std::string& level) {
    if (level == "trace") {
        return toolkit::LTrace;
    }
    if (level == "debug") {
        return toolkit::LDebug;
    }
    if (level == "warn") {
        return toolkit::LWarn;
    }
    if (level == "error" || level == "fatal") {
        return toolkit::LError;
    }
    return toolkit::LInfo;
}

// 进程级日志管道（static）：GUI 日志通道与批量分发任务。设计约束（code review 发现，ticket 18
// 调试记录）——ZLToolKit Logger 通道表（std::map）非线程安全，运行期 add/del 与日志线程的
// writeChannels 遍历并发会破坏红黑树（实测 SEGFAULT）；通道挂载/卸载必须进程级一次性
//（与 ZLToolKit 约定一致：通道配置 = 启动期一次性）。多引擎实例共享同一通道（进程内唯一），
// 回调集合亦共享——单实例 GUI 与串行测试无碍；并发多实例的回调互扰由调用方保证（文档化约定）。
static std::shared_ptr<GuiLogChannel> s_logSink;  // GUI 日志通道（进程级唯一；首次 Engine 构造创建并挂载）
static bool s_logSinkAttached = false;            // 通道挂载标记（进程级一次性——运行期增删通道表不安全）
static bool s_logFlushStarted = false;            // 批量分发任务启动标记（进程级一次；任务自续期至进程退出）
static bool s_fileChannelAttached = false;        // 文件通道挂载标记（进程级一次性；级别随 start 更新）

// 引擎私有实现：网络服务器 + 会话共享上下文 + 事件分发 + 统计聚合 + 日志管道
//（对外只暴露 Engine 类，保证头文件不泄漏 ZLToolKit 类型——GUI 目标仅依赖公共 API）
struct Engine::Impl {
    std::shared_ptr<SessionContext> ctx;           // 会话共享上下文（start 创建 / stop 释放）
    std::shared_ptr<EventDispatcher> dispatcher;   // 会话事件分发（订阅跨 start/stop 存活）
    std::shared_ptr<StatsAggregator> stats;        // 统计聚合器（跨 start/stop 存活；start 注入上下文）
    std::optional<RouteConfig> routeCfg;           // 路由配置快照（start 赋值 / stop 复位；
                                                   // routeConfig() 查询数据源——GUI 路由页展示）
    toolkit::TcpServer::Ptr tcpServer;             // TCP 监听服务器（start 创建 / stop 释放）
    toolkit::UdpServer::Ptr udpServer;             // UDP 监听服务器（start 创建 / stop 释放）
    toolkit::EventPoller::DelayTask::Ptr statsTimer;  // 统计快照定时任务（1s 循环；start 创建 / stop 取消）
    StartError lastError;                          // 最近一次启动错误（start 单线程语义，无需锁）
    bool running = false;                          // 运行标记（start/stop 单线程调用方保护）
};

// 拼接配置文件错误（fileName: 三份配置共用；field 为空 = 文件级错误（不存在/JSON 语法非法），
// 省略 ": " 前缀避免 "server.json: : 原因" 双冒号）
static std::string formatConfigError(const char* fileName, const ConfigFieldError& err) {
    return std::string(fileName) + ": " + (err.field.empty() ? "" : err.field + ": ") + err.reason;
}

// 在网络线程（管理 poller）释放服务器对象并等待完成。
// ZLToolKit 惯例：server 对象在 poller 线程析构（onCreatServer 的 deleter 即 poller->async 删除）；
// lambda 捕获持强引用，任务执行完毕析构时释放对象，set_value 即代表析构已完成。
static void releaseServers(toolkit::TcpServer::Ptr tcp, toolkit::UdpServer::Ptr udp) {
    if (!tcp && !udp) {
        return;
    }
    auto poller = toolkit::EventPollerPool::Instance().getFirstPoller();
    std::promise<void> done;
    poller->async([tcp, udp, &done]() { done.set_value(); });
    done.get_future().wait();
}

Engine::Engine() : m_impl(std::make_unique<Impl>()) {
    // 事件分发器与统计聚合器独立于 start/stop 生命周期：订阅在启动前登记，停止后仍保留
    //（由 clear 显式清除；快照定时任务随 start 启动、stop 取消）
    m_impl->dispatcher = std::make_shared<EventDispatcher>();
    m_impl->stats = std::make_shared<StatsAggregator>();
    // GUI 日志通道：进程级一次性挂载全局 Logger（收编引擎日志宏输出，
    // spec：日志自定义输出继承 LogChannel）。进程级标记保证只 add 一次——运行期增删
    // 通道表与日志线程并发会破坏 ZLToolKit 通道表（code review 发现，见上 static 注释）；
    // 通道不随实例析构移除（进程退出由 Logger 静态析构/TestMain 显式清理兜底）
    if (!s_logSinkAttached) {
        s_logSinkAttached = true;
        s_logSink = std::make_shared<GuiLogChannel>();
        toolkit::Logger::Instance().add(s_logSink);
    }
}

Engine::~Engine() {
    stop();  // 析构前确保网络资源释放（幂等）
    // 注：日志通道与批量分发任务为进程级资源（static），不随实例析构移除——
    // 运行期 del/cancel 与日志线程并发不安全（ZLToolKit 通道表非线程安全），
    // 进程退出时由 Logger 静态析构/TestMain 显式清理兜底
}

// 启动服务器：加载配置 → 创建上下文 → 启动 TCP/UDP 监听；任一失败回滚并返回结构化错误
bool Engine::start(const std::string& configDir) {
    auto& impl = *m_impl;
    if (impl.running) {
        impl.lastError = {StartErrorKind::Init, "服务器已在运行"};
        return false;
    }
    // 步骤 1：加载并校验 server.json（默认 exe 同目录；configDir 覆盖，spec：--config-dir；
    // 路径经 configFilePath 平台无关拼接——跨平台纪律第 1 条，无手写分隔符）
    const std::string dir = configDir.empty() ? toolkit::exeDir() : configDir;
    ServerConfig cfg;
    if (const auto err = loadServerConfig(configFilePath(dir, "server.json"), cfg)) {
        impl.lastError = {StartErrorKind::Config, formatConfigError("server.json", *err)};
        return false;
    }
    // 步骤 2：加载并校验 routes.json（组列表注册校验数据源 + defaultAction/rules 路由配置；
    // 控制区 ID 出现在规则（含禁用规则）/ 规则结构非法 → fail-fast，错误含规则位置，ticket 13/23）
    RouteConfig routeCfg;
    if (const auto err = loadRoutesConfig(configFilePath(dir, "routes.json"), routeCfg)) {
        impl.lastError = {StartErrorKind::Config, formatConfigError("routes.json", *err)};
        return false;
    }
    // 步骤 3：加载并校验 clients.json（可选配置：缺失/空允许，非法 fail-fast——配置错误纪律；
    // 预置元数据 MVP 无消费者，仅校验承载，消费随 GUI 展示切片）
    ClientsConfig clientsCfg;
    if (const auto err = loadClientsConfig(configFilePath(dir, "clients.json"), clientsCfg)) {
        impl.lastError = {StartErrorKind::Config, formatConfigError("clients.json", *err)};
        return false;
    }
    // 步骤 4：工作线程数（ZLToolKit 池单例首次创建前生效——EventPollerPool::setPoolSize 仅设静态值，
    // 池已创建时静默不生效；多 Engine 实例/重启场景按已建池运行，框架限制）
    toolkit::EventPollerPool::setPoolSize(cfg.workerThreads);
    // 步骤 4.5：日志文件通道（log 段配置消费——logLevel/滚动参数，ticket 15 挂账接入。
    // 进程级一次性挂载（同 GUI 通道：运行期增删通道表不安全，code review 发现）；
    // 级别随每次 start 更新（setLevel 为成员赋值，非通道表操作——重启生效语义保留；
    // 与日志线程并发读写的 int 竞争在 x86 对齐读写下原子，实际无撕裂，框架约束）。
    // 目录取 ZLToolKit 默认 exe 同目录 log/；文件日志生命周期 = 进程级（不随 stop 移除——
    // 覆盖整个 GUI 会话，含配置错误排查期）
    if (!s_fileChannelAttached) {
        s_fileChannelAttached = true;
        auto fileChannel = std::make_shared<toolkit::FileChannel>("nexalink-file",
                                                                  toolkit::exeDir() + "log/",
                                                                  logLevelFromConfig(cfg.logLevel));
        fileChannel->setFileMaxSize(cfg.logFileMaxSizeMB);
        fileChannel->setFileMaxCount(cfg.logFileMaxCount);
        toolkit::Logger::Instance().add(fileChannel);
    } else if (auto fileChannel = toolkit::Logger::Instance().get("nexalink-file")) {
        fileChannel->setLevel(logLevelFromConfig(cfg.logLevel));  // 重启生效：级别随配置更新
    }
    // 步骤 4.75：路由配置快照副本先行保存（引擎侧查询数据源——GUI 消息路由页在 serverStarted
    // 后经 routeConfig() 拉取）。副本保存必须置于 move 之前：步骤 5 的 SessionContext/Router
    // 构造按值移动消费规则表（std::move(routeCfg)），若在 move 之后才取快照将得到空表
    //（ticket 23 遗留：快照赋值曾置于步骤 8.25，rules/groups 恒空——UIA 验收发现，
    // routeConfig 内容无集成测试覆盖致漏网；修复 + 快照内容断言见 ticket 24）。
    // 「失败路径不残留快照」语义不变：本步骤仅保存局部副本，写入 impl 的赋值仍在
    // 全部启动步骤成功之后（步骤 8.25 移入副本）
    const RouteConfig routeSnapshot = routeCfg;
    // 步骤 5：创建会话共享上下文（配置 + 路由配置；dispatcher/stats 跨生命周期共享，
    // 先于监听启动注入——首个会话建立前聚合器入口已可用）
    auto ctx = std::make_shared<SessionContext>(cfg, std::move(routeCfg));
    ctx->dispatcher = impl.dispatcher;
    ctx->stats = impl.stats;
    // 步骤 6：启动 TCP 监听（失败 → 端口冲突/监听失败，结构化返回）。
    // 会话创建回调（onAcceptConnection 流程内，poller 线程）：注入上下文 + 最大连接数检查 + Connected 事件
    auto tcpServer = std::make_shared<toolkit::TcpServer>();
    try {
        // backlog 1024：ZLToolKit TcpServer::start 默认值（内核未完成连接队列上限，规格未约束）
        tcpServer->start<ServerTcpSession>(cfg.tcpPort, cfg.listenAddr, 1024,
                                           [ctx](std::shared_ptr<ServerTcpSession>& session) {
                                               session->attachContext(ctx);
                                           });
    } catch (const std::exception& ex) {
        // TCP 监听失败（端口占用/地址无效）：服务器对象未完成启动，直接释放
        //（文件通道为进程级资源，不随失败回滚——启动失败日志照常落盘，便于排查）
        impl.lastError = {StartErrorKind::PortConflict, std::string("TCP 监听失败: ") + ex.what()};
        releaseServers(std::move(tcpServer), nullptr);
        return false;
    }
    // 步骤 7：启动 UDP 监听（失败 → 回滚已启动的 TCP 监听后返回失败，fail-fast）
    auto udpServer = std::make_shared<toolkit::UdpServer>();
    try {
        udpServer->start<ServerUdpSession>(cfg.udpPort, cfg.listenAddr,
                                           [ctx](std::shared_ptr<ServerUdpSession>& session) {
                                               session->attachContext(ctx);
                                           });
    } catch (const std::exception& ex) {
        // 回滚：释放已启动的 TCP 监听（移到管理 poller 析构，避免主线程析构网络对象；
        // 文件通道为进程级资源，不随失败回滚——同 TCP 失败路径）
        impl.lastError = {StartErrorKind::PortConflict, std::string("UDP 监听失败: ") + ex.what()};
        releaseServers(std::move(tcpServer), nullptr);
        return false;
    }
    impl.ctx = std::move(ctx);
    impl.tcpServer = std::move(tcpServer);
    impl.udpServer = std::move(udpServer);
    // 步骤 8：统计聚合器接入上下文（限速阈值取配置；快照构建数据源）+
    // 启动统计快照定时任务（管理 poller 1s 循环：tick 构建快照并分发订阅者，spec：快照 1s 一次）
    impl.stats->attachContext(impl.ctx.get());
    impl.statsTimer = toolkit::EventPollerPool::Instance().getFirstPoller()->doDelayTask(
        1000, [stats = impl.stats]() -> uint64_t {
            stats->tick();
            return 1000;  // 续期：每秒一次（spec：三轨推送①——统计快照 1s 一次）
        });
    // 步骤 8.5：日志批量分发定时任务（管理 poller 100ms 聚合窗口，进程级一次——任务自续期
    // 至进程退出，跨 start/stop 存活：stop 后的引擎日志（如 stopped 行）仍能分发到界面。
    // 闭包持 s_logSink 强引用，进程退出时随 poller 静态析构取消——无泄漏无悬垂）
    if (!s_logFlushStarted) {
        s_logFlushStarted = true;
        toolkit::EventPollerPool::Instance().getFirstPoller()->doDelayTask(
            100, []() -> uint64_t {
                if (s_logSink) {
                    s_logSink->flush();
                }
                return 100;  // 续期：100ms 聚合窗口（批量分发，日志页刷新 ~10Hz 合并）
            });
    }
    // 步骤 8.25：路由配置快照（引擎侧查询数据源——GUI 消息路由页在 serverStarted 后经
    // routeConfig() 拉取）。赋值置于全部启动步骤成功之后：任何失败路径（配置校验/端口
    // 监听）不残留快照，「未启动返回 nullopt」语义严格成立（code review 裁定）；
    // 快照为步骤 4.75 的副本（move 前的规则表完整快照——修复见步骤 4.75 注释）
    impl.routeCfg = routeSnapshot;
    impl.running = true;
    impl.lastError = {};
    InfoL << "NexaLink server listening on tcp " << cfg.listenAddr << ":" << cfg.tcpPort
          << ", udp " << cfg.listenAddr << ":" << cfg.udpPort;
    return true;
}

// 停止服务器：主动断开全部会话 → 服务器对象移到管理 poller 析构 → 等全部 poller 队列排空 →
// 清空上下文（幂等、可重复；stop 后可直接再次 start）
void Engine::stop() {
    auto& impl = *m_impl;
    if (!impl.running) {
        return;  // 幂等：未运行/已停止时无动作
    }
    impl.running = false;
    // 步骤 0：取消统计快照定时任务（cancel 置空强引用——到期不再执行，research：DelayTask 取消
    // 语义；已执行中的 tick 在步骤 3 的 poller 排空中完成，期间 ctx 仍有效）
    if (impl.statsTimer) {
        impl.statsTimer->cancel();
        impl.statsTimer.reset();
    }
    // 步骤 1：主动断开全部会话（广播 Disconnected 事件 + 注册表清理；直接析构服务器不会触发
    // 会话 onError，注册表会残留——须先踢再释放；命令经各会话 poller 异步执行）
    if (impl.ctx) {
        for (const auto& session : impl.ctx->snapshotSessions()) {
            session->async([session]() {
                session->safeShutdown(toolkit::SockException(toolkit::Err_shutdown, "server stopped"));
            });
        }
    }
    // 步骤 2：服务器对象移到管理 poller 线程析构（监听关闭 + 会话表清理；
    // 主 server 析构触发 cloned server 的异步析构，其任务在步骤 3 的队列排空中覆盖）
    releaseServers(std::move(impl.tcpServer), std::move(impl.udpServer));
    // 步骤 3：等待全部 poller 队列排空（会话断开命令与 cloned server 析构任务执行完；
    // UDP 会话 3s 延迟删除是框架异步任务，会话对象释放经 shared_ptr 引用计数兜底，不阻塞本函数）
    toolkit::EventPollerPool::Instance().for_each([&](const toolkit::TaskExecutor::Ptr& executor) {
        auto poller = std::static_pointer_cast<toolkit::EventPoller>(executor);
        std::promise<void> done;
        poller->async([&done]() { done.set_value(); });
        done.get_future().wait();
    });
    // 步骤 3.5：统计聚合器脱离上下文（取消竞态防御：迟到的 tick 直接早退，不再触碰上下文）
    impl.stats->detachContext();
    // 步骤 3.75：路由配置快照复位（生命周期 = 运行期——stop 后 routeConfig() 返回 nullopt，
    // GUI 路由页随之清空，与统计断开即弃同哲学）
    impl.routeCfg.reset();
    // 步骤 4：清空上下文（注册表/会话表；延迟删除中的 UDP 会话仍持 ctx 引用，引用计数兜底释放）
    impl.ctx.reset();
    impl.lastError = {};
    // 注：文件日志通道为进程级资源（不随 stop 移除——运行期增删通道表不安全，见 static 注释；
    // 文件日志覆盖整个进程会话，stop 后的日志仍落盘）
    InfoL << "NexaLink server stopped";
}

// 订阅会话事件（回调集合；跨线程安全）
void Engine::addSessionEventCallback(SessionEventCallback cb) {
    if (cb) {
        m_impl->dispatcher->add(std::move(cb));
    }
}

// 清空全部会话事件订阅（跨线程安全）
void Engine::clearSessionEventCallbacks() {
    m_impl->dispatcher->clear();
}

// 订阅统计快照（回调集合；快照 1s 一次、管理 poller 线程触发；订阅跨 start/stop 存活）
void Engine::addStatsSnapshotCallback(StatsSnapshotCallback cb) {
    m_impl->stats->addStatsCallback(std::move(cb));
}

// 清空全部统计快照订阅（跨线程安全）
void Engine::clearStatsSnapshotCallbacks() {
    m_impl->stats->clearStatsCallbacks();
}

// 订阅消息行（回调集合；限速放行后触发——超限丢弃并计数，计数随统计快照可读）
void Engine::addMessageLineCallback(MessageLineCallback cb) {
    m_impl->stats->addMessageLineCallback(std::move(cb));
}

// 清空全部消息行订阅（跨线程安全）
void Engine::clearMessageLineCallbacks() {
    m_impl->stats->clearMessageLineCallbacks();
}

// 订阅日志行（批量回调集合；跨线程安全——GUI 日志通道（进程级）挂载全局 Logger 后收编
// 全部引擎日志，100ms 聚合窗口在管理 poller 触发；订阅在 start 前后均可，stop 后保留。
// 进程级通道：多引擎实例共享回调集合——单实例 GUI 与串行测试无碍，并发多实例由调用方保证）
void Engine::addLogLineCallback(LogLineCallback cb) {
    if (cb && s_logSink) {
        s_logSink->addCallback(std::move(cb));
    }
}

// 清空全部日志行订阅（跨线程安全）
void Engine::clearLogLineCallbacks() {
    if (s_logSink) {
        s_logSink->clearCallbacks();
    }
}

// 报文记录开关状态：引擎未启动（无上下文）返回 false——缓冲随上下文释放，记录不存在
//（GUI 导出提示数据源；线程安全同 kickClient：ctx 读不持锁，start/stop 单线程调用方保护）
bool Engine::isRecordingEnabled() const {
    const auto ctx = m_impl->ctx;
    return ctx != nullptr && ctx->recorder->enabled();
}

// 路由配置快照：引擎未启动返回 nullopt（配置随 start 加载、stop 复位——生命周期 = 运行期）；
// 快照为 routeCfg 拷贝（start 时保存的解析结果，规则表已排序），GUI 路由页展示的单一数据源
std::optional<RouteConfig> Engine::routeConfig() const {
    return m_impl->routeCfg;
}

// 路由规则整体写回：读取现有文档 → ordered_json 重建 rules → 整体校验 → ConfigWriter 原子写
std::optional<ConfigFieldError> Engine::updateRoutes(const std::string& configDir,
                                                     const std::vector<RouteRule>& rules) {
    // 步骤 1：读取现有 routes.json（ordered_json 读入——groups/defaultAction/未知键及键序
    // 原样保留；文件缺失/JSON 非法 → 与启动同语义报错，不写盘）
    const std::string dir = configDir.empty() ? toolkit::exeDir() : configDir;
    const std::string path = configFilePath(dir, "routes.json");
    nlohmann::ordered_json doc;
    if (auto err = loadJsonFile(path, doc)) {
        return err;
    }
    // 步骤 2：以 ordered_json 重建 rules 数组（键序 priority/msgId/src/targets/enabled——
    // 与启动校验字段顺序一致；msgId 归一为大写 0x 前缀十六进制（parseMsgId 兼容小写输入，
    // 序列化统一大写与示例文件同形）；src 为 ANY（nullopt 或 "*"）时省略键（schema 可选）；
    // enabled=true 省略（schema 缺省 true，ticket 23——与示例文件同形，false 才显式写出）
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    for (const RouteRule& r : rules) {
        nlohmann::ordered_json item;
        item["priority"] = r.priority;
        if (r.msgId.has_value()) {
            // 大写 0x 前缀（4 位补零；与 config/routes.json 示例同形，读回 parseMsgId 兼容）
            char buf[8];
            std::snprintf(buf, sizeof(buf), "0x%04X", *r.msgId);
            item["msgId"] = buf;
        } else {
            item["msgId"] = "*";
        }
        if (r.src.has_value() && *r.src != "*") {
            item["src"] = *r.src;
        }
        item["targets"] = r.targets;
        if (!r.enabled) {
            item["enabled"] = false;
        }
        arr.push_back(std::move(item));
    }
    doc["rules"] = std::move(arr);
    // 步骤 3：复用启动同一套校验链整体校验（validateRoutesConfig——控制区 ID 豁免
    // fail-fast / msgId 格式 / 组存在性（groups 来自现有文档，未被编辑）/ 目标合法。
    // groups/defaultAction 虽未被编辑，仍随文档整体重新确认——防手改文件引入错误
    // 时保存流程不掩盖，与启动判定完全一致）
    {
        // 校验入参为普通 json（validateRoutesConfig 签名）；ordered_json → json 拷贝转换，
        // 配置文档小，拷贝成本可忽略
        const nlohmann::json plain = doc;
        RouteConfig tmp;
        if (auto err = validateRoutesConfig(plain, tmp)) {
            return err;  // 校验失败不写盘：原文件与 .bak 均未改动
        }
    }
    // 步骤 4：ConfigWriter 写回（.bak 备份 + 原子写；失败时原文件无损）
    std::string error;
    if (!writeJsonFileAtomic(path, doc, error)) {
        return ConfigFieldError{"", error};
    }
    InfoL << "routes.json updated (" << rules.size() << " rules), restart to take effect";
    return std::nullopt;
}

// 服务器配置整体写回：读现有文档更新值（键序保持）→ 复用启动校验链整体校验 → ConfigWriter 原子写
std::optional<ConfigFieldError> Engine::updateServerConfig(const std::string& configDir,
                                                           const ServerConfig& cfg) {
    const std::string dir = configDir.empty() ? toolkit::exeDir() : configDir;
    const std::string path = configFilePath(dir, "server.json");
    // 步骤 1：读取现有 server.json（ordered_json 读入——键序保持的前提：逐字段更新值后
    // 已存在键保持原位置；文件缺失/JSON 语法非法 → 从零构造规范文档——配置文件损坏时
    // 仍可经 GUI 保存修复（写回以表单值为准，免手编 JSON 承诺，ticket 25 验收）
    nlohmann::ordered_json doc;
    const bool readOk = !loadJsonFile(path, doc).has_value();
    if (!readOk) {
        doc = nlohmann::ordered_json::object();
    }
    // 步骤 2：逐字段更新值（赋值顺序 = 规范键序：与 config/server.json 全字段示例一致；
    // 已存在键保持原位置，缺失键按赋值顺序追加末尾；未知键（如手加注释字段）原样保留——
    // 写回不丢内容哲学，同 updateRoutes 的 customNote 语义）
    doc["listenAddr"] = cfg.listenAddr;
    doc["tcpPort"] = cfg.tcpPort;
    doc["udpPort"] = cfg.udpPort;
    doc["workerThreads"] = cfg.workerThreads;
    doc["maxConnections"] = cfg.maxConnections;
    doc["heartbeatIntervalSec"] = cfg.heartbeatIntervalSec;
    doc["heartbeatTimeoutSec"] = cfg.heartbeatTimeoutSec;
    doc["maxPacketBytes"] = cfg.maxPacketBytes;
    doc["crcFailureKick"] = cfg.crcFailureKick;
    doc["parseFailureKickThreshold"] = cfg.parseFailureKickThreshold;
    doc["messageLineRateLimit"] = cfg.messageLineRateLimit;
    doc["recordMessagePayload"] = cfg.recordMessagePayload;
    // log 段（嵌套对象；缺失时 operator[] 隐式创建，键序 level/fileMaxSizeMB/fileMaxCount
    // 与示例文件一致；半截段（缺滚动参数）由校验链拦截——fail-fast 不写盘）。
    // 现有 log 值类型损坏（字符串/数字/数组——如手改 "log": "info"）：先重建为对象再
    // 逐项赋值——否则 operator[] 嵌套访问非对象抛 json::type_error 未捕获（崩溃），
    // 与「配置文件损坏仍可经 GUI 保存修复」承诺相悖（加载容忍与保存修复必须对称）
    if (doc.contains("log") && !doc["log"].is_object()) {
        doc["log"] = nlohmann::ordered_json::object();
    }
    doc["log"]["level"] = cfg.logLevel;
    doc["log"]["fileMaxSizeMB"] = cfg.logFileMaxSizeMB;
    doc["log"]["fileMaxCount"] = cfg.logFileMaxCount;
    // 步骤 3：复用启动同一套校验链整体校验（validateServerConfig——loadServerConfig 拆分的
    // 纯校验函数：端口范围/线程数/布尔/整数/断线阈值 ≥ 心跳周期/日志级别枚举。
    // 与 updateRoutes 同语义：保存判定与启动判定完全一致——手改文件引入的错误在保存时
    // 不掩盖；校验失败不写盘：原文件与 .bak 均未改动）
    {
        // 校验入参为普通 json（validateServerConfig 签名）；ordered_json → json 拷贝转换，
        // 配置文档小，拷贝成本可忽略
        const nlohmann::json plain = doc;
        ServerConfig tmp;
        if (auto err = validateServerConfig(plain, tmp)) {
            return err;  // 校验失败不写盘：原文件与 .bak 均未改动
        }
    }
    // 步骤 4：ConfigWriter 写回（.bak 备份 + 原子写；失败时原文件无损）
    std::string error;
    if (!writeJsonFileAtomic(path, doc, error)) {
        return ConfigFieldError{"", error};
    }
    InfoL << "server.json updated, restart to take effect";
    return std::nullopt;
}

// 报文记录导出：未启动/无订阅 → 空快照回调；否则锁内拷贝过滤快照后在调用线程同步回调
//（回调式返回，spec：按过滤条件取环形缓冲快照——GUI 格式化写文件；回调不持引擎锁——
// 快照为独立拷贝，锁在 exportSnapshot 返回前已释放）
void Engine::exportRecordings(const RecordFilter& filter, RecordExportCallback cb) {
    if (!cb) {
        return;  // 无回调无动作（调用方约定）
    }
    const auto ctx = m_impl->ctx;
    if (!ctx) {
        cb(std::vector<RecordedMessage>{});  // 未启动：无缓冲（停止后记录随上下文释放，生命周期 = 运行期）
        return;
    }
    cb(ctx->recorder->exportSnapshot(filter));
}

// 按客户端 ID 断开会话：注册表定位句柄 → 会话表定位对象 → 事件循环投递到会话 poller 执行
void Engine::kickClient(const std::string& clientId) {
    const auto ctx = m_impl->ctx;
    if (!ctx) {
        return;  // 未启动：无会话可断
    }
    const auto handle = ctx->registry.findClient(clientId);
    if (!handle) {
        return;  // 会话不存在或未注册：静默忽略
    }
    const auto session = ctx->findSession(*handle);
    if (!session) {
        return;  // 竞态窗口内会话已断开：静默忽略
    }
    // 发送纪律：跨线程命令一律经事件循环投递（spec）；闭包持强引用保证任务执行时会话存活
    session->async([session]() {
        session->shutdown(toolkit::SockException(toolkit::Err_other, "kicked by admin"));
    });
}

// 最近一次启动失败详情（start 单线程语义，无需锁）
const StartError& Engine::lastStartError() const {
    return m_impl->lastError;
}

}  // namespace nexalink
