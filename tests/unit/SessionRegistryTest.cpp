/**
 * @file SessionRegistryTest.cpp
 * @brief 注册状态机与单 ID 单会话注册表单元测试实现。
 *
 * 覆盖 ticket 11 验收点 2–6：未注册拒绝（错误码 6）/ 注册校验（ID 2、分组 3）/
 * 同 ID 踢旧 / 版本不符（错误码 1 不硬断）/ 32B 边界。
 *
 * @project NexaLink Server
 */

#include "SessionRegistryTest.h"

#include <string>

#include "protocol/ControlMessages.h"  // ClientType（注册辅助默认参数）
#include "session/SessionRegistry.h"   // 注册状态机与注册表

using namespace nexalink;

// ---- 文件级测试辅助 ----

// 构造注册表：组列表取 routes.json 示例值（SIM/RADAR/DISPLAY，spec：组列表在 routes.json）
static SessionRegistry makeRegistry() {
    return SessionRegistry({"SIM", "RADAR", "DISPLAY"});
}

// 合法注册调用辅助（错误码 0 + 锁定身份的公共断言）
static RegistrationResult registerOk(SessionRegistry& reg, SessionHandle session,
                                     const std::string& clientId, const std::string& groupName,
                                     uint8_t clientType = static_cast<uint8_t>(ClientType::SimNode)) {
    return reg.registerSession(session, clientId, groupName, clientType, kFrameProtocolVersion, 1000);
}

// ---- 未注册拒绝（验收点 2）----

// 未注册会话的业务/用户区消息 → 错误码 6（spec：未注册会话业务消息丢弃 + 回错误码 6，不断开）
void SessionRegistryTest::rejectUnregisteredBusiness() {
    SessionRegistry reg = makeRegistry();
    // 业务区（内置示例 0x1001 / 区下限 0x1000）
    QCOMPARE(static_cast<int>(reg.rejectReason(1, 0x1001).value()),
             static_cast<int>(ErrorCode::NotRegistered));
    QCOMPARE(static_cast<int>(reg.rejectReason(1, 0x1000).value()),
             static_cast<int>(ErrorCode::NotRegistered));
    // 用户自定义区（0xF001）
    QCOMPARE(static_cast<int>(reg.rejectReason(1, 0xF001).value()),
             static_cast<int>(ErrorCode::NotRegistered));
}

// 未注册会话的控制消息一律可处理（spec：未注册仅收发控制消息——注册/心跳均放行）
void SessionRegistryTest::controlMessagesAllowedWhenUnregistered() {
    SessionRegistry reg = makeRegistry();
    QVERIFY(!reg.rejectReason(1, kMsgIdRegRequest).has_value());
    QVERIFY(!reg.rejectReason(1, kMsgIdHeartbeat).has_value());
}

// 保留 ID（0x0000）→ 消息格式错误（错误码 5，协议语义错误）
void SessionRegistryTest::reservedIdRejected() {
    SessionRegistry reg = makeRegistry();
    QCOMPARE(static_cast<int>(reg.rejectReason(1, 0x0000).value()),
             static_cast<int>(ErrorCode::BadMessageFormat));
}

// ---- 注册成功与身份锁定（验收点 3）----

// 合法注册：错误码 0、身份锁定（clientIdOf 与 findClient 双向一致、计数 1）
void SessionRegistryTest::registerSuccessLocksIdentity() {
    SessionRegistry reg = makeRegistry();
    const RegistrationResult r = registerOk(reg, 7, "SIM-01", "SIM");
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(!r.kickOld);
    // 身份锁定：会话侧可查 ID、ID 侧可定位会话
    QCOMPARE(reg.clientIdOf(7).value_or(""), "SIM-01");
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(7));
    QCOMPARE(reg.registeredCount(), size_t(1));
    // 注册后业务消息放行（见 registeredSessionAllowsBusiness 详细断言）
    QVERIFY(!reg.rejectReason(7, 0x1001).has_value());
}

// ID 非法：空串/非法字符/超长 → 错误码 2，身份不锁定
void SessionRegistryTest::registerInvalidClientId() {
    SessionRegistry reg = makeRegistry();
    // 空串（长度 0 < 1）
    RegistrationResult r = reg.registerSession(1, "", "SIM", 0, kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::InvalidClientId));
    // 非法字符：空格、点号、中文 UTF-8（非 ASCII 字节）、感叹号
    for (const char* bad : {" ", "SIM.01", "\xE4\xB8\xAD", "SIM-01!"}) {
        r = reg.registerSession(1, bad, "SIM", 0, kFrameProtocolVersion, 1000);
        QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::InvalidClientId));
    }
    // 超长（33B > 32）
    r = reg.registerSession(1, std::string(33, 'a'), "SIM", 0, kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::InvalidClientId));
    // 全部拒绝路径：身份均未锁定
    QVERIFY(!reg.clientIdOf(1).has_value());
    QCOMPARE(reg.registeredCount(), size_t(0));
}

