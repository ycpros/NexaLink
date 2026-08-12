/**
 * @file ServerSession.cpp
 * @brief 会话层实现：TCP/UDP 会话子类、共享上下文、心跳检测与解析失败升级。
 *
 * @project NexaLink Server
 */

#include "ServerSession.h"

#include <chrono>   // std::chrono::steady_clock（处理延迟计时：解析→路由完成处）
#include <cstdint>
#include <ios>     // std::hex（业务消息占位日志）
#include <utility>  // move

#include "Util/logger.h"   // 日志宏（WarnL 等；ZLToolKit 日志自定义输出在 ticket 15 配置层接入）
#include "Util/util.h"     // getCurrentMillisecond / ObjectStatistic / StatisticImp
#include "Network/Buffer.h"  // toolkit::BufferRaw（发送缓冲构造）

#include "protocol/ControlMessages.h"  // 5 条控制消息载荷编解码
#include "protocol/MessageRegistry.h"  // classifyMessage（控制区未定义 ID 判定）
#include "protocol/ProtocolException.h"  // ProtocolException
#include "record/PayloadRecorder.h"   // PayloadRecorder（报文记录器；SessionContext 构造创建）
#include "router/Router.h"            // Router（路由执行器；SessionContext 持有并接线）

// ---- 会话计数（最大连接数检查）----
// ObjectStatistic 模板：对象构造 +1 析构 -1 的原子计数（ZLToolKit 惯例，research 6 节）；
// TCP/UDP 会话分列计数，合计 = 当前连接数（含未注册会话，与监听端口上的活跃连接一致）。
// 计数实例化：ServerTcpSession/ServerUdpSession 各持有 ObjectStatistic 成员（见头文件）——
// 仅有特化定义而无对象实例化时 count() 恒 0（ticket 12 集成测试定位的坑）。
// StatisticImp 宏的显式特化定义必须在模板所属命名空间（toolkit）内展开（C2888 约束）；
// 会话类型为 nexalink 类，宏内用全限定名（须位于 namespace nexalink 之外）
namespace toolkit {
StatisticImp(nexalink::ServerTcpSession)
StatisticImp(nexalink::ServerUdpSession)
}  // namespace toolkit

namespace nexalink {

// 当前会话总数（TCP 连接 + UDP peer 会话；原子计数，跨线程安全）
static size_t sessionCount() {
    return toolkit::ObjectStatistic<ServerTcpSession>::count() +
           toolkit::ObjectStatistic<ServerUdpSession>::count();
}

// 当前 TCP 连接数（会话对象计数；快照构建线程跨线程读——ObjectStatistic 原子计数）
size_t SessionContext::tcpSessionCount() const {
    return toolkit::ObjectStatistic<ServerTcpSession>::count();
}

// 当前 UDP peer 会话数（同上；UDP 会话回收后计数递减）
size_t SessionContext::udpSessionCount() const {
    return toolkit::ObjectStatistic<ServerUdpSession>::count();
}

// 错误码 → 线上错误描述（英文短句 ≤64B，协议中立；供注册应答/错误报告描述字段）
static std::string errorCodeDescription(ErrorCode code) {
    switch (code) {
    case ErrorCode::Ok: return "";
    case ErrorCode::VersionMismatch: return "protocol version mismatch";
    case ErrorCode::InvalidClientId: return "invalid client id";
    case ErrorCode::GroupNotFound: return "group not found";
    case ErrorCode::ServerFull: return "server full";
    case ErrorCode::BadMessageFormat: return "bad message format";
    case ErrorCode::NotRegistered: return "not registered";
    case ErrorCode::Internal: return "internal error";
    }
    return "";  // 不可达（枚举全覆盖，防编译器未穷尽警告）
}

// 帧结构解析失败分类 → 日志描述（三类失败 + 兜底）
static const char* parseFailureDesc(FrameStatus st) {
    switch (st) {
    case FrameStatus::MagicError: return "magic error, frame dropped";
    case FrameStatus::CrcError: return "crc check failed, frame dropped";
    case FrameStatus::LengthOverrun: return "length overrun, frame dropped";
    default: return "parse failure, frame dropped";
    }
}

// ---- SessionContext ----

// 构造：注册表取组列表拷贝（组列表小、拷贝成本可忽略；Router 保留完整路由配置——
// groups 供目标组展开判定，spec：组列表在 routes.json，注册与路由共用）；
// 报文记录器随上下文创建（开关取配置 recordMessagePayload——默认关，record 零成本）
SessionContext::SessionContext(ServerConfig cfg, RouteConfig routeCfg)
    : config(std::move(cfg)),
      registry(routeCfg.groups),
      router(std::make_unique<Router>(this, std::move(routeCfg))),
      recorder(std::make_shared<PayloadRecorder>(config.recordMessagePayload)) {}

// 显式析构（= default）：unique_ptr<Router> 成员在本编译单元析构——Router.h 已在本文件
// include（完整类型），头文件无需泄漏 Router 定义（Engine 目标仅依赖公共 API 的编译隔离）
SessionContext::~SessionContext() = default;

SessionHandle SessionContext::allocateHandle() {
    return m_nextHandle.fetch_add(1);
}

// 注册会话表（attachContext，poller 线程；锁保护跨线程移除/查询）
void SessionContext::addSession(SessionHandle handle, const std::weak_ptr<ServerSessionBase>& session) {
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    m_sessions[handle] = session;
}

// 注销会话表（onError/析构；幂等——重复注销无害）
void SessionContext::removeSessionEntry(SessionHandle handle) {
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    m_sessions.erase(handle);
}

// 按句柄定位会话对象（断开会话命令用；弱引用 lock，已断开返回 nullptr）
std::shared_ptr<ServerSessionBase> SessionContext::findSession(SessionHandle handle) const {
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    const auto it = m_sessions.find(handle);
    if (it == m_sessions.end()) {
        return nullptr;
    }
    return it->second.lock();
}

// 会话表快照（Engine::stop 主动断开全部会话用；锁内拷贝锁外使用）
std::vector<std::shared_ptr<ServerSessionBase>> SessionContext::snapshotSessions() const {
    std::vector<std::shared_ptr<ServerSessionBase>> out;
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    for (const auto& pr : m_sessions) {
        if (auto session = pr.second.lock()) {
            out.push_back(std::move(session));
        }
    }
    return out;
}

// ---- EventDispatcher ----

void EventDispatcher::add(const Engine::SessionEventCallback& cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbacks.push_back(cb);
}

void EventDispatcher::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbacks.clear();
}

