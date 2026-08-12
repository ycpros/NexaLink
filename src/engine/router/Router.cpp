/**
 * @file Router.cpp
 * @brief 路由执行器实现：目标展开（去重、来源排除）、逐会话投递与 defaultAction 处理。
 *
 * @project NexaLink Server
 */

#include "Router.h"

#include <ios>      // std::hex（路由日志消息 ID 十六进制显示）
#include <utility>  // move

#include "Util/logger.h"  // 日志宏（InfoL / WarnL 等）
#include "Util/util.h"    // toolkit::getCurrentMillisecond（消息行事件时刻，ticket 21）

#include "HexFormat.h"             // truncatePayloadHex（截断 hex，展示行性能有界）
#include "router/RuleMatcher.h"    // matchRule（优先级升序首条匹配）
#include "session/ServerSession.h"  // SessionContext（findSession 定位目标会话）+ deliverFrame

namespace nexalink {

// 构造：持有上下文指针（非拥有）与路由配置（规则表已排序，直接顺序扫描即优先级升序）
Router::Router(SessionContext* ctx, RouteConfig cfg)
    : m_ctx(ctx), m_cfg(std::move(cfg)) {}

// 路由一帧业务/用户区消息：来源身份 → 匹配 → 命中投递 / 未命中 defaultAction；
// 每条业务消息生成一行消息行（ticket 14 三轨推送③，经统计聚合器限速分发）
RouteMatch Router::route(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload,
                         SessionHandle source) {
    // 消息吞吐计数（路由前计数：含命中/未命中/内部错误，spec：吞吐含被丢弃的）
    ++m_messagesIn;
    // Router 入口即异常边界（spec）：路由异常丢弃该帧 + WARN + 计数，不向上抛
    //（会话层 onRecv 边界为兜底，双保险）
    try {
        // 步骤 1：来源身份查询（注册是路由前置条件——会话层已保证；身份查询失败按 ANY
        // 匹配的防御路径，理论不可达）
        const std::optional<std::string> srcId = m_ctx->registry.clientIdOf(source);
        const std::optional<std::string> srcGroup = m_ctx->registry.groupOf(source);
        // 步骤 2：规则匹配（优先级升序首条命中；控制区/保留 ID 硬性豁免；一个消息一个确定结果）
        const RouteMatch match = matchRule(m_cfg, msgId, srcId, srcGroup);
        // 步骤 3：命中 → 展开目标投递；未命中 → defaultAction
        if (match.matched) {
            ++m_ruleHit;
            const size_t targetCount = deliver(m_cfg.rules[static_cast<size_t>(match.ruleIndex)],
                                               match, msgId, seq, payload, source);
            // 消息行（命中规则）：目标数 + 命中规则序号/优先级（终端展示，限速分发）
            reportMessageLine(msgId, seq, payload, srcId,
                              "→ " + std::to_string(targetCount) + " targets [rule#" +
                                  std::to_string(match.ruleIndex) + " p" +
                                  std::to_string(match.priority) + "]");
        } else {
            // 消息行（未命中）：defaultAction 结果即行内容（drop/broadcast/log）
            reportMessageLine(msgId, seq, payload, srcId,
                              handleDefaultAction(msgId, seq, payload, source));
        }
        return match;
    } catch (const std::exception& ex) {
        // 路由内部错误（错误码 7 语义）：丢弃 + WARN + 计数（内存耗尽等资源压力下不断开会话）
        ++m_internalError;
        WarnL << "router internal error, message dropped: " << ex.what();
        reportMessageLine(msgId, seq, payload, std::nullopt, "drop: internal error");
        return RouteMatch{};
    }
}

// 命中规则投递：目标展开（组名优先/ALL 全量/客户端 ID，去重）→ 来源排除（显式 ID 豁免）→
// 逐会话投递 → 命中规则可观测日志（priority + 规则序号，spec：监控/日志显示命中的规则）。
// 返回展开后的目标会话数（消息行「→ N targets」数据源，ticket 14）
size_t Router::deliver(const RouteRule& rule, const RouteMatch& match, uint16_t msgId, uint32_t seq,
                       const std::vector<uint8_t>& payload, SessionHandle source) {
    // 步骤 1：展开目标集合（去重）。
    // 目标元素解释顺序：组名优先（组列表静态可判定，targets 组名经启动校验保证存在）→
    // "ALL" 全量 → 其余按客户端 ID（不在线跳过——动态 ID 存在性运行时判定）
    std::unordered_set<SessionHandle> handles;
    std::unordered_set<SessionHandle> explicitIds;  // 显式客户端 ID 目标（来源排除豁免集）
    for (const std::string& target : rule.targets) {
        if (m_cfg.groups.count(target) != 0) {
            for (const SessionHandle h : m_ctx->registry.handlesInGroup(target)) {
                handles.insert(h);
            }
        } else if (target == "ALL") {
            // 全量展开（来源排除统一在步骤 2——targets 显式含来源 ID 时豁免，spec 02 配套定案）
            for (const SessionHandle h : m_ctx->registry.allRegisteredHandles()) {
                handles.insert(h);
            }
        } else if (const auto h = m_ctx->registry.findClient(target)) {
            handles.insert(*h);
            explicitIds.insert(*h);
        }
    }
    // 步骤 2：来源排除——隐含展开（组/ALL）得到的来源会话移除；targets 显式写来源客户端 ID
    // 时保留（显式意图优先，spec 02：投递不含来源会话，除非 targets 显式含来源 ID）
    if (explicitIds.count(source) == 0) {
        handles.erase(source);
    }
    // 步骤 3：逐会话投递（async 到目标 poller 编码发送，发送纪律）
    deliverToHandles(handles, msgId, seq, payload);
    // 步骤 4：命中规则可观测日志（优先级 + 规则序号；监控/调试定位命中的规则）
    InfoL << "routed msg 0x" << std::hex << msgId << std::dec << " matched rule#"
          << match.ruleIndex << " priority=" << match.priority << ", " << handles.size()
          << " target(s)";
    return handles.size();
}

// 未匹配消息：按 defaultAction 处理（drop 丢弃 + 计数 / broadcast 全量投递 / log 只记日志）。
// 返回消息行结果描述（ticket 14 消息行轨道；drop 与 log 无投递，broadcast 含目标数）
std::string Router::handleDefaultAction(uint16_t msgId, uint32_t seq,
                                        const std::vector<uint8_t>& payload, SessionHandle source) {
    switch (m_cfg.defaultAction) {
    case DefaultAction::Drop:
        // 丢弃 + 计数（spec：drop 默认——丢弃 + 计数；累计计数随日志输出，ticket 14 统计导出）
        ++m_defaultDrop;
        DebugL << "route drop: msg 0x" << std::hex << msgId << std::dec
               << " unmatched, defaultAction=drop, total=" << m_defaultDrop.load();
        return "drop: unmatched";
    case DefaultAction::Broadcast: {
        // 广播：投递全部已注册业务会话（不含来源——defaultAction 无显式目标，无条件排除）
        ++m_defaultBroadcast;
        std::unordered_set<SessionHandle> handles;
        expandAllExcept(source, handles);
        deliverToHandles(handles, msgId, seq, payload);
        InfoL << "route defaultAction=broadcast: msg 0x" << std::hex << msgId << std::dec
              << " to " << handles.size() << " target(s)";
        return "broadcast → " + std::to_string(handles.size()) + " targets";
    }
    case DefaultAction::Log:
        // 只写日志不转发（spec：log——只写日志不转发；日志行即该动作的全部效果）
        ++m_defaultLog;
        InfoL << "route defaultAction=log: msg 0x" << std::hex << msgId << std::dec
              << " unmatched (log only)";
        return "log: unmatched";
    }
    return "";  // 不可达（枚举全覆盖，防编译器未穷尽警告）
}

// 上报消息行：组装 MessageLineEvent（ticket 21 扩展字段——方向/时间戳/Len/截断 hex）
// 交给统计聚合器（限速放行分发/超限丢弃 + 计数）。
// 方向恒 RX（业务消息进入路由产生）；hex 引擎侧截断组装（展示行性能有界，GUI 零成本）；
// srcId 为空（理论不可达——业务消息必有注册来源）时按空串处理，展示层容错
void Router::reportMessageLine(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload,
                               const std::optional<std::string>& srcId,
                               const std::string& detail) {
    MessageLineEvent line;
    line.direction = MessageDirection::Rx;  // 路由行恒为接收方向（ticket 21 三态）
    line.timestampMs = toolkit::getCurrentMillisecond();  // 事件时刻（服务器毫秒时钟，GUI 转本地时间）
    line.msgId = msgId;
    line.seq = seq;
    line.payloadLen = static_cast<uint32_t>(payload.size());  // 载荷原始长度（Len 列数据源）
    line.sourceClientId = srcId.value_or(std::string());
    line.detail = detail;
    line.payloadHex = truncatePayloadHex(payload.data(), payload.size());  // 前 64B + 省略标记
    m_ctx->stats->onMessageLine(std::move(line));
}

// 逐会话投递：定位会话对象（弱引用失效跳过）→ async 投递到目标 poller 编码发送。
// 发送纪律：跨 poller 线程 send 不安全（spec：发送一律在 poller 线程执行）；payload 按会话
// 拷贝，闭包生命周期独立
void Router::deliverToHandles(const std::unordered_set<SessionHandle>& handles, uint16_t msgId,
                              uint32_t seq, const std::vector<uint8_t>& payload) {
    for (const SessionHandle h : handles) {
        const auto session = m_ctx->findSession(h);
        if (!session) {
            continue;  // 竞态：目标已断开（会话表弱引用失效），跳过该目标
        }
        session->async([session, msgId, seq, payload]() {
            session->deliverFrame(msgId, seq, payload);
        });
    }
}

// 全部已注册会话展开（defaultAction=broadcast 用）：查注册表 → 排除来源会话
void Router::expandAllExcept(SessionHandle source, std::unordered_set<SessionHandle>& out) const {
    for (const SessionHandle h : m_ctx->registry.allRegisteredHandles()) {
        out.insert(h);
    }
    out.erase(source);
}

// 计数器快照：逐字段原子读组装（route() 多 poller 并发递增，counters() 任意线程可读）
Router::Counters Router::counters() const {
    Counters c;
    c.messagesIn = m_messagesIn.load();
    c.ruleHit = m_ruleHit.load();
    c.defaultDrop = m_defaultDrop.load();
    c.defaultBroadcast = m_defaultBroadcast.load();
    c.defaultLog = m_defaultLog.load();
    c.internalError = m_internalError.load();
    return c;
}

}  // namespace nexalink
