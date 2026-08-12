/**
 * @file SessionRegistry.cpp
 * @brief 会话注册表与注册状态机实现：注册校验、身份锁定与同 ID 踢旧。
 *
 * @project NexaLink Server
 */

#include "SessionRegistry.h"

#include <utility>  // move

namespace nexalink {

SessionRegistry::SessionRegistry(std::unordered_set<std::string> validGroups)
    : m_validGroups(std::move(validGroups)) {}

// 处理注册请求：版本 → ID 校验 → 分组校验 → 踢旧 → 锁定身份（顺序与 spec 错误码优先级一致）
RegistrationResult SessionRegistry::registerSession(SessionHandle session, const std::string& clientId,
                                                    const std::string& groupName, uint8_t clientType,
                                                    uint8_t frameVer, uint64_t nowMs) {
    RegistrationResult result;
    result.serverVersion = kFrameProtocolVersion;
    result.serverTsMs = nowMs;

    // 版本/ID/分组校验只读 m_validGroups，与身份表无关：先于加锁执行，缩短临界区
    // 步骤 1：帧版本不符 → 错误码 1（spec：注册请求回错误码 1 不硬断，客户端可升级后重试；
    // 身份不锁定、不踢任何会话——连接不中断由「不抛异常 + 状态不变」保证）
    if (frameVer != kFrameProtocolVersion) {
        result.errorCode = ErrorCode::VersionMismatch;
        return result;
    }
    // 步骤 2：客户端 ID 校验（字符集 [A-Za-z0-9_-]，长度 1–32）→ 错误码 2
    if (!isValidIdentifier(clientId)) {
        result.errorCode = ErrorCode::InvalidClientId;
        return result;
    }
    // 步骤 3：分组名校验（同字符集/长度规则；违反或不存在于组列表 → 错误码 3，spec 合并为同一码）
    if (!isValidIdentifier(groupName) || m_validGroups.count(groupName) == 0) {
        result.errorCode = ErrorCode::GroupNotFound;
        return result;
    }
    // 以下身份表变更全程持锁（跨线程并发注册/断开安全，ticket 12：多 poller 会话层）
    std::lock_guard<std::mutex> lock(m_mutex);
    // 步骤 4：同 ID 已被其他会话持有 → 踢旧（单 ID 单会话，后到者胜）。
    // 旧会话身份立即移除（其后续业务消息按未注册拒绝）；连接断开由会话层 shutdown（spec：踢 TCP 用 shutdown）
    const auto existing = m_byClientId.find(clientId);
    if (existing != m_byClientId.end() && existing->second.handle != session) {
        result.kickOld = true;
        result.oldSession = existing->second.handle;
        m_byHandle.erase(existing->second.handle);
        m_byClientId.erase(existing);
    }
    // 步骤 5：释放本句柄已持有的其他 ID（同句柄换 ID 重注册 = 释放旧身份重新注册；
    // 否则 m_byClientId 残留孤儿条目——注册后即锁定身份，一会话至多持有一个 ID）
    const auto owned = m_byHandle.find(session);
    if (owned != m_byHandle.end() && owned->second != clientId) {
        const auto ownedEntry = m_byClientId.find(owned->second);
        if (ownedEntry != m_byClientId.end() && ownedEntry->second.handle == session) {
            m_byClientId.erase(ownedEntry);
        }
    }
    // 步骤 6：锁定身份（同句柄同 ID 重复注册 → 覆盖更新分组/类型，不踢自己）
    m_byClientId[clientId] = Entry{session, groupName, clientType};
    m_byHandle[session] = clientId;
    result.errorCode = ErrorCode::Ok;
    return result;
}

// 判定消息处理资格：控制消息一律放行；保留 ID 按格式错误；业务/用户区消息须已注册（错误码 6）
std::optional<ErrorCode> SessionRegistry::rejectReason(SessionHandle session, uint16_t msgId) const {
    // 保留 ID 与控制消息的判定与身份表无关，先短路避免加锁（业务/用户区才查注册状态）
    switch (classifyMessage(msgId)) {
    case MessageClass::Control:
        // 控制消息：未注册会话也允许收发（spec：未注册仅收发控制消息）
        return std::nullopt;
    case MessageClass::Reserved:
        // 保留 ID（0x0000）：协议语义错误 → 消息格式错误（错误码 5）
        return ErrorCode::BadMessageFormat;
    case MessageClass::Business:
    case MessageClass::UserDefined:
        break;
    }
    // 业务/用户区消息：须已注册（spec：未注册会话的业务消息丢弃 + 计数 + 回错误码 6，不断开）
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_byHandle.find(session) != m_byHandle.end()) {
        return std::nullopt;
    }
    return ErrorCode::NotRegistered;
}

