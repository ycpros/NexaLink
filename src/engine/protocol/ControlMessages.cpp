/**
 * @file ControlMessages.cpp
 * @brief 控制消息编解码实现：5 条消息载荷的布局读写（1B 长度前缀 + 大端时间戳）。
 *
 * @project NexaLink Server
 */

#include "ControlMessages.h"

#include <string_view>

#include "FrameCodec.h"  // readBigEndianU64 / writeBigEndianU64（8B 时间戳字段）

namespace nexalink {

namespace {

// 可选错误描述长度上限（spec：1B len + ≤64B；编码侧防御性截断基准）
inline constexpr size_t kDescriptionMaxLen = 64;

// 读 1B 长度前缀 + 字节串；前缀声明越界 → ProtocolException（载荷结构非法，错误码 5）。
// 语义上限（ID/分组 32B、描述 64B）不在本层强制——职责边界见 ControlMessages.h 头注释。
// payload/size: 载荷区字节；offset: 当前读取位置（跨字段游标，调用方维护）
static std::string readLenPrefixed(const uint8_t* payload, size_t size, size_t& offset) {
    // 步骤 1：长度前缀 1B——不足即结构非法（缺字段，错误码 5）
    if (offset + 1 > size) {
        throw ProtocolException("载荷长度不足：缺少 1B 长度前缀");
    }
    const size_t len = payload[offset];
    ++offset;
    // 步骤 2：前缀声明长度越界——剩余字节装不下（错误码 5；本层不 enforce 32/64B 语义上限）
    if (offset + len > size) {
        throw ProtocolException("载荷长度不足：长度前缀声明越界");
    }
    std::string out(reinterpret_cast<const char*>(payload + offset), len);
    offset += len;
    return out;
}

// 写 1B 长度前缀 + 字节串；超过 255B（1B 前缀装不下）→ ProtocolException（编码侧防御）
static void writeLenPrefixed(std::vector<uint8_t>& out, std::string_view s) {
    if (s.size() > 255) {
        throw ProtocolException("字符串超长：1B 长度前缀装不下");
    }
    out.push_back(static_cast<uint8_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

// 描述字段编码：截断至 64B spec 上限后复用长度前缀写入（生成侧应保证，截断仅防御）
static void writeDescription(std::vector<uint8_t>& out, const std::string& description) {
    writeLenPrefixed(out, std::string_view(description).substr(0, kDescriptionMaxLen));
}

}  // namespace

// 解码注册请求：两个长度前缀字段 + 1B 客户端类型（布局：len+id / len+group / type）
RegRequest decodeRegRequest(const uint8_t* payload, size_t size) {
    size_t offset = 0;
    RegRequest msg;
    msg.clientId = readLenPrefixed(payload, size, offset);
    msg.groupName = readLenPrefixed(payload, size, offset);
    // 类型字段固定 1B：缺尾 → 结构非法（错误码 5）；未知枚举值原样保留（容忍未知类型）
    if (offset + 1 > size) {
        throw ProtocolException("注册请求载荷长度不足：缺少客户端类型字段");
    }
    msg.clientType = payload[offset];
    return msg;
}

// 编码注册请求：两个长度前缀字段 + 1B 客户端类型
std::vector<uint8_t> encodeRegRequest(const RegRequest& msg) {
    std::vector<uint8_t> out;
    writeLenPrefixed(out, msg.clientId);
    writeLenPrefixed(out, msg.groupName);
    out.push_back(msg.clientType);
    return out;
}

// 解码注册应答：固定段 10B（结果码 1 + 版本 1 + 时间戳 8）+ 可选描述（有剩余字节时按前缀读取）
RegResponse decodeRegResponse(const uint8_t* payload, size_t size) {
    // 固定段长度：结果码 1B + 服务器版本 1B + 服务器时间戳 8B = 10B
    constexpr size_t kFixedLen = 10;
    if (size < kFixedLen) {
        throw ProtocolException("注册应答载荷长度不足：固定段须 10B");
    }
    RegResponse msg;
    msg.errorCode = static_cast<ErrorCode>(payload[0]);
    msg.serverVersion = payload[1];
    msg.serverTsMs = readBigEndianU64(payload + 2);
    // 剩余字节为可选错误描述（1B len + ≤64B）；size == 10 视为无描述
    if (size > kFixedLen) {
        size_t offset = kFixedLen;
        msg.description = readLenPrefixed(payload, size, offset);
    }
    return msg;
}

// 编码注册应答：固定段 10B + 描述前缀（空描述 = len 0 前缀，解码侧与无描述等价）
std::vector<uint8_t> encodeRegResponse(const RegResponse& msg) {
    std::vector<uint8_t> out;
    out.reserve(10 + msg.description.size() + 1);
    out.push_back(static_cast<uint8_t>(msg.errorCode));
    out.push_back(msg.serverVersion);
    out.resize(out.size() + 8);
    writeBigEndianU64(out.data() + 2, msg.serverTsMs);
    writeDescription(out, msg.description);
    return out;
}

// 解码心跳：载荷须 ≥8B（客户端时间戳 8B 大端）
Heartbeat decodeHeartbeat(const uint8_t* payload, size_t size) {
    if (size < 8) {
        throw ProtocolException("心跳载荷长度不足：须 8B 客户端时间戳");
    }
    Heartbeat msg;
    msg.clientTsMs = readBigEndianU64(payload);
    return msg;
}

// 编码心跳：8B 客户端时间戳
std::vector<uint8_t> encodeHeartbeat(const Heartbeat& msg) {
    std::vector<uint8_t> out(8);
    writeBigEndianU64(out.data(), msg.clientTsMs);
    return out;
}

// 解码心跳应答：载荷须 ≥16B（回显客户端时间戳 8B + 服务器时间戳 8B）
HeartbeatAck decodeHeartbeatAck(const uint8_t* payload, size_t size) {
    if (size < 16) {
        throw ProtocolException("心跳应答载荷长度不足：须 16B（回显 + 服务器时间戳）");
    }
    HeartbeatAck msg;
    msg.clientTsMs = readBigEndianU64(payload);
    msg.serverTsMs = readBigEndianU64(payload + 8);
    return msg;
}

// 编码心跳应答：16B（回显客户端时间戳 + 服务器时间戳）
std::vector<uint8_t> encodeHeartbeatAck(const HeartbeatAck& msg) {
    std::vector<uint8_t> out(16);
    writeBigEndianU64(out.data(), msg.clientTsMs);
    writeBigEndianU64(out.data() + 8, msg.serverTsMs);
    return out;
}

// 解码错误报告：错误码 1B + 可选描述（size == 1 视为无描述）
ErrorReport decodeErrorReport(const uint8_t* payload, size_t size) {
    if (size < 1) {
        throw ProtocolException("错误报告载荷长度不足：缺少错误码");
    }
    ErrorReport msg;
    msg.errorCode = static_cast<ErrorCode>(payload[0]);
    if (size > 1) {
        size_t offset = 1;
        msg.description = readLenPrefixed(payload, size, offset);
    }
    return msg;
}

// 编码错误报告：错误码 + 描述前缀（空描述 = len 0 前缀）
std::vector<uint8_t> encodeErrorReport(const ErrorReport& msg) {
    std::vector<uint8_t> out;
    out.reserve(1 + msg.description.size() + 1);
    out.push_back(static_cast<uint8_t>(msg.errorCode));
    writeDescription(out, msg.description);
    return out;
}

}  // namespace nexalink