// 分发：锁内拷贝回调列表、锁外逐个调用（回调注册/触发跨线程；回调抛异常捕获并 WARN——
// 事件观察者（GUI 包装层）不得破坏引擎）
void EventDispatcher::dispatch(const SessionEvent& ev) {
    std::vector<Engine::SessionEventCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        callbacks = m_callbacks;
    }
    for (const auto& cb : callbacks) {
        try {
            cb(ev);
        } catch (const std::exception& ex) {
            WarnL << "session event callback exception: " << ex.what();
        }
    }
}

// ---- ServerSessionBase ----

ServerSessionBase::ServerSessionBase(const toolkit::Socket::Ptr& sock) : toolkit::Session(sock) {}

// 保险清理：正常路径 onError 已完成清理；此处兜底（如服务器停止时会话析构未触发 onError 的路径）。
// 注意：不得再触发事件回调（stop 流程中事件订阅可能已清空；事件在 onError 已发出）
ServerSessionBase::~ServerSessionBase() {
    if (m_ctx) {
        m_ctx->registry.removeSession(m_handle);
        m_ctx->removeSessionEntry(m_handle);
    }
}

// 注入共享上下文（服务器创建回调，poller 线程）：句柄分配 → 会话表注册 → 心跳基线 →
// 最大连接数检查（超限拒连）→ Connected 事件
void ServerSessionBase::attachContext(std::shared_ptr<SessionContext> ctx) {
    m_ctx = std::move(ctx);
    // 步骤 1：分配会话句柄并注册会话表（注册状态机与引擎会话表共用同一标识）
    m_handle = m_ctx->allocateHandle();
    m_ctx->addSession(m_handle, std::static_pointer_cast<ServerSessionBase>(shared_from_this()));
    // 步骤 2：心跳基线（连接建立即起算，客户端须在阈值内开始心跳；原子写——
    // 会话建立时刻与心跳起算同刻，ticket 18 快照「连接时长/最后心跳」数据源）
    const uint64_t nowMs = toolkit::getCurrentMillisecond();
    m_stats.connectedAtMs.store(nowMs, std::memory_order_relaxed);
    m_stats.lastHeartbeatMs.store(nowMs, std::memory_order_relaxed);
    // 步骤 3：最大连接数检查（spec：onAcceptConnection 处会话计数检查，超限即 shutdown 错误码 4）。
    // 计数含本会话（构造时已 +1）；被拒连接回错误码 4 错误报告后断开，存量会话不受影响。
    // 断开时机：不能立即 safeShutdown——attachContext 在 TcpServer/UdpServer 的 setOnErr 挂接
    // 之前执行，emitErr 的 async（may_sync 默认 true）会同步触发 onErr（_on_err 仍是默认回调），
    // onError 不触发、socket 被半关闭挂起（ZLToolKit 框架行为，ticket 12 集成测试定位）。
    // 延迟到 accept 流程完成后（poller 下一轮，setOnErr 已就位）再断开。
    if (sessionCount() > m_ctx->config.maxConnections) {
        WarnP(this) << "max connections exceeded (" << m_ctx->config.maxConnections << "), reject";
        m_rejected = true;
        sendErrorReport(ErrorCode::ServerFull, errorCodeDescription(ErrorCode::ServerFull));
        const auto weakSelf = std::weak_ptr<ServerSessionBase>(
            std::static_pointer_cast<ServerSessionBase>(shared_from_this()));
        getPoller()->doDelayTask(1, [weakSelf]() -> uint64_t {
            if (auto self = weakSelf.lock()) {
                self->safeShutdown(toolkit::SockException(toolkit::Err_other, "server full"));
            }
            return 0;  // 单次任务不续期
        });
        return;
    }
    // 步骤 4：Connected 事件（被拒连接不产生事件——拒绝不算会话建立）
    emitEvent(SessionEventType::Connected, "");
}

