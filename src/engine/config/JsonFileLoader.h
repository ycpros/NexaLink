/**
 * @file JsonFileLoader.h
 * @brief JSON 配置文件读取（server.json / routes.json 共用；失败返回结构化错误）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <fstream>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：配置解析（spec：nlohmann/json 单头）

#include "config/ServerConfig.h"  // ConfigFieldError（结构化错误返回）

namespace nexalink {

// 读取 JSON 文件：文件不存在/不可读 → 文件级错误；JSON 语法非法 → 解析错误（含 byte 偏移）。
// 两个配置加载器（server.json / routes.json）共用，错误语义一致（fail-fast 返回首个错误）；
// 模板化（ticket 24）：out 可为普通 json（启动校验路径）或 ordered_json（写回路径——
// 读入即保留原键序，ConfigWriter 写回键序保持的前提）。operator>> 对流解析的 json 类型
// 无约束（nlohmann 模板流实现），任意 basic_json 变体均可读取
template <typename JsonT>
inline std::optional<ConfigFieldError> loadJsonFile(const std::string& path, JsonT& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return ConfigFieldError{"", "配置文件不存在或不可读: " + path};
    }
    try {
        in >> out;
    } catch (const nlohmann::json::parse_error& ex) {
        // JSON 语法非法：报错位置（byte 偏移）辅助定位
        return ConfigFieldError{"", "JSON 语法错误: " + std::string(ex.what())};
    }
    return std::nullopt;
}

}  // namespace nexalink
