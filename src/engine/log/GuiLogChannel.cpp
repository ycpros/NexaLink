/**
 * @file GuiLogChannel.cpp
 * @brief 引擎 GUI 日志通道实现：入队限频、批量取出分发。
 *
 * @project NexaLink Server
 */

#include "GuiLogChannel.h"

#include <algorithm>  // std::find_if（满缓冲扫描最旧非关键行）
#include <sstream>    // std::ostringstream（通道格式化产物）
#include <utility>    // move

namespace nexalink {

GuiLogChannel::GuiLogChannel(size_t capacity, toolkit::LogLevel level)
    : toolkit::LogChannel("nexalink-gui", level), m_capacity(capacity) {}

// 日志输出回调：级别过滤（通道收集粒度）→ format 生成完整行（时间/级别/线程/文件:行/内容，
// 复用 ZLToolKit 通道格式化，与文件/控制台通道同格式）→ 入队。
// 入队 O(1) 加锁——调用线程（日志线程/poller）不因界面消费速度被阻塞（验收「不阻塞引擎」）
void GuiLogChannel::write(const toolkit::Logger& logger, const toolkit::LogContextPtr& ctx) {
    if (_level > ctx->_level) {
        return;  // 低于通道收集级别（默认 Debug）：不入队（界面过滤范围 DEBUG+）
    }
    std::ostringstream ost;
    format(logger, ost, ctx);
    LogLineEvent ev;
    // 级别数值与 ZLToolKit LogLevel 一一对应（engine.h 注释）；Trace 已被通道级别过滤
    ev.level = static_cast<LogLevel>(ctx->_level);
    ev.text = ost.str();
    pushLocked(std::move(ev));
}

// 限频入队（锁内）：缓冲未满直接入队；满时优先丢最旧非关键行保关键行——
// 关键日志（Warn/Error）承载异常与故障信息，高频 Debug/Info 风暴不得将其挤出（验收「不丢关键日志」）
void GuiLogChannel::pushLocked(LogLineEvent ev) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_pending.size() < m_capacity) {
        m_pending.push_back(std::move(ev));
        return;
    }
    // 满缓冲：扫描最旧的非关键行（Trace/Debug/Info）丢弃后入队；全部为关键行的极端
    // 场景丢弃新行并计数（防御兜底——缓冲容量远大于关键日志典型量，m_dropped 供诊断；
    // 注意此处必须直接 return——若继续 push，缓冲将超容量增长直至下次 flush，有界性被破坏）
    const auto victim = std::find_if(m_pending.begin(), m_pending.end(),
                                     [](const LogLineEvent& e) { return e.level < LogLevel::Warn; });
    if (victim != m_pending.end()) {
        m_pending.erase(victim);
        m_pending.push_back(std::move(ev));
    } else {
        ++m_dropped;
    }
}

// 批量取出并分发（管理 poller 100ms 定时；与 stats 快照同分发模式——
// 锁内拷贝回调列表、锁外逐个调用；回调抛异常捕获 + WARN，观察者不得破坏引擎）
void GuiLogChannel::flush() {
    std::vector<LogLineEvent> batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pending.empty()) {
            return;  // 无待分发行（高频场景的常规空转路径，无回调开销）
        }
        batch.assign(m_pending.begin(), m_pending.end());
        m_pending.clear();
    }
    std::vector<Engine::LogLineCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        callbacks = m_callbacks;
    }
    for (const auto& cb : callbacks) {
        try {
            cb(batch);
        } catch (const std::exception& ex) {
            WarnL << "log line callback exception: " << ex.what();
        }
    }
}

// 订阅批量日志行回调（任意线程；与分发跨线程，集合访问有锁）
void GuiLogChannel::addCallback(Engine::LogLineCallback cb) {
    if (!cb) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_callbacks.push_back(std::move(cb));
}

// 清空日志行订阅（任意线程）
void GuiLogChannel::clearCallbacks() {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_callbacks.clear();
}

}  // namespace nexalink