// 会话断开：身份快照（断开事件的 clientId 展示用）→ 清理注册身份（被踢旧会话不得误删顶替者身份，
// 注册表自保护）→ 会话表注销 → 会话事件（心跳超时断开单独分类；超限拒绝连接不产生事件）
void ServerSessionBase::onError(const toolkit::SockException& err) {
    // 防御：attachContext 未注入上下文时（理论上 ZLToolKit 时序下不可达，如 SessionHelper
    // 析构补发的 onError 前置条件异常）不访问空上下文（code review 规格轴）
    if (!m_ctx) {
        return;
    }
    // 步骤 1：取身份快照——注册表清理后不可再查 clientId/clientType，
    // 断开事件的展示字段须先拷贝（ticket 20：断开事件携带注册类型）
    std::string clientId;
    uint8_t clientType = kClientTypeUnknown;
    if (const auto id = m_ctx->registry.clientIdOf(m_handle)) {
        clientId = *id;
    }
    if (const auto ctype = m_ctx->registry.clientTypeOf(m_handle)) {
        clientType = *ctype;
    }
    // 步骤 2：注册身份清理（仅当本句柄仍持有该 ID 时移除）
    m_ctx->registry.removeSession(m_handle);
    // 步骤 3：会话表注销（后续 kick/查找不可达）
    m_ctx->removeSessionEntry(m_handle);
    // 步骤 4：会话事件（HeartbeatTimeout / Disconnected；被拒连接静默——拒绝不算会话建立）
    if (!m_rejected) {
        SessionEvent ev;
        ev.type = m_heartbeatTimeoutKicked ? SessionEventType::HeartbeatTimeout
                                           : SessionEventType::Disconnected;
        ev.clientId = std::move(clientId);
        ev.clientType = clientType;
        ev.peerIp = get_peer_ip();
        ev.peerPort = get_peer_port();
        ev.protocol = protocolName();  // 会话协议（ticket 18 客户端管理页协议列数据源）
        ev.reason = err.what();
        m_ctx->dispatcher->dispatch(ev);
    }
}

// 服务器 2s 周期扫描：WARN 限频 + 兜底超时断开（UDP 会话回收依赖此路径）。
// 顺序约定：WARN 先于断开——同一轮扫描中即使已超阈值也先打印警告再断开，
// 保证「超时先 WARN 再达阈值断开」的可观测顺序（spec user story 20；code review 规格轴指出
// 原「先断后告」在扫描相位落后时 WARN 会被跳过，实测余量仅 13ms）
void ServerSessionBase::onManager() {
    if (m_rejected) {
        return;  // 超限拒绝会话：等待断开，不做心跳管理
    }
    const uint64_t now = toolkit::getCurrentMillisecond();
    // 心跳时间戳为原子（poller 线程写、快照线程读，ticket 18）；本路径 poller 线程读
    const uint64_t elapsed = now - m_stats.lastHeartbeatMs.load(std::memory_order_relaxed);
    const uint64_t timeoutMs = heartbeatTimeoutMs();
    // 步骤 1：WARN 限频——超过预期周期 2 倍（约两个周期未心跳）先警告一次，收到心跳复位
    //（限频：每会话每心跳周期至多一条）
    const uint64_t warnMs = static_cast<uint64_t>(m_ctx->config.heartbeatIntervalSec) * 2000ULL;
    if (elapsed >= warnMs && !m_heartbeatWarned) {
        m_heartbeatWarned = true;
        WarnP(this) << "heartbeat delay " << elapsed << "ms, threshold " << timeoutMs << "ms";
    }
    // 步骤 2：兜底断开——doDelayTask 精确窗口失效（任务异常/取消竞态）时保证超时会话仍被回收
    if (elapsed >= timeoutMs) {
        onHeartbeatTimeout();
    }
}

