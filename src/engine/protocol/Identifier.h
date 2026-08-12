/**
 * @file Identifier.h
 * @brief 客户端 ID / 分组名格式校验：字符集与长度规则（注册状态机与路由规则校验共用）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstddef>
#include <string_view>

namespace nexalink {

// 客户端 ID / 分组名长度上限（spec：字符集 [A-Za-z0-9_-]，长度 1–32）
inline constexpr size_t kMaxIdentifierLen = 32;

// 校验客户端 ID / 分组名（字符集 [A-Za-z0-9_-]，长度 1–32；spec：违反 → 错误码 2/3）。
// 非 ASCII 字节（≥0x80，如 UTF-8 中文）逐字节不匹配字符集，天然被拒，无需显式解码。
// 独立头 + inline：注册状态机（session）与路由规则校验（router）共用，避免跨模块静态方法耦合
inline bool isValidIdentifier(std::string_view id) {
    if (id.empty() || id.size() > kMaxIdentifierLen) {
        return false;
    }
    for (char c : id) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

}  // namespace nexalink
