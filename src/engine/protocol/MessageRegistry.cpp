/**
 * @file MessageRegistry.cpp
 * @brief 消息 ID 注册表实现：内置 const 表（控制消息 5 条 + 业务示例 3 项）。
 *
 * @project NexaLink Server
 */

#include "MessageRegistry.h"

#include <utility>  // pair

namespace nexalink {

namespace {

// 内置 ID→名称注册表（const 表；spec：控制消息 5 条 + 业务示例 ID 区完整表 6 项——
// 数值分配随 ticket 15 填充，与 spec Further Notes / config/routes.json 示例同步）。
const std::pair<uint16_t, std::string_view> kMessageNames[] = {
    {kMsgIdRegRequest, "RegRequest"},
    {kMsgIdRegResponse, "RegResponse"},
    {kMsgIdHeartbeat, "Heartbeat"},
    {kMsgIdHeartbeatAck, "HeartbeatAck"},
    {kMsgIdErrorReport, "ErrorReport"},
    {kMsgIdPositionUpdate, "PositionUpdate"},
    {kMsgIdControlCommand, "ControlCommand"},
    {kMsgIdWeaponEvent, "WeaponEvent"},
    {kMsgIdFormationState, "FormationState"},
    {kMsgIdEntityState, "EntityState"},
    {kMsgIdTrackBatch, "TrackBatch"},
};

}  // namespace

// 表项少（11 项），线性扫描即可；未命中返回 nullopt（监控页显示原始十六进制，spec：用户区不映射名称）
std::optional<std::string_view> lookupMessageName(uint16_t msgId) {
    for (const auto& [id, name] : kMessageNames) {
        if (id == msgId) {
            return name;
        }
    }
    return std::nullopt;
}

}  // namespace nexalink