// 完整帧处理（TCP 组帧 / UDP datagram 解析出完整帧后的统一入口）。
// 处理延迟：latencyStart（帧解析完成时刻）→ 业务消息路由完成处结算——
// 非路由路径（控制消息/拒绝/版本不符）不产生样本（spec：解析→路由完成处计时）
void ServerSessionBase::handleFrame(const Frame& frame,
                                    std::chrono::steady_clock::time_point latencyStart) {
    if (m_rejected) {
        return;  // 超限拒绝会话：不再处理任何帧（错误码 4 已回，等待断开）
    }
    // 步骤 1：帧版本检查——注册帧例外（版本不符由状态机裁定错误码 1，连接不中断）；
    // 其他帧版本不符 → 丢弃 + 计数 + WARN（spec：已注册会话业务帧 Ver 不符丢弃计数）
    if (frame.header.ver != kFrameProtocolVersion && frame.header.msgId != kMsgIdRegRequest) {
        ++m_versionDropCount;
        warnLimited("frame protocol version mismatch", m_versionDropCount);
        return;
    }
    // 步骤 2：控制消息分流——注册请求交状态机；心跳回应答；
    // 服务器→客户端方向消息（注册应答/心跳应答/错误报告）：客户端不应发送，忽略（向前兼容容忍）
    switch (frame.header.msgId) {
    case kMsgIdRegRequest:
        handleRegRequest(frame);
        return;
    case kMsgIdHeartbeat:
        handleHeartbeat(frame);
        return;
    case kMsgIdRegResponse:
    case kMsgIdHeartbeatAck:
    case kMsgIdErrorReport:
        return;
    default:
        break;
    }
    // 步骤 3：保留 ID 与业务/用户区消息的资格裁定（错误码 5/6；spec：未注册会话业务消息拒绝）
    const std::optional<ErrorCode> reject = m_ctx->registry.rejectReason(m_handle, frame.header.msgId);
    if (reject.has_value()) {
        handleReject(reject.value());
        return;
    }
    // 步骤 4：控制区未定义 ID：放行但无处理分支 → 忽略（新协议消息向前兼容，与 Flags 忽略未知位同哲学）
    if (classifyMessage(frame.header.msgId) == MessageClass::Control) {
        return;
    }
    // 步骤 5：已注册会话的业务/用户区消息：路由接线（匹配 → 目标展开 → 投递，ticket 13）。
    // 控制区消息已在上层分流，永不进路由（spec：控制消息由会话层直接处理）；
    // 处理延迟结算：latencyStart（解析完成）→ 路由完成（spec：1s 窗口平均/最大，与心跳 RTT 独立）；
    // 消息行由 Router 生成（命中规则/目标数/defaultAction 结果，ticket 14 三轨推送③）；
    // 报文记录（ticket 22）：RX 完整帧进环形缓冲——记录范围与消息行一致（业务消息进入路由，
    // 含被 defaultAction 丢弃的；被拒消息错误码 5/6 与控制消息不记录——诊断焦点业务流）；
    // 帧头取解码原值（ver/flags/seq 如实记录），hex = 重编码完整线上帧（记录拷贝 Buffer，
    // 性能代价 ticket 03 明示）；会话身份经注册表查询（来源 = 本会话注册 ID）
    m_ctx->recorder->record(MessageDirection::Rx, toolkit::getCurrentMillisecond(),
                            m_ctx->registry.clientIdOf(m_handle).value_or(std::string()),
                            frame.header, frame.payload.data(), frame.payload.size());
    m_ctx->router->route(frame.header.msgId, frame.header.seq, frame.payload, m_handle);
    const auto latencyUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - latencyStart)
                               .count();
    m_ctx->stats->onLatency(static_cast<uint64_t>(latencyUs));
}

