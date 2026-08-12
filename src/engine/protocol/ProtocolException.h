/**
 * @file ProtocolException.h
 * @brief 协议错误码枚举与协议异常：消息层解析失败（载荷结构非法）的统一抛出类型。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

namespace nexalink {

// 错误码（注册应答与错误报告共用；spec：0 成功 / 1 版本不匹配 / 2 客户端 ID 格式非法 /
// 3 分组不存在 / 4 服务器已满 / 5 消息格式错误 / 6 未注册拒绝 / 7 内部错误）
enum class ErrorCode : uint8_t {
    Ok = 0,               // 成功
    VersionMismatch = 1,  // 版本不匹配
    InvalidClientId = 2,  // 客户端 ID 格式非法
    GroupNotFound = 3,    // 分组不存在
    ServerFull = 4,       // 服务器已满
    BadMessageFormat = 5, // 消息格式错误
    NotRegistered = 6,    // 未注册拒绝
    Internal = 7,         // 内部错误
};

// ProtocolException 是消息层解析异常（spec 异常纪律：解析器抛 ProtocolException 携错误码 5，
// 由会话层 onRecv 统一 try/catch 边界捕获——丢弃该帧 + 计数 + WARN，不向上抛）。
// 帧结构层（FrameCodec）用返回码而非异常（半包/失败分类是正常控制流），异常仅用于载荷语义解析。
// 线程安全：无状态（仅携带原因字符串），异常对象可在任意线程构造与传播。
class ProtocolException : public std::runtime_error {
public:
    // reason: 失败原因描述（进日志，供 WARN 限频打印与调试定位）
    explicit ProtocolException(const std::string& reason);
    // 协议错误码：固定错误码 5（消息格式错误——载荷结构非法统一归口，spec：解析器异常错误码 5）
    ErrorCode errorCode() const noexcept { return ErrorCode::BadMessageFormat; }
};

}  // namespace nexalink