// 查询已注册 ClientId；返回拷贝（锁内取数锁外使用安全，跨线程注册/断开不会造成悬垂视图）
std::optional<std::string> SessionRegistry::clientIdOf(SessionHandle session) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byHandle.find(session);
    if (it == m_byHandle.end()) {
        return std::nullopt;
    }
    return it->second;
}

// 按 ClientId 定位会话句柄（引擎断开会话/路由层目标展开用；不存在返回 nullopt）
std::optional<SessionHandle> SessionRegistry::findClient(const std::string& clientId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byClientId.find(clientId);
    if (it == m_byClientId.end()) {
        return std::nullopt;
    }
    return it->second.handle;
}

// 查询会话锁定分组：句柄 → ClientId（m_byHandle）→ Entry（m_byClientId），两表恒等成对维护
std::optional<std::string> SessionRegistry::groupOf(SessionHandle session) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byHandle.find(session);
    if (it == m_byHandle.end()) {
        return std::nullopt;
    }
    const auto entry = m_byClientId.find(it->second);
    if (entry == m_byClientId.end()) {
        return std::nullopt;  // 理论不可达（两表由 registerSession/removeSession 成对维护）
    }
    return entry->second.groupName;
}

// 查询会话锁定客户端类型：句柄 → ClientId（m_byHandle）→ Entry（m_byClientId），
// 与 groupOf 同构（两表恒等成对维护）
std::optional<uint8_t> SessionRegistry::clientTypeOf(SessionHandle session) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byHandle.find(session);
    if (it == m_byHandle.end()) {
        return std::nullopt;
    }
    const auto entry = m_byClientId.find(it->second);
    if (entry == m_byClientId.end()) {
        return std::nullopt;  // 理论不可达（两表由 registerSession/removeSession 成对维护）
    }
    return entry->second.clientType;
}

// 组展开：遍历身份表收集分组匹配的会话句柄（组小、在线会话少，线性扫描即可；
// 路由目标解析在源会话 poller 线程，锁内取数锁外使用）
std::vector<SessionHandle> SessionRegistry::handlesInGroup(const std::string& groupName) const {
    std::vector<SessionHandle> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& pr : m_byClientId) {
        if (pr.second.groupName == groupName) {
            out.push_back(pr.second.handle);
        }
    }
    return out;
}

// 全量展开：收集全部注册会话句柄（ALL 目标 / defaultAction=broadcast 用）
std::vector<SessionHandle> SessionRegistry::allRegisteredHandles() const {
    std::vector<SessionHandle> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    out.reserve(m_byHandle.size());
    for (const auto& pr : m_byHandle) {
        out.push_back(pr.first);
    }
    return out;
}

// 断开清理：仅移除「本句柄仍持有」的条目——被踢旧会话断开时 ID 已归顶替者，不得误删（单 ID 单会话）
void SessionRegistry::removeSession(SessionHandle session) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byHandle.find(session);
    if (it == m_byHandle.end()) {
        return;
    }
    // 该 ID 的持有者仍是本句柄才移除条目；反向索引无条件清理（本句柄的注册身份已不复存在）
    const auto cit = m_byClientId.find(it->second);
    if (cit != m_byClientId.end() && cit->second.handle == session) {
        m_byClientId.erase(cit);
    }
    m_byHandle.erase(it);
}

// 在线已注册会话数（注册表条目数，与 m_byHandle 恒等——条目成对维护）
size_t SessionRegistry::registeredCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_byClientId.size();
}

}  // namespace nexalink
