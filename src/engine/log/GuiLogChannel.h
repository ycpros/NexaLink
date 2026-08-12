/**
 * @file GuiLogChannel.h
 * @brief 引擎 GUI 日志通道：ZLToolKit LogChannel 子类，聚合日志行按 100ms 窗口批量回调。
 *
 * 职责边界：承载「系统日志页」的引擎侧数据管道（spec：日志自定义输出继承 LogChannel）——
 * 挂载全局 Logger 后收编全部引擎日志宏输出（WarnL/InfoL 等），缓冲 + 限频（满丢非关键保关键）
 * + 管理 poller 批量分发订阅者；不含文件持久化（文件通道由 engine.cpp 按配置创建，独立通道）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "Util/logger.h"  // toolkit::LogChannel（自定义输出通道基类）

#include "engine.h"  // LogLineEvent / LogLevel / Engine::LogLineCallback

namespace nexalink {

// GuiLogChannel 是引擎界面日志通道（toolkit::LogChannel 子类）。
// 写入路径：write() 在日志输出线程被调用（有 AsyncLogWriter 时 = 日志线程；否则 = 打日志的
// poller 线程）——仅格式化 + 入队（O(1) 加锁），不阻塞调用线程（ticket 18 验收「不阻塞引擎」）；
// 分发路径：flush() 由管理 poller 100ms 定时任务调用（进程级一次创建，Engine start 接线），
// 锁内整体取出、锁外逐个回调（回调不得持引擎锁运行）。
// 生命周期：进程级——引擎首次构造时挂载全局 Logger（此后不增删通道表——ZLToolKit 通道表
// 非线程安全，运行期增删与日志线程并发会破坏通道表，ticket 18 调试记录），进程退出时由
// Logger 静态析构/调用方显式清理；多引擎实例共享同一通道与回调集合（单实例 GUI 与串行
// 测试无碍，并发多实例由调用方保证）。
// 限频语义（验收「限频不丢关键日志」）：缓冲满时优先丢弃最旧非关键行（Debug/Info），
// 关键行（Warn/Error）只可能在全缓冲均为关键行的极端场景被覆盖（缓冲容量远大于关键日志典型量，
// 该路径为防御兜底）；丢弃行计数（诊断用）。
// 线程安全：入队与取出互斥锁保护；回调集合独立锁（订阅任意线程 / 分发引擎线程，同 stats 模式）。
class GuiLogChannel : public toolkit::LogChannel {
public:
    // 构造。capacity: 缓冲行数上限（满时按限频策略丢行）；默认 4096。
    // level: 通道收集级别（默认 LDebug——系统日志页过滤范围 DEBUG+ 到 ERROR，Trace 不入界面）
    explicit GuiLogChannel(size_t capacity = 4096,
                           toolkit::LogLevel level = toolkit::LDebug);

    // ZLToolKit 日志输出回调（日志输出线程调用）：级别过滤 → 格式化完整行 → 入队
    void write(const toolkit::Logger& logger, const toolkit::LogContextPtr& ctx) override;

    // 批量取出并分发（管理 poller 100ms 定时调用；锁内取出、锁外分发——回调不得持锁运行）
    void flush();

    // 订阅批量日志行回调（任意线程；重复订阅则多次回调）
    void addCallback(Engine::LogLineCallback cb);

    // 清空全部日志行订阅（任意线程）
    void clearCallbacks();

private:
    // 入队（限频策略在锁内完成：满时丢最旧非关键，保关键行）
    void pushLocked(LogLineEvent ev);

    size_t m_capacity;                       // 缓冲行数上限（构造注入；限频触发阈值）
    std::mutex m_mutex;                      // 保护 m_pending / m_dropped（入队线程与 flush 线程并发）
    std::deque<LogLineEvent> m_pending;      // 待分发日志行（FIFO；flush 整体取出）
    size_t m_dropped = 0;                    // 限频丢弃累计（满且无关键行可保时计数；诊断用）

    std::mutex m_cbMutex;                    // 保护 m_callbacks（订阅任意线程 / 分发引擎线程）
    std::vector<Engine::LogLineCallback> m_callbacks;  // 日志行订阅（批量回调，按订阅顺序调用）
};

}  // namespace nexalink