// 分组非法/不存在 → 错误码 3（spec：违反 → 错误码 3，与分组不存在同一码）
void SessionRegistryTest::registerGroupNotFound() {
    SessionRegistry reg = makeRegistry();
    // 分组非法字符（点号）
    RegistrationResult r = reg.registerSession(1, "SIM-01", "SIM.GROUP", 0, kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::GroupNotFound));
    // 分组格式合法但不存在于组列表
    r = reg.registerSession(1, "SIM-01", "NOPE", 0, kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::GroupNotFound));
    // 身份未锁定
    QVERIFY(!reg.clientIdOf(1).has_value());
    QCOMPARE(reg.registeredCount(), size_t(0));
}

// ---- 同 ID 重复注册踢旧（验收点 4）----

// 同 ID 重复注册：新注册成功、旧会话被标记踢出（后到者胜，单 ID 单会话）
void SessionRegistryTest::duplicateRegisterKicksOld() {
    SessionRegistry reg = makeRegistry();
    // 旧会话先注册
    const RegistrationResult first = registerOk(reg, 1, "SIM-01", "SIM");
    QCOMPARE(static_cast<int>(first.errorCode), static_cast<int>(ErrorCode::Ok));
    // 新会话同 ID 再注册：新成功、旧被踢、旧会话句柄返回
    const RegistrationResult second = registerOk(reg, 2, "SIM-01", "RADAR");
    QCOMPARE(static_cast<int>(second.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(second.kickOld);
    QCOMPARE(second.oldSession, SessionHandle(1));
    // 单 ID 单会话：ID 归新会话、旧会话身份失效（业务消息按未注册拒绝）
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(2));
    QVERIFY(!reg.clientIdOf(1).has_value());
    QCOMPARE(static_cast<int>(reg.rejectReason(1, 0x1001).value()),
             static_cast<int>(ErrorCode::NotRegistered));
    QCOMPARE(reg.registeredCount(), size_t(1));
}

// 被踢旧会话的断开清理不得误删顶替者身份（旧会话 TCP 断开回调晚于新注册到达）
void SessionRegistryTest::kickedSessionCleanupKeepsNew() {
    SessionRegistry reg = makeRegistry();
    registerOk(reg, 1, "SIM-01", "SIM");
    registerOk(reg, 2, "SIM-01", "RADAR");  // 顶替
    // 旧会话断开清理：ID 已归新会话，不得移除新会话身份
    reg.removeSession(1);
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(2));
    QCOMPARE(reg.clientIdOf(2).value_or(""), "SIM-01");
    QCOMPARE(reg.registeredCount(), size_t(1));
}

// 断开清理释放身份：ID 释放后可被再次注册（重连场景）
void SessionRegistryTest::removeSessionReleasesIdentity() {
    SessionRegistry reg = makeRegistry();
    registerOk(reg, 1, "SIM-01", "SIM");
    reg.removeSession(1);
    QVERIFY(!reg.findClient("SIM-01").has_value());
    QVERIFY(!reg.clientIdOf(1).has_value());
    QCOMPARE(reg.registeredCount(), size_t(0));
    // 释放后可被重新注册
    const RegistrationResult r = registerOk(reg, 2, "SIM-01", "SIM");
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(2));
}

// ---- 版本不符（验收点 5）----

// 帧版本不符的注册请求：错误码 1 + 服务器版本号；连接不中断——身份不锁定、注册表原状态不变
void SessionRegistryTest::versionMismatchReturnsError1() {
    SessionRegistry reg = makeRegistry();
    // 已有一会话在线：验证版本不符不破坏注册表
    registerOk(reg, 1, "SIM-01", "SIM");
    // 旧版本帧（Ver=2，与 kFrameProtocolVersion=1 不符）发起注册
    const RegistrationResult r =
        reg.registerSession(2, "SIM-02", "SIM", 0, 2, 2000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::VersionMismatch));
    QCOMPARE(r.serverVersion, uint8_t(kFrameProtocolVersion));  // 应答携带服务器版本供客户端核对
    QCOMPARE(r.serverTsMs, uint64_t(2000));
    // 连接不中断：不锁定身份、不踢任何会话、注册表原状态不变
    QVERIFY(!reg.clientIdOf(2).has_value());
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(1));
    QCOMPARE(reg.registeredCount(), size_t(1));
    // 升级后重试成功（spec：客户端可升级后重试）
    const RegistrationResult retry = registerOk(reg, 2, "SIM-02", "SIM");
    QCOMPARE(static_cast<int>(retry.errorCode), static_cast<int>(ErrorCode::Ok));
    QCOMPARE(reg.findClient("SIM-02").value_or(0), SessionHandle(2));
}

// ---- 长度边界（验收点 6）----

