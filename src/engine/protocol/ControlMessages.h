/**
 * @file ControlMessages.h
 * @brief 控制消息编解码：5 条协议管理消息（注册/心跳/错误报告）的载荷结构编解码。
 *
 * 职责边界：本模块只做载荷的布局编解码与结构校验（长度不足/前缀越界 → ProtocolException 错误码 5）；
 * 语义校验在注册状态机（session/SessionRegistry）——ID 字符集/长度（错误码 2）、
 * 分组存在性（错误码 3）、帧版本（错误码 1）。与 FrameCodec「只做帧结构不承载语义」同构。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "MessageRegistry.h"    // 控制消息 ID 常量（编码时填充帧头 MsgId 用）
#include "ProtocolException.h"  // ErrorCode / ProtocolException（载荷结构非法抛出）

namespace nexalink {

// 客户端类型（注册请求载荷 1B 枚举；spec：仿真节点/显示终端/传感器/通用）。
// 未知枚举值解码后原样保留（容忍未知类型，与帧头 Flags 忽略未知位同一向前兼容哲学）
enum class ClientType : uint8_t {
    SimNode = 0,  // 仿真节点
    Display = 1,  // 显示终端
    Sensor = 2,   // 传感器
    Generic = 3,  // 通用
};

// 注册请求（0x0001，客户端→服务器）载荷：ClientId(1B len + ≤32B) + 分组名(同格式) + 客户端类型(1B)。
// 载荷字段与 spec 控制消息表一致；长度/字符集语义校验在注册状态机（错误码 2/3）
struct RegRequest {
    std::string clientId;    // 客户端 ID（自报身份，1B len 前缀 + UTF-8；上限 32B 由状态机裁决）
    std::string groupName;   // 分组名（同格式；须存在于组列表，状态机裁决）
    uint8_t clientType = 0;  // 客户端类型（ClientType 枚举值；未知值原样保留）
};

// 注册应答（0x0002，服务器→客户端）载荷：结果码(1B) + 服务器帧协议版本(1B) + 服务器时间戳(8B) + 可选错误描述(1B len + ≤64B)
struct RegResponse {
    ErrorCode errorCode = ErrorCode::Ok;  // 结果码（spec 8 个错误码共用）
    uint8_t serverVersion = 0;            // 服务器帧协议版本（客户端核对用）
    uint64_t serverTsMs = 0;              // 服务器时间戳（8B 大端，毫秒；基准由生成方约定）
    std::string description;              // 可选错误描述（≤64B，可空；编码侧防御性截断）
};

// 心跳（0x0003，客户端→服务器）载荷：客户端时间戳(8B)
struct Heartbeat {
    uint64_t clientTsMs = 0;  // 客户端时间戳（8B 大端，毫秒；回显供客户端测 RTT）
};

// 心跳应答（0x0004，服务器→客户端）载荷：回显客户端时间戳(8B) + 服务器时间戳(8B)
struct HeartbeatAck {
    uint64_t clientTsMs = 0;  // 回显客户端时间戳（原样回传，供客户端测往返）
    uint64_t serverTsMs = 0;  // 服务器时间戳（8B 大端，毫秒）
};

// 错误报告（0x0005，服务器→客户端）载荷：错误码(1B) + 可选描述(1B len + ≤64B)
struct ErrorReport {
    ErrorCode errorCode = ErrorCode::Ok;  // 错误码（spec 8 个错误码共用）
    std::string description;              // 可选错误描述（≤64B，可空）
};

// ---- 解码（载荷字节 → 结构）----
// 全部解码函数：载荷结构非法（长度不足/前缀声明越界）→ 抛 ProtocolException（错误码 5）。
// 语义上限（ID/分组 ≤32B、描述 ≤64B）不在解码层强制——分别由状态机（错误码 2/3）与生成侧保证。

// 解码注册请求载荷（布局：len+id / len+group / type）
RegRequest decodeRegRequest(const uint8_t* payload, size_t size);

// 解码注册应答载荷（固定段 10B + 可选描述；size == 10 视为无描述）
RegResponse decodeRegResponse(const uint8_t* payload, size_t size);

// 解码心跳载荷（须 ≥8B，取客户端时间戳）
Heartbeat decodeHeartbeat(const uint8_t* payload, size_t size);

// 解码心跳应答载荷（须 ≥16B：回显时间戳 + 服务器时间戳）
HeartbeatAck decodeHeartbeatAck(const uint8_t* payload, size_t size);

// 解码错误报告载荷（错误码 1B + 可选描述；size == 1 视为无描述）
ErrorReport decodeErrorReport(const uint8_t* payload, size_t size);

// ---- 编码（结构 → 载荷字节，不含帧头/CRC）----
// 编码侧防御：字符串超过 255B（1B 长度前缀装不下）→ 抛 ProtocolException；
// 描述超过 64B → 截断（生成侧应保证，截断仅防御）。

// 编码注册请求载荷
std::vector<uint8_t> encodeRegRequest(const RegRequest& msg);

// 编码注册应答载荷（固定段 10B + 描述前缀，空描述 = len 0）
std::vector<uint8_t> encodeRegResponse(const RegResponse& msg);

// 编码心跳载荷（8B 时间戳）
std::vector<uint8_t> encodeHeartbeat(const Heartbeat& msg);

// 编码心跳应答载荷（16B：回显 + 服务器时间戳）
std::vector<uint8_t> encodeHeartbeatAck(const HeartbeatAck& msg);

// 编码错误报告载荷（错误码 + 描述前缀，空描述 = len 0）
std::vector<uint8_t> encodeErrorReport(const ErrorReport& msg);

}  // namespace nexalink
