/**
 * @file ProtocolException.cpp
 * @brief 协议异常实现：构造函数转发原因描述给基类。
 *
 * @project NexaLink Server
 */

#include "ProtocolException.h"

namespace nexalink {

// 构造：原因描述转发给 std::runtime_error（what() 供日志 WARN 打印与调试定位）
ProtocolException::ProtocolException(const std::string& reason) : std::runtime_error(reason) {}

}  // namespace nexalink