// 注册请求处理：解码 → 状态机裁定 → 注册应答 → 踢旧（注册成功不产生会话事件——
// spec 会话事件仅连接/断开/心跳超时三态，注册结果由注册应答体现；见 ticket 12 Comments）
void ServerSessionBase::handleRegRequest(const Frame& frame) {
    // 解码（载荷结构非法 → ProtocolException，由 onRecv 统一边界处理，错误码 5 语义）
    const RegRequest req = decodeRegRequest(frame.payload.data(), frame.payload.size());
    // 状态机裁定（版本 → ID → 分组 → 踢旧 → 锁定；错误码 8 项全路径，不抛异常）
    const RegistrationResult result = m_ctx->registry.registerSession(
        m_handle, req.clientId, req.groupName, req.clientType, frame.header.ver,
        toolkit::getCurrentMillisecond());
    // 步骤 1：组装并发送注册应答（结果码 + 服务器版本 + 时间戳 + 可选错误描述）
    RegResponse resp;
    resp.errorCode = result.errorCode;
    resp.serverVersion = result.serverVersion;
    resp.serverTsMs = result.serverTsMs;
    if (result.errorCode != ErrorCode::Ok) {
        resp.description = errorCodeDescription(result.errorCode);
    }
    sendFrame(kMsgIdRegResponse, frame.header.seq, encodeRegResponse(resp));
    // 步骤 2：同 ID 重复注册 → 踢旧会话（单 ID 单会话，后到者胜；断开经事件循环投递到旧会话 poller）
    if (result.kickOld) {
        kickHandle(result.oldSession, "duplicate registration of same client id");
    }
}

// 心跳处理：刷新时间戳 → 复位 WARN 限频 → 重排精确超时窗口 → 心跳应答（回显 + 服务器时间戳）
void ServerSessionBase::handleHeartbeat(const Frame& frame) {
    // 解码（载荷 <8B → ProtocolException，由 onRecv 统一边界处理）
    const Heartbeat hb = decodeHeartbeat(frame.payload.data(), frame.payload.size());
    const uint64_t now = toolkit::getCurrentMillisecond();
    // 步骤 1：刷新心跳时间戳（原子写——快照线程「最后心跳」列数据源）与 WARN 限频标记（新周期重新可警告）
    m_stats.lastHeartbeatMs.store(now, std::memory_order_relaxed);
    m_heartbeatWarned = false;
    // 步骤 2：重排精确超时窗口（doDelayTask 单次任务：到期仍未刷新 → 断开）。
    // 取消旧任务：置空强引用，到期自动跳过（research：DelayTask 取消语义）；
    // 回调持弱引用 + 到期复查时间，心跳已刷新（取消竞态）则静默跳过
    if (m_heartbeatTimer) {
        m_heartbeatTimer->cancel();
    }
    const uint64_t timeoutMs = heartbeatTimeoutMs();
    const auto weakSelf = std::weak_ptr<ServerSessionBase>(
        std::static_pointer_cast<ServerSessionBase>(shared_from_this()));
    m_heartbeatTimer = getPoller()->doDelayTask(timeoutMs, [weakSelf, timeoutMs]() -> uint64_t {
        if (auto self = weakSelf.lock()) {
            // 到期复查：期间心跳已刷新则任务失效（心跳路径会 cancel 本任务，此处兜底判断）
            if (self->heartbeatElapsedMs() >= timeoutMs) {
                self->onHeartbeatTimeout();
            }
        }
        return 0;  // 单次任务不续期
    });
    // 步骤 3：心跳应答（回显客户端时间戳 + 服务器时间戳，客户端测 RTT；spec：心跳应答）
    HeartbeatAck ack;
    ack.clientTsMs = hb.clientTsMs;
    ack.serverTsMs = now;
    sendFrame(kMsgIdHeartbeatAck, frame.header.seq, encodeHeartbeatAck(ack));
}

// 拒绝路径（错误码 5/6）：丢弃 + 计数 + WARN；错误码 6 另回错误报告。
// 格式类错误（错误码 5）不回报告：坏客户端持续发坏帧会触发回包风暴放大（spec：解析失败丢弃计数，
// 未注册拒绝回错误码 6 为 spec 明示动作，格式类无此要求）
void ServerSessionBase::handleReject(ErrorCode code) {
    if (code == ErrorCode::NotRegistered) {
        ++m_rejectCount;
        warnLimited("unregistered session business message rejected", m_rejectCount);
        sendErrorReport(code, errorCodeDescription(code));
        return;
    }
    // 保留 ID（错误码 5，协议语义错误）：只丢弃 + 计数 + WARN
    ++m_formatErrorCount;
    warnLimited("reserved message id 0x0000 rejected", m_formatErrorCount);
}

// 帧结构解析失败：丢弃 + 计数 + WARN 限频；连续 N 次升级断开（成功一帧清零由 onRecv 路径保证）。
// CRC 失败受开关约束：默认关 = 不计入升级计数（无线/干扰环境偶发 CRC 错误不断连）。
// 全局解析失败计数先行上报（快照累计导出；口径 = 帧级失败三类——魔数/CRC/长度，
// 载荷结构非法帧已成功解码不在此列，spec 03：解析失败率 = 帧解析失败数/总帧数）；
// SYS 事件行统一在入口上报（三类失败各一行，ticket 21：SYS 承载解析失败/CRC 错误事件行，
// 与升级开关无关——展示是恒定的，断开策略是配置的）
void ServerSessionBase::handleParseFailure(FrameStatus st) {
    m_ctx->stats->onParseFailure();
    reportSysLine(parseFailureDesc(st));
    if (st == FrameStatus::CrcError && !m_ctx->config.crcFailureKick) {
        // 开关关：仅丢弃 + 限频 WARN + 单独计数（统计导出，ticket 14）
        ++m_crcFailCount;
        warnLimited("crc check failed (kick disabled)", m_crcFailCount);
        return;
    }
    // 升级路径：魔数/长度超限 + 开关开时的 CRC + 载荷结构异常（handleProtocolException）
    ++m_parseFailCount;
    warnLimited(parseFailureDesc(st), m_parseFailCount);
    kickOnParseFailureThreshold();
}

