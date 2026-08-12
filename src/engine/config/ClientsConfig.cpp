/**
 * @file ClientsConfig.cpp
 * @brief clients.json 加载与校验实现：可选元数据表（nlohmann/json，vendored）。
 *
 * @project NexaLink Server
 */

#include "ClientsConfig.h"

#include <filesystem>  // exists（缺失判定：可选文件，文件不存在 = 空配置）
#include <utility>     // move

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：配置解析（spec：nlohmann/json 单头）

#include "config/JsonFileLoader.h"      // loadJsonFile（三份配置共用文件读取）
#include "protocol/Identifier.h"        // isValidIdentifier（客户端 ID 格式校验）

namespace nexalink {

// 加载并校验 clients.json：缺失 → 空配置；存在则校验顶层对象 + 键（客户端 ID 格式）+ 值（元数据对象）
std::optional<ConfigFieldError> loadClientsConfig(const std::string& path, ClientsConfig& out) {
    out.clients.clear();
    // 文件缺失 = 空配置（可选文件，spec：MVP 允许空）；存在但不可读等其余文件级错误照常报错
    if (!std::filesystem::exists(path)) {
        return std::nullopt;
    }
    nlohmann::json j;
    if (auto err = loadJsonFile(path, j)) {
        return err;
    }
    if (!j.is_object()) {
        return ConfigFieldError{"", "顶层应为 JSON 对象"};
    }
    // 逐条预置客户端：键 = 客户端 ID（须与注册自报同格式，保证预置元数据可匹配注册），
    // 值 = 元数据对象（自由字段——MVP 不深度校验，避免 schema 未定前过度约束）
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (!isValidIdentifier(it.key())) {
            return ConfigFieldError{it.key(), "客户端 ID 格式错误：[A-Za-z0-9_-] 1–32"};
        }
        if (!it.value().is_object()) {
            return ConfigFieldError{it.key(), "类型错误：元数据应为对象"};
        }
        ClientMeta meta;
        // 可选字段 name/type（字符串；缺失/类型不符时保持默认空串——元数据宽容解析，
        // 只校验容器结构，字段级错误不阻断启动）
        if (it.value().contains("name") && it.value()["name"].is_string()) {
            meta.name = it.value()["name"].get<std::string>();
        }
        if (it.value().contains("type") && it.value()["type"].is_string()) {
            meta.type = it.value()["type"].get<std::string>();
        }
        out.clients.emplace(it.key(), std::move(meta));
    }
    return std::nullopt;
}

}  // namespace nexalink
