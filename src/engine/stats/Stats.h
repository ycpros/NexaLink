/**
 * @file Stats.h
 * @brief 统计层：会话级累计计数器、全局聚合器（延迟窗口/消息行限速/1s 快照构建与分发）。
 *
 * 职责边界：本模块承载 spec「统计层」全部内容——自研计数器（不用 ZLToolKit SpeedStatistic）、
 * 全局累计计数、引擎处理延迟窗口、消息行限速与三轨推送的统计快照/消息行分发；
 * 不含会话事件分发（session/EventDispatcher）与网络收发（session/ServerSession）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "engine.h"  // StatsSnapshot / SessionStatsRow / MessageLineEvent / Engine 回调类型

namespace nexalink {

struct SessionContext;  // 前置声明：tick 遍历会话表/注册表/路由计数（定义在 session/ServerSession.h）。
                        // 声明用 struct 与 ServerSession.h 定义保持一致（MSVC C4099 风格警告）

// 会话级累计统计（每会话一份；写入仅在本会话 poller 线程，快照构建线程跨线程读——
// 原子成员保证无数据竞争；spec：自研计数器，仅在线会话，断开即弃）。
// connectedAtMs/lastHeartbeatMs（ticket 18 扩展）：心跳时间戳原为会话普通成员，快照线程
// 新增读取后改原子——poller 线程写（attachContext/心跳）、快照线程读（tick），
// 原子成员统一统计数据的跨线程访问语义（时钟 = 服务器毫秒时钟 getCurrentMillisecond）
struct SessionStats {
    std::atomic<uint64_t> rxBytes{0};  // 接收字节累计（TCP 为组帧前原始读量 / UDP 为 datagram 量）
    std::atomic<uint64_t> rxMsgs{0};   // 接收消息累计（解析成功帧数：控制 + 业务）
    std::atomic<uint64_t> txBytes{0};  // 发送字节累计（完整线上帧字节数）
    std::atomic<uint64_t> txMsgs{0};   // 发送消息累计（发送帧数）
    std::atomic<uint64_t> connectedAtMs{0};    // 会话建立时刻（服务器毫秒时钟；attachContext 记录）
    std::atomic<uint64_t> lastHeartbeatMs{0};  // 最近心跳到达时刻（服务器毫秒时钟；连接建立时起算，心跳刷新）
};

// StatsAggregator 是统计层核心：全局聚合（在线数/速率/心跳超时/解析失败/路由丢弃）、
// 引擎处理延迟 1s 窗口（平均/最大）、消息行限速（默认 100 条/s，超限丢弃 + 计数，阈值可配）、
// 统计快照每秒构建并分发订阅者（spec：三轨推送①③）。
// 线程安全：会话 poller 线程并发上报（onLatency/onParseFailure/onHeartbeatTimeout/onMessageLine），
// 快照构建在管理 poller 1s 定时（tick 间无并发）；全局累计为原子，窗口/回调集合有锁保护，
// 分发一律锁外执行（回调不得持引擎锁运行）。
class StatsAggregator {
public:
    // 注入会话共享上下文（Engine::start 调用；限速阈值取配置，快照构建数据源，
    // 并重置快照窗口状态——重启生效：prev 差值不跨越停机时长，首帧快照无速率）。
    // 线程安全：start/stop 主线程调用，与快照定时任务串行，无需锁
    void attachContext(SessionContext* ctx);

    // 脱离上下文（Engine::stop 调用；快照定时任务取消竞态的防御——迟到的 tick 直接早退）
    void detachContext();

    // 上报业务消息处理延迟（会话 poller 线程；route() 返回后调用）。
    // latencyUs: 解析→路由完成处的单调时钟计时（微秒，spec：与心跳 RTT 独立）
    void onLatency(uint64_t latencyUs);

    // 上报帧解析失败（会话 poller 线程；三类结构失败 + 载荷结构非法均计入，累计计数）
    void onParseFailure();

    // 上报心跳超时断开（会话 poller 线程；每次超时断开 +1，累计计数）
    void onHeartbeatTimeout();

    // 上报消息行（会话 poller 线程；1s 滚动窗口限速——放行经回调分发/超限丢弃 + 计数。
    // 窗口语义：首个事件建立起点，满 1s 重开（跨边界突发至多放行 2× 阈值；spec 只约束
    // 100 条/s 量级——消息行限速默认 100 条/s，超限丢弃 + 计数，阈值 server.json 可配）
    void onMessageLine(const MessageLineEvent& line);

    // 订阅统计快照（Engine::addStatsSnapshotCallback 包装；任意线程）
    void addStatsCallback(Engine::StatsSnapshotCallback cb);

    // 清空统计快照订阅（任意线程）
    void clearStatsCallbacks();

    // 订阅消息行（Engine::addMessageLineCallback 包装；任意线程）
    void addMessageLineCallback(Engine::MessageLineCallback cb);

    // 清空消息行订阅（任意线程）
    void clearMessageLineCallbacks();

    // 快照构建（管理 poller 1s 定时调用；tick 间无并发）：
    // 会话累计差值 → 逐会话速率/行 → 全局聚合 → 延迟窗口 → 路由计数 → 组包分发订阅者
    void tick();

private:
    // 上一快照的会话累计值（速率差值计算源；会话断开即移除条目——统计生命周期：断开即弃）
    struct PrevValues {
        uint64_t rxBytes = 0;  // 上一快照的接收字节累计
        uint64_t txBytes = 0;  // 上一快照的发送字节累计
        uint64_t rxMsgs = 0;   // 上一快照的接收消息累计
        uint64_t txMsgs = 0;   // 上一快照的发送消息累计
    };

    // 分发统计快照（锁内拷贝回调列表、锁外逐个调用；回调抛异常捕获 + WARN——观察者不得破坏引擎）
    void dispatchStats(const StatsSnapshot& snap);
    // 分发消息行（同上语义；限速判定在锁内完成，分发锁外执行——回调不得持引擎锁运行）
    void dispatchMessageLine(const MessageLineEvent& line);

    SessionContext* m_ctx = nullptr;  // 会话共享上下文（非拥有；start 注入 / stop 脱离，管理流程串行）

    // 快照窗口状态（仅 tick 线程访问，tick 间无并发）
    uint64_t m_lastTickMs = 0;                    // 上一快照时间戳（速率窗口时长计算；0 = 首帧无速率）
    uint64_t m_prevMessagesIn = 0;                // 上一快照的路由进入累计（吞吐差值计算源）
    std::unordered_map<uint64_t, PrevValues> m_prevByHandle;  // 会话句柄 → 上一快照累计值

    mutable std::mutex m_latencyMutex;  // 保护延迟窗口（多会话 poller 上报，快照读取并复位）
    uint64_t m_latencySumUs = 0;        // 窗口内延迟和（微秒；快照后复位）
    uint64_t m_latencyMaxUs = 0;        // 窗口内延迟最大（快照后复位）
    uint64_t m_latencyCount = 0;        // 窗口内延迟样本数（快照后复位；0 = 无样本）

    std::atomic<uint64_t> m_heartbeatTimeouts{0};  // 心跳超时断开累计（多 poller 上报）
    std::atomic<uint64_t> m_parseFailures{0};      // 帧解析失败累计（多 poller 上报）

    mutable std::mutex m_lineMutex;  // 保护消息行限速窗口与计数（多 poller 上报，快照读取）
    uint32_t m_lineRateLimit = 100;  // 消息行限速阈值（条/秒；attachContext 取配置，默认 100）
    uint64_t m_lineWindowStartMs = 0;  // 当前限速窗口起点（1s 滚动窗口，首个事件惰性建立）
    uint64_t m_lineWindowCount = 0;    // 当前窗口已放行数
    uint64_t m_lineSent = 0;           // 消息行放行累计（快照导出）
    uint64_t m_lineDropped = 0;        // 消息行限速丢弃累计（快照导出，「已丢弃 N 条」）

    mutable std::mutex m_cbMutex;  // 保护两类回调集合（订阅任意线程 / 分发引擎线程）
    std::vector<Engine::StatsSnapshotCallback> m_statsCallbacks;  // 统计快照订阅
    std::vector<Engine::MessageLineCallback> m_lineCallbacks;     // 消息行订阅
};

}  // namespace nexalink