// 载荷结构非法（错误码 5）：计入升级计数（与三类解析失败同级）——防坏客户端占坑意图一致
//（spec：异常纪律——解析器异常由边界处理不向上抛；user story 25——连续失败断开防坏客户端；
// 裁定记录：ticket 12 Comments）
void ServerSessionBase::handleProtocolException(const ProtocolException& ex) {
    // 载荷结构非法：计入升级断开计数（与三类解析失败同权——防坏客户端占坑，ticket 12 裁定）；
    // 不计入全局帧解析失败计数（帧已成功解码——rxMsgs 已 +1，两口径互斥不重复）；
    // SYS 事件行（ticket 21：错误码 5 语义的诊断行，与解析失败同级展示）
    ++m_parseFailCount;
    reportSysLine(ex.what());
    warnLimited(ex.what(), m_parseFailCount);
    kickOnParseFailureThreshold();
}

// 上报 SYS 系统事件行（解析失败/CRC 错误/载荷结构非法，ticket 21）：
// 经消息行通道限速分发（与业务行共享限速窗口——坏客户端刷坏帧同样受 100 条/s 有损约束，
// 不挤爆展示）；事件行字段取失败描述 + 会话注册身份（未注册为空），
// msgId/seq/Len/hex 恒为空——失败帧无可信字段可报（TCP 组帧失败字节已消费），展示层省略
void ServerSessionBase::reportSysLine(const std::string& detail) {
    MessageLineEvent line;
    line.direction = MessageDirection::Sys;  // 系统事件行（三态之一，ticket 21）
    line.timestampMs = toolkit::getCurrentMillisecond();  // 事件时刻（服务器毫秒时钟）
    line.sourceClientId = m_ctx->registry.clientIdOf(m_handle).value_or(std::string());
    line.detail = detail;
    m_ctx->stats->onMessageLine(std::move(line));
}

// 解析失败升级断开：连续失败达阈值 → 断开（三类解析失败与载荷结构异常共用的收尾块，
// code review 标准轴：重复块抽取）
void ServerSessionBase::kickOnParseFailureThreshold() {
    if (m_parseFailCount >= m_ctx->config.parseFailureKickThreshold) {
        WarnP(this) << "parse failure threshold reached, kick session";
        safeShutdown(toolkit::SockException(toolkit::Err_other, "parse failure threshold reached"));
    }
}

// 内部错误（错误码 7 语义）：丢弃 + 计数 + WARN，不断开（bad_alloc 等资源压力下断开会加剧问题）
void ServerSessionBase::handleInternalError(const std::string& detail) {
    ++m_internalErrorCount;
    const uint64_t now = toolkit::getCurrentMillisecond();
    if (now - m_lastWarnTs >= 1000) {  // 与解析失败共享限频窗口
        m_lastWarnTs = now;
        WarnP(this) << "internal error: " << detail << ", count=" << m_internalErrorCount;
    }
}

// 限频 WARN：同会话 1 秒窗口内至多打印一条（防日志风暴；spec：解析失败 WARN 限频）。
// 所有失败分类共享窗口——混合失败场景可能丢失部分分类明细，防风暴优先
void ServerSessionBase::warnLimited(const char* what, uint64_t count) {
    const uint64_t now = toolkit::getCurrentMillisecond();
    if (now - m_lastWarnTs < 1000) {
        return;
    }
    m_lastWarnTs = now;
    WarnP(this) << what << ", count=" << count;
}

// 发送一帧（编码 + 入发送队列）。发送纪律：仅限 poller 线程调用；BufferRaw 持有独立拷贝，
// 发送队列生命周期独立于本函数栈（research：Buffer 复用语义与两级发送队列）。
// BufferRaw 构造为 protected——须经工厂 create() 分配再 assign（ZLToolKit 对象池惯例）
void ServerSessionBase::sendFrame(uint16_t msgId, uint32_t seq, std::string_view payload) {
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = msgId;
    header.seq = seq;
    const std::vector<uint8_t> frame = encodeFrame(header, payload);
    // 会话统计：发送字节/消息累计（完整线上帧字节数；发送队列入队即计——监控口径与 socket 写量一致）
    m_stats.txBytes.fetch_add(frame.size(), std::memory_order_relaxed);
    ++m_stats.txMsgs;
    auto buf = toolkit::BufferRaw::create(frame.size());
    buf->assign(reinterpret_cast<const char*>(frame.data()), frame.size());
    send(std::move(buf));
}

