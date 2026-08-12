/**
 * @file HexFormat.h
 * @brief 消息行截断 hex 工具：载荷前 64B 大写 hex + 省略标记（展示行性能有界）。
 *
 * 引擎侧单一来源：Router（RX 业务行）与 ServerSession（SYS 事件行）共用；
 * 口径与 tx_cli 载荷预览一致（前 64B 大写 hex，超长追加 "..."）——监控展示约定统一。
 * 纯内联无状态：GUI/tx_cli 可复用的展示格式工具，不依赖任何引擎状态。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>  // uint8_t / size_t
#include <string>

namespace nexalink {

// 截断 hex 上限（字节）：展示行性能有界——64B 载荷 → 128 hex 字符 + 省略标记，
// 行文本长度恒定有界（spec：载荷前 64B + 省略标记，展示行性能有界）
inline constexpr size_t kPayloadHexLimitBytes = 64;

// 生成截断 hex：载荷前 64B 大写 hex（每字节 2 字符），超长追加 "..."；空载荷返回空串。
// data: 载荷指针；len: 载荷长度（截断判定依据，Len 列另由事件字段承载原始长度）。
// 返回 hex 字符串（截断时长度 = 64*2+3 = 131，恒有界）
inline std::string truncatePayloadHex(const uint8_t* data, size_t len) {
    if (len == 0) {
        return std::string();
    }
    const size_t preview = len > kPayloadHexLimitBytes ? kPayloadHexLimitBytes : len;
    std::string hex;
    hex.reserve(preview * 2 + 3);
    static const char kDigits[] = "0123456789ABCDEF";  // 大写 hex（与 tx_cli 预览约定一致）
    for (size_t i = 0; i < preview; ++i) {
        hex += kDigits[data[i] >> 4];
        hex += kDigits[data[i] & 0x0F];
    }
    if (len > preview) {
        hex += "...";  // 省略标记：超长载荷截断，展示行不携带完整报文（完整报文走报文记录 22）
    }
    return hex;
}

}  // namespace nexalink
