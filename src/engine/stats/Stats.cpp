/**
 * @file Stats.cpp
 * @brief 统计层实现：全局聚合、延迟窗口、消息行限速与 1s 快照构建分发。
 *
 * @project NexaLink Server
 */

#include "Stats.h"

#include <unordered_set>  // std::unordered_set（tick 清理已断开句柄）
#include <utility>        // move

#include "Util/logger.h"  // 日志宏（WarnL：回调异常保护）
#include "Util/util.h"    // toolkit::getCurrentMillisecond（限速窗口/快照时间戳）

#include "router/Router.h"          // Router::Counters（快照路由计数数据源）
#include "session/ServerSession.h"  // SessionContext（tick 遍历会话表/注册表）+ ServerSessionBase::stats()

namespace nexalink {

// 注入会话共享上下文：记录指针 + 取配置的消息行限速阈值 + 重置快照窗口状态。
// 窗口重置（重启生效）：首帧快照无速率、prev 差值不跨越停机时长（m_prevMessagesIn/m_prevByHandle 清零）
void StatsAggregator::attachContext(SessionContext* ctx) {
    m_ctx = ctx;
    m_lineRateLimit = ctx->config.messageLineRateLimit;
    m_lastTickMs = 0;
    m_prevMessagesIn = 0;
    m_prevByHandle.clear();
}

// 脱离上下文（stop 流程调用；迟到的快照定时任务早退——防御取消竞态）
void StatsAggregator::detachContext() {
    m_ctx = nullptr;
}

// 上报业务消息处理延迟：累加进 1s 窗口（快照读取并复位；多 poller 并发，锁保护）
void StatsAggregator::onLatency(uint64_t latencyUs) {
    std::lock_guard<std::mutex> lock(m_latencyMutex);
    m_latencySumUs += latencyUs;
    if (latencyUs > m_latencyMaxUs) {
        m_latencyMaxUs = latencyUs;
    }
    ++m_latencyCount;
}

// 上报帧解析失败（累计计数，原子递增——多 poller 并发）
void StatsAggregator::onParseFailure() {
    ++m_parseFailures;
}

// 上报心跳超时断开（累计计数，原子递增）
void StatsAggregator::onHeartbeatTimeout() {
    ++m_heartbeatTimeouts;
}

// 消息行上报：1s 滑动窗口限速——窗口内放行数低于阈值则分发，否则丢弃 + 计数。
// 限速判定在锁内完成（多 poller 并发上报）；分发锁外执行（回调不得持引擎锁运行）
void StatsAggregator::onMessageLine(const MessageLineEvent& line) {
    const uint64_t now = toolkit::getCurrentMillisecond();
    bool dispatch = false;
    {
        std::lock_guard<std::mutex> lock(m_lineMutex);
        // 窗口滚动：距窗口起点满 1s 即重开（首个事件惰性建立窗口起点）
        if (now - m_lineWindowStartMs >= 1000) {
            m_lineWindowStartMs = now;
            m_lineWindowCount = 0;
        }
        if (m_lineWindowCount < m_lineRateLimit) {
            ++m_lineWindowCount;
            ++m_lineSent;
            dispatch = true;
        } else {
            // 超限：丢弃 + 计数（UI「已丢弃 N 条」数据源，spec：消息行推送超限有损展示）
            ++m_lineDropped;
        }
    }
    if (dispatch) {
        dispatchMessageLine(line);
    }
}

// 订阅统计快照（任意线程；与分发跨线程，集合访问有锁）
void StatsAggregator::addStatsCallback(Engine::StatsSnapshotCallback cb) {
    if (!cb) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_statsCallbacks.push_back(std::move(cb));
}

// 清空统计快照订阅（任意线程）
void StatsAggregator::clearStatsCallbacks() {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_statsCallbacks.clear();
}

// 订阅消息行（任意线程）
void StatsAggregator::addMessageLineCallback(Engine::MessageLineCallback cb) {
    if (!cb) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_lineCallbacks.push_back(std::move(cb));
}

// 清空消息行订阅（任意线程）
void StatsAggregator::clearMessageLineCallbacks() {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_lineCallbacks.clear();
}

// 快照构建（管理 poller 1s 定时；tick 间无并发）：
// 会话表遍历 → 逐会话速率（累计差值/窗口时长）→ 全局聚合 → 延迟窗口 → 路由计数 → 分发
void StatsAggregator::tick() {
    const SessionContext* ctx = m_ctx;
    if (!ctx) {
        return;  // 未启动 / stop 已脱离：无数据可聚合
    }
    const uint64_t nowMs = toolkit::getCurrentMillisecond();
    // 窗口时长：相邻快照间隔（首帧 m_lastTickMs=0 → 无速率；间隔为 0 的防御除零保护）
    const uint64_t elapsedMs = (m_lastTickMs != 0 && nowMs > m_lastTickMs) ? nowMs - m_lastTickMs : 0;
    m_lastTickMs = nowMs;
    StatsSnapshot snap;
    snap.timestampMs = nowMs;
    // 步骤 1：在线数与连接数（注册表实时值 + 会话对象计数，均跨线程安全）
    snap.onlineClients = ctx->registry.registeredCount();
    snap.tcpConnections = ctx->tcpSessionCount();
    snap.udpConnections = ctx->udpSessionCount();
    snap.connections = snap.tcpConnections + snap.udpConnections;
    // 步骤 2：会话表遍历——逐会话累计值差值 → 1s 窗口速率（首帧/新会话无速率恒 0）。
    // 会话句柄用 uint64_t（SessionHandle 别名，见 session/SessionRegistry.h）；liveHandles 供步骤 3 清理
    std::unordered_set<uint64_t> liveHandles;
    for (const auto& session : ctx->snapshotSessions()) {
        const uint64_t handle = session->handle();
        liveHandles.insert(handle);
        const SessionStats& st = session->stats();
        SessionStatsRow row;
        row.clientId = ctx->registry.clientIdOf(handle).value_or(std::string());
        row.peerIp = session->get_peer_ip();
        row.peerPort = session->get_peer_port();
        // 身份/时序字段（ticket 18 客户端管理页列数据源：协议/分组/连接时长/最后心跳；
        // ticket 20 类型列数据源：clientType——注册载荷类型，未注册为未知哨兵）
        row.protocol = session->protocolName();
        row.groupName = ctx->registry.groupOf(handle).value_or(std::string());
        row.clientType = ctx->registry.clientTypeOf(handle).value_or(kClientTypeUnknown);
        row.connectedAtMs = st.connectedAtMs.load(std::memory_order_relaxed);
        row.lastHeartbeatMs = st.lastHeartbeatMs.load(std::memory_order_relaxed);
        row.rxBytes = st.rxBytes.load(std::memory_order_relaxed);
        row.txBytes = st.txBytes.load(std::memory_order_relaxed);
        row.rxMsgs = st.rxMsgs.load(std::memory_order_relaxed);
        row.txMsgs = st.txMsgs.load(std::memory_order_relaxed);
        const auto prevIt = m_prevByHandle.find(handle);
        if (prevIt != m_prevByHandle.end() && elapsedMs > 0) {
            // 速率 = 累计差值 / 窗口时长（毫秒换算秒：×1000；计数器只增不减，差值非负）
            const PrevValues& prev = prevIt->second;
            row.rxBytesPerSec = (row.rxBytes - prev.rxBytes) * 1000 / elapsedMs;
            row.txBytesPerSec = (row.txBytes - prev.txBytes) * 1000 / elapsedMs;
            row.rxMsgsPerSec = (row.rxMsgs - prev.rxMsgs) * 1000 / elapsedMs;
            row.txMsgsPerSec = (row.txMsgs - prev.txMsgs) * 1000 / elapsedMs;
        }
        m_prevByHandle[handle] = {row.rxBytes, row.txBytes, row.rxMsgs, row.txMsgs};
        snap.sessionStats.push_back(std::move(row));
    }
    // 步骤 3：清理已断开会话的差值条目（统计生命周期：断开即弃，无历史统计）——
    // 本帧快照未见（会话表快照已含全部在线会话）的句柄即已断开
    for (auto it = m_prevByHandle.begin(); it != m_prevByHandle.end();) {
        if (liveHandles.count(it->first) == 0) {
            it = m_prevByHandle.erase(it);
        } else {
            ++it;
        }
    }
    // 步骤 4：全局速率聚合——逐会话速率求和（spec：全局聚合各会话）
    for (const auto& row : snap.sessionStats) {
        snap.rxBytesPerSec += row.rxBytesPerSec;
        snap.txBytesPerSec += row.txBytesPerSec;
        snap.rxMsgsPerSec += row.rxMsgsPerSec;
        snap.txMsgsPerSec += row.txMsgsPerSec;
    }
    // 步骤 5：延迟窗口——锁内读取并复位（1s 窗口平均/最大；无样本为 0）
    {
        std::lock_guard<std::mutex> lock(m_latencyMutex);
        snap.latencyAvgUs = m_latencyCount != 0 ? m_latencySumUs / m_latencyCount : 0;
        snap.latencyMaxUs = m_latencyMaxUs;
        m_latencySumUs = 0;
        m_latencyMaxUs = 0;
        m_latencyCount = 0;
    }
    // 步骤 6：路由计数——吞吐（进入累计差值）与丢弃累计（Router 原子计数，任意线程可读）
    const Router::Counters rc = ctx->router->counters();
    snap.throughputPerSec = (elapsedMs > 0) ? (rc.messagesIn - m_prevMessagesIn) * 1000 / elapsedMs : 0;
    m_prevMessagesIn = rc.messagesIn;
    snap.routeDrops = rc.defaultDrop;
    // 步骤 7：全局累计计数 + 消息行限速计数（锁内读取，多 poller 写入）
    snap.heartbeatTimeouts = m_heartbeatTimeouts.load(std::memory_order_relaxed);
    snap.parseFailures = m_parseFailures.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_lineMutex);
        snap.messageLinesSent = m_lineSent;
        snap.messageLinesDropped = m_lineDropped;
    }
    // 步骤 8：分发订阅者（锁外——回调不得持引擎锁运行）
    dispatchStats(snap);
}

// 分发统计快照：锁内拷贝回调列表、锁外逐个调用（回调注册/触发跨线程；异常捕获 + WARN）
void StatsAggregator::dispatchStats(const StatsSnapshot& snap) {
    std::vector<Engine::StatsSnapshotCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        callbacks = m_statsCallbacks;
    }
    for (const auto& cb : callbacks) {
        try {
            cb(snap);
        } catch (const std::exception& ex) {
            WarnL << "stats snapshot callback exception: " << ex.what();
        }
    }
}

// 分发消息行：锁内拷贝回调列表、锁外逐个调用（异常捕获 + WARN）
void StatsAggregator::dispatchMessageLine(const MessageLineEvent& line) {
    std::vector<Engine::MessageLineCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        callbacks = m_lineCallbacks;
    }
    for (const auto& cb : callbacks) {
        try {
            cb(line);
        } catch (const std::exception& ex) {
            WarnL << "message line callback exception: " << ex.what();
        }
    }
}

}  // namespace nexalink
