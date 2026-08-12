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
#include "config/ServerConfig.h"      // server.json 加载与校验
#include "router/RuleMatcher.h"       // routes.json 加载与校验（组列表 + defaultAction + rules）
#include "session/ServerSession.h"    // ServerTcpSession / ServerUdpSession / SessionContext
#include "stats/Stats.h"              // StatsAggregator（统计聚合：快照 1s 构建与三轨推送①②③）

// 静态断言：vendored 版本须为 3.x（与 spec「nlohmann/json 单头」约定一致）
static_assert(NLOHMANN_JSON_VERSION_MAJOR >= 3, "vendored nlohmann/json 版本过低，需要 3.x");

namespace nexalink {

// 骨架阶段初始版本；后续切片完成核心功能后按里程碑递增
const char* const kEngineVersion = "0.1.0";

// 引擎私有实现：网络服务器 + 会话共享上下文 + 事件分发 + 统计聚合（对外只暴露 Engine 类，
// 保证头文件不泄漏 ZLToolKit 类型——GUI 目标仅依赖公共 API）
struct Engine::Impl {
    std::shared_ptr<SessionContext> ctx;           // 会话共享上下文（start 创建 / stop 释放）
    std::shared_ptr<EventDispatcher> dispatcher;   // 会话事件分发（订阅跨 start/stop 存活）
    std::shared_ptr<StatsAggregator> stats;        // 统计聚合器（跨 start/stop 存活；start 注入上下文）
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
}

Engine::~Engine() {
    stop();  // 析构前确保网络资源释放（幂等）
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
    // 控制区 ID 出现在规则 / 规则结构非法 → fail-fast，错误含规则位置，ticket 13）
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
        // 回滚：释放已启动的 TCP 监听（移到管理 poller 析构，避免主线程析构网络对象）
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
    // 步骤 4：清空上下文（注册表/会话表；延迟删除中的 UDP 会话仍持 ctx 引用，引用计数兜底释放）
    impl.ctx.reset();
    impl.lastError = {};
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