// 重载：控制消息编码产物（vector 载荷）发送——视图转换复用主实现
void ServerSessionBase::sendFrame(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload) {
    sendFrame(msgId, seq,
              std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
}

// 路由投递：Router 经目标会话 async 投递后在目标 poller 线程调用（发送纪律同 sendFrame——
// 跨线程 send 不安全，spec：发送一律在 poller 线程执行）；复用编码发送主实现。
// 报文记录（ticket 22）：TX 完整帧进环形缓冲——消息行 TX 预留无生产者，记录层先接线
//（投递方向完整报文服务导出；每条投递一记录，会话 ID = 目标会话注册身份）；
// 帧头按发送侧构造（与 sendFrame 编码一致：ver 协议版本、flags 恒 0——发送侧无 flags 概念）
void ServerSessionBase::deliverFrame(uint16_t msgId, uint32_t seq, const std::vector<uint8_t>& payload) {
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = msgId;
    header.seq = seq;
    m_ctx->recorder->record(MessageDirection::Tx, toolkit::getCurrentMillisecond(),
                            m_ctx->registry.clientIdOf(m_handle).value_or(std::string()),
                            header, payload.data(), payload.size());
    sendFrame(msgId, seq, payload);
}

// 发送错误报告（0x0005；payload：错误码 + 可选描述）
void ServerSessionBase::sendErrorReport(ErrorCode code, const std::string& desc) {
    ErrorReport report;
    report.errorCode = code;
    report.description = desc;
    sendFrame(kMsgIdErrorReport, 0, encodeErrorReport(report));
}

// 心跳超时断开（双触发路径幂等：onManager 兜底 / doDelayTask 窗口）：
// 标记 + 线程安全断开（safeShutdown 投递到 poller 线程执行，onManager 遍历中不可直接 shutdown）
void ServerSessionBase::onHeartbeatTimeout() {
    if (m_heartbeatTimeoutKicked) {
        return;  // 已标记断开（双路径竞态保护）
    }
    m_heartbeatTimeoutKicked = true;
    // 全局心跳超时计数（统计聚合器；每次超时断开 +1，快照累计导出）
    m_ctx->stats->onHeartbeatTimeout();
    WarnP(this) << "heartbeat timeout, kick session";
    safeShutdown(toolkit::SockException(toolkit::Err_timeout, "heartbeat timeout"));
}

uint64_t ServerSessionBase::heartbeatElapsedMs() const {
    return toolkit::getCurrentMillisecond() -
           m_stats.lastHeartbeatMs.load(std::memory_order_relaxed);
}

uint64_t ServerSessionBase::heartbeatTimeoutMs() const {
    return static_cast<uint64_t>(m_ctx->config.heartbeatTimeoutSec) * 1000ULL;
}

// 广播会话事件（clientId/clientType 经注册表查询；未注册 clientId 为空、类型为未知哨兵；
// peek 对端地址；协议随事件携带——ticket 18 客户端管理页占位行协议列，ticket 20 类型列）
void ServerSessionBase::emitEvent(SessionEventType type, std::string reason) {
    SessionEvent ev;
    ev.type = type;
    if (const auto id = m_ctx->registry.clientIdOf(m_handle)) {
        ev.clientId = *id;
    }
    if (const auto clientType = m_ctx->registry.clientTypeOf(m_handle)) {
        ev.clientType = *clientType;  // 已注册会话携带注册载荷类型；未注册保持未知哨兵
    }
    ev.peerIp = get_peer_ip();
    ev.peerPort = get_peer_port();
    ev.protocol = protocolName();
    ev.reason = std::move(reason);
    m_ctx->dispatcher->dispatch(ev);
}

// 投递断开会话命令（踢旧/引擎踢出共用）：定位会话对象后经事件循环投递到其 poller 线程执行。
// 发送纪律：跨线程命令一律经 EventPoller::async 投递（spec）；闭包持强引用保证任务执行时会话存活
void ServerSessionBase::kickHandle(SessionHandle handle, const std::string& reason) {
    const auto session = m_ctx->findSession(handle);
    if (!session) {
        return;  // 目标会话已断开（竞态窗口内自然消失），无需动作
    }
    session->async([session, reason]() {
        session->shutdown(toolkit::SockException(toolkit::Err_other, reason));
    });
}

// ---- ServerTcpSession ----

ServerTcpSession::ServerTcpSession(const toolkit::Socket::Ptr& sock) : ServerSessionBase(sock) {}

ServerTcpSession::~ServerTcpSession() = default;

// 注入上下文：先按配置的最大包长构建组帧器（构造时配置尚不可得），再走基类注入
void ServerTcpSession::attachContext(std::shared_ptr<SessionContext> ctx) {
    m_assembler = std::make_unique<FrameAssembler>(ctx->config.maxPacketBytes);
    ServerSessionBase::attachContext(std::move(ctx));
}

// TCP 收包入口：组帧器重组半包/粘包 → 逐帧分发；异常边界在帧级——单帧解析/处理异常
// 丢弃该帧 + 计数 + WARN，同批缓冲内的后续完整帧继续处理（spec：丢弃该帧+计数；
// code review 规格轴：原整窗 try/catch 会吞掉异常后的剩余帧且不计数）
void ServerTcpSession::onRecv(const toolkit::Buffer::Ptr& buf) {
    // 会话统计：接收字节累计（组帧前原始读量——含半包与坏帧字节，与 socket 收量一致）
    m_stats.rxBytes.fetch_add(buf->size(), std::memory_order_relaxed);
    // Buffer::data() 为 char*（ZLToolKit 读缓冲）；组帧器按字节流解析（uint8_t*），此处仅类型转换
    m_assembler->feed(reinterpret_cast<const uint8_t*>(buf->data()), buf->size());
    Frame frame;
    FrameStatus st;
    // 组帧循环：Ok 处理完整帧（成功一帧清零升级计数 + 接收消息累计，spec：连续失败成功清零）；
    // 失败分类计数 + WARN 限频（handleParseFailure 内部升级断开判定）
    while ((st = m_assembler->extract(frame)) != FrameStatus::NeedMoreData) {
        if (st == FrameStatus::Ok) {
            m_parseFailCount = 0;
            ++m_stats.rxMsgs;
            try {
                // 处理延迟计时起点：帧解码成功（含 CRC 校验）即起表（spec：解析→路由完成处计时）
                handleFrame(frame, std::chrono::steady_clock::now());
            } catch (const ProtocolException& ex) {
                // 载荷结构非法（错误码 5）：由边界处理（丢弃 + 计数 + WARN，不向上抛）
                handleProtocolException(ex);
            } catch (const std::bad_alloc& ex) {
                // 内存耗尽：按内部错误（错误码 7 语义）处理，不断开
                handleInternalError(std::string("bad_alloc: ") + ex.what());
            } catch (const std::exception& ex) {
                // 兜底：解析/处理路径的意外异常不得击穿 onRecv（spec：不向上抛）
                handleInternalError(ex.what());
            }
        } else {
            handleParseFailure(st);
        }
    }
}

// ---- ServerUdpSession ----

ServerUdpSession::ServerUdpSession(const toolkit::Socket::Ptr& sock) : ServerSessionBase(sock) {}

ServerUdpSession::~ServerUdpSession() = default;

// UDP 收包入口：单 datagram = 一帧（同一解析器 decodeDatagram，spec：UDP 与 TCP 同一解析器）；
// 统一异常边界同 TCP
void ServerUdpSession::onRecv(const toolkit::Buffer::Ptr& buf) {
    try {
        // 会话统计：接收字节累计（datagram 量——含解析失败帧，与 socket 收量一致）
        m_stats.rxBytes.fetch_add(buf->size(), std::memory_order_relaxed);
        Frame frame;
        // Buffer::data() 为 char*（ZLToolKit 读缓冲）；解析器按字节流解析（uint8_t*），此处仅类型转换
        const FrameStatus st = decodeDatagram(reinterpret_cast<const uint8_t*>(buf->data()),
                                              buf->size(), frame, m_ctx->config.maxPacketBytes);
        if (st == FrameStatus::Ok) {
            m_parseFailCount = 0;  // 成功一帧清零（同 TCP）
            ++m_stats.rxMsgs;      // 接收消息累计（解析成功帧数）
            // 处理延迟计时起点：datagram 解码成功（含 CRC 校验）即起表（同 TCP）
            handleFrame(frame, std::chrono::steady_clock::now());
        } else {
            handleParseFailure(st);
        }
    } catch (const ProtocolException& ex) {
        handleProtocolException(ex);
    } catch (const std::bad_alloc& ex) {
        handleInternalError(std::string("bad_alloc: ") + ex.what());
    } catch (const std::exception& ex) {
        handleInternalError(ex.what());
    }
}

}  // namespace nexalink
