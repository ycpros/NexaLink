/**
 * @file MessageRegistry.h
 * @brief 消息 ID 注册表：ID 三分区判定、内置 ID→名称注册表（控制消息 + 业务示例）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace nexalink {

// ---- 消息 ID 三分区（spec：0x0000 保留 / 控制 0x0001–0x0FFF / 业务 0x1000–0xEFFF / 用户 0xF000–0xFFFF）----

inline constexpr uint16_t kControlMsgMin = 0x0001;   // 控制消息区下限（含）
inline constexpr uint16_t kControlMsgMax = 0x0FFF;   // 控制消息区上限（含）
inline constexpr uint16_t kBusinessMsgMin = 0x1000;  // 业务消息区下限（内置示例区，含）
inline constexpr uint16_t kBusinessMsgMax = 0xEFFF;  // 业务消息区上限（含）
inline constexpr uint16_t kUserMsgMin = 0xF000;      // 用户自定义区下限（含）
inline constexpr uint16_t kUserMsgMax = 0xFFFF;      // 用户自定义区上限（含）

// ---- 控制消息 ID（spec 控制消息表 5 条）----

inline constexpr uint16_t kMsgIdRegRequest = 0x0001;   // 注册请求（客户端→服务器）
inline constexpr uint16_t kMsgIdRegResponse = 0x0002;  // 注册应答（服务器→客户端）
inline constexpr uint16_t kMsgIdHeartbeat = 0x0003;    // 心跳（客户端→服务器）
inline constexpr uint16_t kMsgIdHeartbeatAck = 0x0004; // 心跳应答（服务器→客户端）
inline constexpr uint16_t kMsgIdErrorReport = 0x0005;  // 错误报告（服务器→客户端）

// ---- 内置业务示例 ID（完整表：spec 明示 3 项 + ticket 15 补全原型消息名 3 项；
//      数值分配与 routes.json 示例规则同步，见 spec Further Notes）----

inline constexpr uint16_t kMsgIdPositionUpdate = 0x1001;   // 位置更新（原型 PositionUpdate）
inline constexpr uint16_t kMsgIdControlCommand = 0x1002;   // 控制指令（原型 ControlCommand，示例规则 3 引用）
inline constexpr uint16_t kMsgIdWeaponEvent = 0x1101;      // 武器事件（原型 WeaponEvent）
inline constexpr uint16_t kMsgIdFormationState = 0x1201;   // 编队状态（原型 FormationState）
inline constexpr uint16_t kMsgIdEntityState = 0x1203;      // 实体状态（原型 EntityState）
inline constexpr uint16_t kMsgIdTrackBatch = 0x2201;       // 航迹批（原型 TrackBatch，示例规则 2 引用）

// 消息类别（ID 分区判定结果；spec：三段分区 + 0x0000 保留）
enum class MessageClass {
    Reserved,     // 0x0000 保留（非法 ID）
    Control,      // 0x0001–0x0FFF 控制消息（协议自身管理消息）
    Business,     // 0x1000–0xEFFF 业务消息（内置示例区）
    UserDefined,  // 0xF000–0xFFFF 用户自定义区
};

// 判定消息 ID 所属分区（constexpr 编译期可评估；会话层/路由层共用，单一来源避免漂移）
constexpr MessageClass classifyMessage(uint16_t msgId) {
    if (msgId == 0) {
        return MessageClass::Reserved;
    }
    if (msgId <= kControlMsgMax) {
        return MessageClass::Control;
    }
    if (msgId <= kBusinessMsgMax) {
        return MessageClass::Business;
    }
    return MessageClass::UserDefined;
}

// 查询内置 ID→名称注册表（监控显示与路由校验用；未知 ID 返回 nullopt，展示层显示 "0xXXXX" 原始形式）。
// 表内容见 MessageRegistry.cpp kMessageNames（const 表：控制消息 5 条 + 业务示例 3 项）。
std::optional<std::string_view> lookupMessageName(uint16_t msgId);

}  // namespace nexalink
