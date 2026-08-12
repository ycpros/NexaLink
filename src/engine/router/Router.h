/**
 * @file Router.h
 * @brief 路由执行器：目标展开（去重、来源排除）→ 逐会话投递；未匹配消息按 defaultAction 处理。
 *
 * 职责边界：本模块是路由层的执行部分（匹配用 RuleMatcher，纯逻辑）；依赖会话共享上下文
 * （注册表身份查询 + 会话定位）完成投递；命中规则的可观测数据（priority + 规则序号）经
 * RouteMatch 返回并随日志输出，ticket 14 消息行/统计轨道的接线数据源。
 *
 * @project NexaLink Server
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <unordered_set>
#include <vector>

#include "router/RuleMatcher.h"       // RouteConfig / RouteMatch / RouteRule
#include "session/SessionRegistry.h"  // SessionHandle

namespace nexalink {

struct SessionContext;  // 前置声明：投递定位在 Router.cpp 使用完整定义（避免头文件循环依赖）。
                        // 声明用 struct 与 ServerSession.h 定义保持一致（MSVC C4099 风格警告）

// Router 是路由执行器（spec：Router 模块入口即异常边界）。
// 流程：来源身份查询 → matchRule 匹配 → 命中展开目标（组名优先/ALL 全量/客户端 ID）去重并
// 排除隐含来源后逐会话投递；未命中按 defaultAction（drop/broadcast/log）处理。
// 线程安全：route() 由各来源会话所在 poller 线程并发调用（spec：workerThreads 可配，
// 多 poller 分散会话）；注册表/会话表访问经 SessionContext 锁保护，投递经目标会话 async
// 到其 poller 线程编码发送（spec 发送纪律：发送一律在 poller 线程执行）；计数器为原子成员。
class Router {
public:
    // 路由计数器快照（ticket 14 统计层聚合的数据源；本片内部计数 + 日志观测）。
    // 普通字段快照：counters() 逐字段原子读组装，任意线程可读
    struct Counters {
        uint64_t messagesIn = 0;        // 进入路由器的业务消息累计（路由前计数，含被丢弃；吞吐数据源）
        uint64_t ruleHit = 0;           // 命中规则的消息数（含目标全离线——命中即计数）
        uint64_t defaultDrop = 0;       // 未匹配丢弃数（defaultAction=drop）
        uint64_t defaultBroadcast = 0;  // 未匹配广播数（defaultAction=broadcast）
        uint64_t defaultLog = 0;        // 未匹配仅记日志数（defaultAction=log）
        uint64_t internalError = 0;     // 路由内部错误数（错误码 7 语义，丢弃 + WARN）
    };

    // 构造。ctx: 会话共享上下文（非拥有；生命周期 = Engine::start ~ stop，Router 随上下文创建）；
    // cfg: routes.json 解析结果（规则表已按优先级稳定排序，groups 保留供目标组展开）
    explicit Router(SessionContext* ctx, RouteConfig cfg);

    // 路由一帧业务/用户区消息（来源会话 poller 线程内调用，spec：Router 入口即异常边界——
    // 内部异常丢弃 + WARN + 计数，不向上抛）。
    // msgId/seq/payload: 帧字段（投递时原样转发）；source: 来源会话句柄（隐含展开的
    // 来源会话被排除；targets 显式含来源客户端 ID 时保留——spec 02 配套定案）。
    // 返回 RouteMatch（命中规则的可观测数据：priority + 规则序号；未命中 matched=false）。
    RouteMatch route(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload,
                     SessionHandle source);

    // 计数器快照（逐字段原子读组装，任意线程可读——GUI 侧经引擎 API 间接消费，ticket 14）
    Counters counters() const;

private:
    // 命中规则投递：展开目标集合（"ALL" 全量 / 组名按组展开 / 客户端 ID，去重；来源排除
    // 规则见 route 注释）→ 投递 → 输出命中规则日志（priority + 序号）。
    // 返回展开后的目标会话数（消息行「→ N targets」数据源）
    size_t deliver(const RouteRule& rule, const RouteMatch& match, uint16_t msgId, uint32_t seq,
                   const std::vector<uint8_t>& payload, SessionHandle source);
    // 未匹配消息：按 defaultAction 处理（drop 丢弃 + 计数 / broadcast 全量投递 / log 只记日志）。
    // 返回消息行结果描述（"drop: unmatched" 等，ticket 14 消息行轨道）
    std::string handleDefaultAction(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload,
                                    SessionHandle source);
    // 逐会话投递：定位会话对象（弱引用失效跳过）→ async 投递到目标 poller 编码发送。
    // 命中投递与 defaultAction=broadcast 共用（code review 去重）
    void deliverToHandles(const std::unordered_set<SessionHandle>& handles, uint16_t msgId,
                          uint32_t seq, const std::vector<uint8_t>& payload);
    // 全部已注册会话展开（defaultAction=broadcast 用）：查注册表 → 排除来源会话
    void expandAllExcept(SessionHandle source, std::unordered_set<SessionHandle>& out) const;
    // 上报消息行（ticket 14 三轨推送③）：每条业务消息一行，经统计聚合器限速分发
    //（超限丢弃 + 计数，快照「已丢弃 N 条」随行可读）。
    // payload: 帧载荷（ticket 21：截断 hex 与 Len 列数据源——hex 引擎侧组装，
    // 展示行性能有界；方向恒 RX——业务消息进入路由产生）
    void reportMessageLine(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload,
                           const std::optional<std::string>& srcId, const std::string& detail);

    SessionContext* m_ctx;  // 会话共享上下文（非拥有；start 创建 stop 释放，Router 生命周期内恒有效）
    RouteConfig m_cfg;      // 路由配置（规则表已排序；构造后只读）

    // 路由计数（原子成员：route() 由多 poller 线程并发调用，递增/读取跨线程安全）
    std::atomic<uint64_t> m_messagesIn{0};        // 进入路由器的业务消息累计（route 入口计数）
    std::atomic<uint64_t> m_ruleHit{0};           // 命中规则数
    std::atomic<uint64_t> m_defaultDrop{0};       // 未匹配丢弃数
    std::atomic<uint64_t> m_defaultBroadcast{0};  // 未匹配广播数
    std::atomic<uint64_t> m_defaultLog{0};        // 未匹配仅记日志数
    std::atomic<uint64_t> m_internalError{0};     // 路由内部错误数
};

}  // namespace nexalink
