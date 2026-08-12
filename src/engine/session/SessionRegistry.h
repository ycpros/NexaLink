/**
 * @file SessionRegistry.h
 * @brief 会话注册表与注册状态机：单 ID 单会话、注册校验（ID/分组/版本）与未注册拒绝。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "protocol/FrameCodec.h"       // kFrameProtocolVersion（注册应答携带服务器版本）
#include "protocol/Identifier.h"       // isValidIdentifier（注册校验；路由层共用同一规则）
#include "protocol/MessageRegistry.h"  // classifyMessage（未注册拒绝的消息类别判定）
#include "protocol/ProtocolException.h"  // ErrorCode

namespace nexalink {

// 会话句柄：会话层分配的不透明标识（ticket 12 接入 ZLToolKit Session 时由其映射），
// 本模块只做身份映射与状态裁定，不持有网络对象
using SessionHandle = uint64_t;

// 注册结果：处理注册请求的产出（会话层据此组装注册应答载荷并发送，ticket 12 接线）
struct RegistrationResult {
    ErrorCode errorCode = ErrorCode::Ok;              // 结果码（spec 8 个错误码之一）
    uint8_t serverVersion = kFrameProtocolVersion;    // 服务器帧协议版本（应答载荷字段，客户端核对）
    uint64_t serverTsMs = 0;                          // 服务器时间戳（应答载荷字段，毫秒）
    bool kickOld = false;                             // 是否踢出旧会话（同 ID 重复注册，单 ID 单会话）
    SessionHandle oldSession = 0;                     // 被踢旧会话句柄（kickOld 为真时有效）
};

// SessionRegistry 是会话身份注册表与注册状态机（纯逻辑，不依赖 ZLToolKit；spec 单元 seam 之一）。
// 身份模型：未注册会话只允许控制消息（业务/用户区消息 → 错误码 6，保留 ID → 错误码 5）；
// 注册校验（帧版本 → 错误码 1、ID 字符集/长度 → 错误码 2、分组存在性 → 错误码 3）通过后锁定身份；
// 单 ID 单会话：同 ID 重复注册踢旧会话（后到者胜），旧会话身份立即失效，连接断开由会话层 shutdown。
// 线程安全：内部互斥锁保护——多 poller 线程（spec：workerThreads 可配）的会话注册/断开/查询并发访问。
// 锁粒度：单次 map 操作（O(1)），临界区不调用外部回调；clientIdOf 返回拷贝，调用方无锁外悬垂风险。
class SessionRegistry {
public:
    // 构造。validGroups: 合法分组名集合（routes.json 组列表，ticket 15 配置层注入；
    // 注册校验与路由匹配共用同一数据源，spec：组列表在 routes.json）
    explicit SessionRegistry(std::unordered_set<std::string> validGroups);

    // 处理注册请求（会话层 onRecv 内调用；本函数不抛协议异常——全部拒绝路径走错误码返回）。
    // session: 发起注册的会话句柄；clientId/groupName/clientType: 注册请求解码字段；
    // frameVer: 注册帧头 Ver 字段（不符 → 错误码 1，连接不中断，客户端可升级后重试）；
    // nowMs: 当前时间（毫秒，注册应答时间戳字段用）。
    // 返回注册结果（错误码 + 服务器版本 + 应答时间戳 + 是否踢旧会话）。
    // 身份锁定语义：同句柄重复注册 = 覆盖更新分组/类型（不踢自己）；换 ID 重注册 = 释放旧 ID 重新注册。
    RegistrationResult registerSession(SessionHandle session, const std::string& clientId,
                                       const std::string& groupName, uint8_t clientType,
                                       uint8_t frameVer, uint64_t nowMs);

    // 判定一帧消息在会话当前身份状态下的处理资格（会话层 onRecv 分派前调用）。
    // 未注册会话的业务/用户区消息 → 错误码 6（spec：未注册拒绝）；保留 ID → 错误码 5；
    // 控制消息与已注册会话的业务消息 → nullopt（可处理，路由层随后裁决）。
    std::optional<ErrorCode> rejectReason(SessionHandle session, uint16_t msgId) const;

    // 查询会话已注册的客户端 ID（未注册返回 nullopt）。
    // 返回值是拷贝（字符串 ≤32B），锁内取数锁外使用安全。
    std::optional<std::string> clientIdOf(SessionHandle session) const;

    // 按客户端 ID 定位会话（引擎断开会话/路由层目标解析用；不存在返回 nullopt）
    std::optional<SessionHandle> findClient(const std::string& clientId) const;

    // 查询会话注册时锁定的分组（路由来源匹配用；未注册返回 nullopt）。
    // 返回值为拷贝（字符串 ≤32B），锁内取数锁外使用安全。
    std::optional<std::string> groupOf(SessionHandle session) const;

    // 查询会话注册时锁定的客户端类型（监控展示用；未注册返回 nullopt）。
    // 返回值为注册载荷原值字节（未知枚举值原样保留——容忍未知类型，与解码哲学一致），
    // 调用方以 kClientTypeUnknown（engine.h）表示未注册
    std::optional<uint8_t> clientTypeOf(SessionHandle session) const;

    // 查询某组的全部在线会话句柄（路由目标组展开用；组名不存在/无在线成员返回空）。
    // 返回值为拷贝（句柄集合），锁内取数锁外使用安全。
    std::vector<SessionHandle> handlesInGroup(const std::string& groupName) const;

    // 全部已注册会话句柄（路由 ALL 目标与 defaultAction=broadcast 展开用）。
    // 返回值为拷贝（句柄集合），锁内取数锁外使用安全。
    std::vector<SessionHandle> allRegisteredHandles() const;

    // 断开清理：移除会话的注册身份（TCP 断开回调 / UDP 超时回收时调用）。
    // 仅当该 ID 的持有者仍是本句柄时移除——被踢旧会话的清理不得误删顶替者身份（单 ID 单会话）。
    void removeSession(SessionHandle session);

    // 在线已注册会话数（ticket 14 统计层聚合用；断开即弃，无历史）
    size_t registeredCount() const;

private:
    // 注册条目：ClientId 的持有者与注册时锁定的身份详情（分组/类型供监控展示与路由）
    struct Entry {
        SessionHandle handle;    // 持有该 ID 的会话句柄
        std::string groupName;   // 注册时锁定的分组（组列表校验通过）
        uint8_t clientType;      // 注册时锁定的客户端类型（原值保留，未知值容忍）
    };

    mutable std::mutex m_mutex;                  // 保护以下两个表（多 poller 线程并发访问，ticket 12 起）
    std::unordered_map<std::string, Entry> m_byClientId;          // ClientId → 注册条目（单 ID 单会话）
    std::unordered_map<SessionHandle, std::string> m_byHandle;    // 会话句柄 → ClientId（反向索引）
    std::unordered_set<std::string> m_validGroups;                // 合法分组名集合（构造注入，注册校验用）
};

}  // namespace nexalink