// 客户端 ID 与分组名长度上限（32 字节）：1B/32B 成功、33B 拒绝（错误码 2/3）
void SessionRegistryTest::identifierLengthBoundary() {
    SessionRegistry reg = makeRegistry();
    // 1B 与 32B 的 ID 均合法
    RegistrationResult r = registerOk(reg, 1, std::string(1, 'a'), "SIM");
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    r = registerOk(reg, 2, std::string(32, 'a'), "SIM");
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    // 33B ID → 错误码 2
    r = reg.registerSession(3, std::string(33, 'a'), "SIM", 0, kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::InvalidClientId));
    // 分组名 32B（合法组列表内）成功；33B → 错误码 3
    r = registerOk(reg, 4, std::string(32, 'b'), std::string(32, 'c'));
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::GroupNotFound));  // 32B 但不在组列表
    // 把 32B 组名放进合法集合后成功
    SessionRegistry bigGroup({"G" + std::string(31, 'a')});
    r = registerOk(bigGroup, 4, std::string(32, 'b'), "G" + std::string(31, 'a'));
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    r = bigGroup.registerSession(5, std::string(32, 'b'), "G" + std::string(32, 'a'), 0,
                                 kFrameProtocolVersion, 1000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::GroupNotFound));  // 33B 组名非法
}

// 静态校验函数：合法/非法字符集逐项（含下划线/连字符/数字/大小写字母）
void SessionRegistryTest::isValidIdentifierCases() {
    QVERIFY(SessionRegistry::isValidIdentifier("a"));
    QVERIFY(SessionRegistry::isValidIdentifier("A-Z_0"));
    QVERIFY(SessionRegistry::isValidIdentifier("SIM-01"));
    QVERIFY(SessionRegistry::isValidIdentifier(std::string(32, 'x')));
    QVERIFY(!SessionRegistry::isValidIdentifier(""));
    QVERIFY(!SessionRegistry::isValidIdentifier(std::string(33, 'x')));
    QVERIFY(!SessionRegistry::isValidIdentifier("has space"));
    QVERIFY(!SessionRegistry::isValidIdentifier("dot.in"));
    QVERIFY(!SessionRegistry::isValidIdentifier("\xE4\xB8\xAD"));  // UTF-8 中文（非 ASCII 字节）
    QVERIFY(!SessionRegistry::isValidIdentifier("slash/slash"));
}

// ---- 已注册会话放行 ----

// 已注册会话的业务/用户区消息可处理（路由层随后裁决，状态机不拦截）
void SessionRegistryTest::registeredSessionAllowsBusiness() {
    SessionRegistry reg = makeRegistry();
    registerOk(reg, 7, "SIM-01", "SIM");
    QVERIFY(!reg.rejectReason(7, 0x1001).has_value());
    QVERIFY(!reg.rejectReason(7, 0x2201).has_value());
    QVERIFY(!reg.rejectReason(7, 0xF001).has_value());
}

// ---- 同句柄重复注册 ----

// 同句柄重复注册：覆盖更新分组/类型，不踢自己（幂等锁定）
void SessionRegistryTest::sameHandleReregisterUpdates() {
    SessionRegistry reg = makeRegistry();
    registerOk(reg, 1, "SIM-01", "SIM");
    const RegistrationResult r =
        reg.registerSession(1, "SIM-01", "RADAR", static_cast<uint8_t>(ClientType::Sensor),
                            kFrameProtocolVersion, 2000);
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(!r.kickOld);  // 不踢自己
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(1));
    QCOMPARE(reg.registeredCount(), size_t(1));
    // 会话 2 注册同 ID：应踢会话 1（此时身份正常归属会话 1）
    const RegistrationResult kick = registerOk(reg, 2, "SIM-01", "SIM");
    QVERIFY(kick.kickOld);
    QCOMPARE(kick.oldSession, SessionHandle(1));
}

// 同句柄换 ID 重注册：释放旧 ID 重新注册——旧 ID 条目不得残留（单 ID 单会话对称语义）
void SessionRegistryTest::sameHandleReregisterDifferentId() {
    SessionRegistry reg = makeRegistry();
    registerOk(reg, 1, "SIM-01", "SIM");
    // 换 ID 重注册（注册后锁定身份，换 ID 视为释放旧身份）
    const RegistrationResult r = registerOk(reg, 1, "SIM-02", "RADAR");
    QCOMPARE(static_cast<int>(r.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(!r.kickOld);
    // 旧 ID 释放：不可再按 SIM-01 定位；新 ID 锁定且计数不虚增
    QVERIFY(!reg.findClient("SIM-01").has_value());
    QCOMPARE(reg.findClient("SIM-02").value_or(0), SessionHandle(1));
    QCOMPARE(reg.clientIdOf(1).value_or(""), "SIM-02");
    QCOMPARE(reg.registeredCount(), size_t(1));
    // 释放的旧 ID 可被其他会话注册（不冲突）
    const RegistrationResult other = registerOk(reg, 2, "SIM-01", "SIM");
    QCOMPARE(static_cast<int>(other.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(!other.kickOld);
    QCOMPARE(reg.findClient("SIM-01").value_or(0), SessionHandle(2));
    QCOMPARE(reg.registeredCount(), size_t(2));
}
