/**
 * @file ServerSession.h
 * @brief 会话层：ZLToolKit Session 子类（TCP/UDP）、会话共享上下文与事件分发。
 *
 * 职责边界：本模块承载网络会话的协议处理（组帧/解析/控制消息/心跳/错误报告/异常边界）与
 * 引擎级共享状态（注册表/会话表/事件回调）；不包含路由（ticket 13）、统计（ticket 14）与
 * 配置校验（config/ServerConfig）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <atomic>
#include <chrono>  // std::chrono::steady_clock::time_point（处理延迟计时起点类型）
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Network/Session.h"    // toolkit::Session（ZLToolKit 会话基类）
#include "Poller/EventPoller.h"  // toolkit::DelayTask（心跳超时窗口任务）
#include "Util/util.h"           // toolkit::ObjectStatistic（会话对象计数成员）

#include "engine.h"                         // SessionEvent / Engine::SessionEventCallback
#include "config/ServerConfig.h"            // ServerConfig
#include "protocol/FrameAssembler.h"        // FrameAssembler（TCP 组帧器）
#include "protocol/FrameCodec.h"            // Frame / FrameStatus / kFrameProtocolVersion
#include "router/RuleMatcher.h"             // RouteConfig（路由配置，构造注入）
#include "session/SessionRegistry.h"        // SessionRegistry / SessionHandle
#include "stats/Stats.h"                    // SessionStats（会话级统计）/ StatsAggregator（前置声明用）

namespace nexalink {

class Router;             // 前置声明：SessionContext 持有执行器成员，完整定义在 ServerSession.cpp 使用
class StatsAggregator;    // 前置声明：SessionContext 持有聚合器成员（ticket 14 统计层；定义在 stats/Stats.h）
class PayloadRecorder;    // 前置声明：SessionContext 持有报文记录器（ticket 22；定义在 record/PayloadRecorder.h）
class ServerSessionBase;  // 前置声明：会话表（弱引用成员）与定位/快照函数签名使用

// 会话共享上下文：引擎级状态，会话与引擎实现共同持有（shared_ptr；Engine::start 创建，stop 释放）。
// 线程安全：config 构造后只读；registry 内嵌互斥锁（多 poller 并发访问）；
// 会话表（sessions）由 sessionMutex 保护；事件分发经 EventDispatcher（独立锁）；
// router 由会话 poller 线程（路由发起方）访问，投递经目标会话 async 跨线程安全。
struct SessionContext {
    // 构造。cfg: server.json 解析结果；routeCfg: routes.json 解析结果
    //（groups 注册校验数据源 + defaultAction/rules 路由配置；Router 随上下文创建）。
    // 析构显式声明：unique_ptr<Router> 成员在 ServerSession.cpp（Router 完整定义处）析构
    SessionContext(ServerConfig cfg, RouteConfig routeCfg);
    ~SessionContext();

    ServerConfig config;                                  // 服务器运行配置（构造后只读）
    SessionRegistry registry;                             // 注册状态机（内部互斥锁，跨 poller 安全）
    std::unique_ptr<Router> router;                       // 路由执行器（构造创建；投递定位会话）
    std::shared_ptr<class EventDispatcher> dispatcher;    // 会话事件分发（Engine 订阅/会话触发，跨线程）
    std::shared_ptr<StatsAggregator> stats;               // 统计聚合器（Engine::start 注入；会话上报 + 快照数据源）
    std::shared_ptr<PayloadRecorder> recorder;            // 报文记录器（构造创建；开关取配置，导出 API 数据源，
                                                          // ticket 22——会话层记录接入 + Engine::exportRecordings 消费）

    // 当前连接数（TCP 连接 + UDP peer 会话；ObjectStatistic 对象计数，原子跨线程读——
    // 快照构建线程取数；含未注册会话，与监听端口上的活跃连接一致）
    size_t tcpSessionCount() const;
    size_t udpSessionCount() const;

    // 分配会话句柄（会话 attachContext 时调用；原子自增，从 1 开始，同一进程内唯一）
    SessionHandle allocateHandle();

    // 注册/注销会话表（attachContext 注册；onError/析构注销）
    void addSession(SessionHandle handle, const std::weak_ptr<ServerSessionBase>& session);
    void removeSessionEntry(SessionHandle handle);

    // 按句柄定位会话对象（断开会话命令用；弱引用 lock，已断开返回 nullptr）
    std::shared_ptr<ServerSessionBase> findSession(SessionHandle handle) const;

    // 会话表快照（Engine::stop 主动断开全部会话用；锁内拷贝锁外使用）
    std::vector<std::shared_ptr<ServerSessionBase>> snapshotSessions() const;

private:
    mutable std::mutex m_sessionMutex;                                        // 保护 sessions（多 poller 并发注册/移除）
    std::unordered_map<SessionHandle, std::weak_ptr<ServerSessionBase>> m_sessions;  // 会话句柄 → 会话弱引用
    std::atomic<SessionHandle> m_nextHandle{1};                               // 会话句柄分配源
};

// 会话事件分发器：回调集合 + 互斥锁（Engine 订阅 / 会话 poller 触发，跨线程安全）。
// 分发语义：锁内拷贝回调列表、锁外逐个调用（回调注册/反注册不阻塞触发线程；回调抛异常捕获并 WARN，
// 事件观察者不得破坏引擎）；回调在触发线程（会话 poller）同步执行，GUI 侧自行转 Qt 信号。
class EventDispatcher {
public:
    // 订阅（Engine::addSessionEventCallback；任意线程；重复订阅则多次回调）
    void add(const Engine::SessionEventCallback& cb);
    // 清空全部订阅（Engine::clearSessionEventCallbacks / stop；任意线程）
    void clear();
    // 分发（会话 poller 线程调用）。
    // 命名不用 emit：与 Qt 的 emit 宏关键字同名会在同时包含 Qt 头与 ServerSession.h 的
    // 编译单元中宏展开破坏本声明（code review 标准轴）；dispatch 无冲突
    void dispatch(const SessionEvent& ev);

private:
    mutable std::mutex m_mutex;                          // 保护 m_callbacks
    std::vector<Engine::SessionEventCallback> m_callbacks;  // 回调集合（订阅顺序调用）
};

// ServerSessionBase 是 TCP/UDP 会话的共享基类（ZLToolKit Session 子类），承载协议处理全流程：
// 完整帧分发（注册/心跳/业务占位）、注册状态机接线、心跳滚动检测（WARN 限频 + 超时断开）、
// 解析失败升级断开、最大连接数拒绝（错误码 4）、onRecv 统一异常边界与发送纪律。
// 线程安全：会话实例仅在其所属 poller 线程访问（onRecv/onManager/onError/attachContext 均在
// poller 线程回调，发送不跨线程）；共享状态（注册表/会话表/事件）经 SessionContext 的锁保护；
// 跨线程命令（踢旧会话/引擎踢出）一律经会话 async 投递到目标 poller 执行（spec：发送纪律）。
// 收包路径差异（TCP 组帧 / UDP 单 datagram）由子类 onRecv 实现，完整帧统一走 handleFrame。
class ServerSessionBase : public toolkit::Session {
public:
    // 会话句柄（分配于 attachContext；注册状态机与引擎会话表共用同一标识）
    SessionHandle handle() const { return m_handle; }

    // 注入共享上下文（TcpServer/UdpServer::start 的会话创建回调中调用，poller 线程）：
    // 分配句柄 → 注册会话表 → 心跳基线 → 最大连接数检查（错误码 4 拒连）→ Connected 事件。
    virtual void attachContext(std::shared_ptr<SessionContext> ctx);

    // 会话断开（对端关闭 / 心跳超时 / 解析失败升级 / 超限拒绝 / 引擎踢出 / 服务器停止）：
    // 清理注册身份与会话表，广播会话事件（ticket 14 统计层接线前的生命周期收口）
    void onError(const toolkit::SockException& err) override;

    // 服务器 2s 周期扫描：心跳 WARN（限频）+ 兜底超时断开（UDP 会话回收依赖此路径；
    // doDelayTask 精确窗口为主，此处兜底保证窗口任务失效时超时会话仍被回收）
    void onManager() override;

    // 路由投递（Router 经目标会话 async 投递后在目标 poller 线程调用）：编码并发送一帧。
    // 帧字段原样转发（msgId/seq/payload）；发送纪律同 sendFrame——仅限 poller 线程执行
    //（spec：发送一律在 poller 线程执行，跨线程 send 不安全）
    void deliverFrame(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload);

    // 会话统计访问（统计快照构建线程读取；累计计数器为原子成员，跨线程安全）
    const SessionStats& stats() const { return m_stats; }

    // 会话协议名（"TCP"/"UDP"；ticket 18 客户端管理页协议列数据源——
    // 快照行/会话事件共用，子类 override（UDP 返回 "UDP"，基类恒 "TCP"））
    virtual const char* protocolName() const { return "TCP"; }

protected:
    // 构造。sock: 网络套接字（ZLToolKit 会话模板要求该签名）。
    // 上下文经 attachContext 注入（构造时配置尚不可得，如最大包长注入组帧器）
    explicit ServerSessionBase(const toolkit::Socket::Ptr& sock);

    ~ServerSessionBase() override;

    // 完整帧处理（TCP 组帧 / UDP datagram 解析出完整帧后的统一入口）：
    // 帧版本检查 → 控制消息分流（注册/心跳）→ 业务消息资格裁定（错误码 5/6）→ 路由接线（ticket 13）。
    // latencyStart: 帧解析完成时刻（子类 onRecv 解码成功后起表；仅业务消息路径结算——
    // spec：处理延迟 = 解析→路由完成处单调时钟计时，含帧解码与 CRC 校验）
    void handleFrame(const Frame& frame, std::chrono::steady_clock::time_point latencyStart);

    // 帧结构解析失败（魔数/CRC/长度超限）：丢弃 + 计数 + WARN 限频；连续 N 次升级断开。
    // CRC 失败受开关约束：默认关 = 不计入升级计数（无线/干扰环境偶发 CRC 错误不断连，仅丢弃 + 限频 WARN）
    void handleParseFailure(FrameStatus st);

    // 载荷结构非法（ProtocolException，错误码 5）：丢弃 + 计数 + WARN（升级计数与三类解析失败同级，
    // 裁定：防坏客户端占坑意图一致，见 ticket 12 备注）；不向上抛（spec 异常纪律）
    void handleProtocolException(const ProtocolException& ex);

    // 内部错误（错误码 7 语义）：丢弃 + 计数 + WARN，不断开
    // （bad_alloc 等资源压力下断开会加剧问题；spec：bad_alloc 按协议错误处理）
    void handleInternalError(const std::string& detail);

    // 发送一帧（编码 + 入发送队列）。发送纪律：仅限 poller 线程调用（onRecv/onManager/attachContext
    // 上下文）；ZLToolKit 默认 enable_mutex=false，跨线程 send 不安全（spec：发送一律在 poller 线程执行）
    void sendFrame(uint16_t msgId, uint32_t seq, std::string_view payload);
    // 重载：载荷为控制消息编码产物（std::vector<uint8_t>；内部转 string_view 复用主实现）
    void sendFrame(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload);

    // 发送错误报告（0x0005；仅身份类错误回报告——错误码 6 未注册拒绝，spec 明确；
    // 格式类错误只丢弃不回报，防坏客户端触发回包风暴放大）
    void sendErrorReport(ErrorCode code, const std::string& desc);

    // 心跳超时断开（双触发路径幂等：onManager 兜底 / doDelayTask 窗口）：标记 + 线程安全断开
    void onHeartbeatTimeout();

    // 距最近一次心跳的毫秒数（超时判定用）
    uint64_t heartbeatElapsedMs() const;

    // 心跳断线阈值（毫秒，heartbeatTimeoutSec 换算；onManager/doDelayTask 窗口共用，单一来源）
    uint64_t heartbeatTimeoutMs() const;

    // 解析失败升级断开（连续失败达阈值 → 断开；三类解析失败与载荷结构异常共用，
    // 成功一帧清零由 onRecv 路径保证）
    void kickOnParseFailureThreshold();

    // 上报 SYS 系统事件行（ticket 21：解析失败/CRC 错误/载荷结构非法经消息行通道
    // 接线——原只有 Router 业务消息行；方向 SYS、sourceClientId 取会话注册身份、
    // hex 为空（失败帧字节不可得，TCP 组帧失败字节已消费——不跨路径造假数据））
    void reportSysLine(const std::string& detail);

    // 广播会话事件（Connected/Registered 用；clientId 经注册表查询，未注册为空）。
    // 注意：断开事件（Disconnected/HeartbeatTimeout）在 onError 内联构造——注册表清理后
    // clientId 已不可查，须先快照，不走本函数（见 onError 实现）
    void emitEvent(SessionEventType type, std::string reason);

    std::shared_ptr<SessionContext> m_ctx;   // 共享上下文（attachContext 注入；析构前恒有效）
    SessionHandle m_handle = 0;              // 会话句柄（attachContext 分配；0 = 未注入）
    uint64_t m_parseFailCount = 0;           // 连续解析失败计数（子类 onRecv 清零；成功一帧清零）
    SessionStats m_stats;                    // 会话统计（rx/tx 字节与消息数累计；本 poller 线程写入，
                                             // 快照线程跨线程读——原子成员，spec：自研计数器）

private:
    // 注册请求处理：解码 → 状态机裁定 → 注册应答 → 踢旧 → Registered 事件
    void handleRegRequest(const Frame& frame);
    // 心跳处理：刷新时间戳 → 重排精确超时窗口（doDelayTask）→ 心跳应答（回显 + 服务器时间戳）
    void handleHeartbeat(const Frame& frame);
    // 拒绝路径（错误码 5/6）：丢弃 + 计数 + WARN；错误码 6 另回错误报告，不断开
    void handleReject(ErrorCode code);
    // 限频 WARN：同会话 1 秒窗口内至多打印一条（防日志风暴；spec：WARN 限频）
    void warnLimited(const char* what, uint64_t count);
    // 投递断开会话命令（踢旧/引擎踢出共用）：定位会话后经事件循环投递到其 poller 线程执行
    void kickHandle(SessionHandle handle, const std::string& reason);

    bool m_heartbeatWarned = false;              // 本心跳周期是否已 WARN（限频；收到心跳复位）
    bool m_heartbeatTimeoutKicked = false;       // 心跳超时断开标记（onError 事件分类用，幂等保护）
    bool m_rejected = false;                     // 超限拒绝标记（错误码 4 已回，不再处理任何帧/事件）
    toolkit::EventPoller::DelayTask::Ptr m_heartbeatTimer;  // 心跳超时精确窗口任务（doDelayTask；心跳刷新时取消重排）
    uint64_t m_lastWarnTs = 0;                   // 最近一条限频 WARN 时间戳（1s 窗口）
    uint64_t m_crcFailCount = 0;                 // CRC 失败累计计数（开关关时不参与升级；ticket 14 统计导出）
    uint64_t m_rejectCount = 0;                  // 未注册拒绝计数（错误码 6；ticket 14 统计导出）
    uint64_t m_formatErrorCount = 0;             // 格式类拒绝计数（保留 ID 错误码 5；ticket 14 统计导出）
    uint64_t m_versionDropCount = 0;             // 帧版本不符丢弃计数（ticket 14 统计导出）
    uint64_t m_internalErrorCount = 0;           // 内部错误计数（ticket 14 统计导出）
};

// ServerTcpSession：TCP 会话（半包/粘包组帧路径）。
// 线程安全：同 ServerSessionBase——实例仅在其所属 poller 线程访问。
class ServerTcpSession : public ServerSessionBase {
public:
    explicit ServerTcpSession(const toolkit::Socket::Ptr& sock);
    ~ServerTcpSession() override;

    // 注入上下文：先按配置的最大包长构建组帧器，再走基类注入（构造时配置尚不可得）
    void attachContext(std::shared_ptr<SessionContext> ctx) override;

    // TCP 收包入口：组帧器重组半包/粘包 → 逐帧分发；onRecv 统一异常边界（spec：解析/处理异常不向上抛）
    void onRecv(const toolkit::Buffer::Ptr& buf) override;

private:
    std::unique_ptr<FrameAssembler> m_assembler;  // 组帧器（attachContext 按 maxPacketBytes 构建）
    toolkit::ObjectStatistic<ServerTcpSession> m_statistic;  // 对象计数（构造 +1 析构 -1，最大连接数判定用）
};

// ServerUdpSession：UDP 会话（单 datagram 即一帧，同一解析器 decodeDatagram）。
// 线程安全：同 ServerSessionBase。
class ServerUdpSession : public ServerSessionBase {
public:
    explicit ServerUdpSession(const toolkit::Socket::Ptr& sock);
    ~ServerUdpSession() override;

    // 会话协议名（快照行/会话事件协议列；UDP 覆写，基类恒 "TCP"）
    const char* protocolName() const override { return "UDP"; }

    // UDP 收包入口：datagram 解析 → 分发；统一异常边界同 TCP
    void onRecv(const toolkit::Buffer::Ptr& buf) override;

private:
    toolkit::ObjectStatistic<ServerUdpSession> m_statistic;  // 对象计数（构造 +1 析构 -1，最大连接数判定用）
};

}  // namespace nexalink
