/**
 * @file ClientsConfig.h
 * @brief clients.json 加载与校验：预置客户端元数据（可选配置，缺失/空均允许）。
 *
 * 职责边界：本模块负责 clients.json 的读取与结构校验（fail-fast）——键（客户端 ID）
 * 格式与值（元数据对象）类型；值内字段不做深度校验（自由元数据）。MVP 仅承载与校验，
 * 内容消费（监控展示预置信息）随 GUI 展示切片接入，注册流程不依赖此表（spec：
 * 客户端 ID 以注册时自报为准）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <optional>
#include <string>
#include <unordered_map>

#include "config/ServerConfig.h"  // ConfigFieldError（配置错误结构化返回）

namespace nexalink {

// 预置客户端元数据（clients.json 值对象；MVP 展示辅助信息，注册校验不依赖）
struct ClientMeta {
    std::string name;  // 显示名（可选，缺省空；监控展示辅助）
    std::string type;  // 客户端类型描述（可选，缺省空；监控展示辅助）
};

// clients.json 解析结果（预置元数据表：客户端 ID → 元数据）
struct ClientsConfig {
    std::unordered_map<std::string, ClientMeta> clients;  // 客户端 ID → 元数据（键已校验合法格式）
};

// 加载并校验 clients.json（可选配置，spec：预置客户端元数据可选、MVP 允许空）。
// path: clients.json 路径（引擎按 configDir 拼出，见 config/ConfigPaths.h）。
// 文件缺失 / 为空对象 → 成功（空配置，正常启动）；JSON 非法 / 顶层非对象 /
// 键非合法客户端 ID（[A-Za-z0-9_-] 1–32）/ 值非对象 → 首个错误（fail-fast，配置错误纪律）。
// 成功返回 nullopt 并填充 out。
std::optional<ConfigFieldError> loadClientsConfig(const std::string& path, ClientsConfig& out);

}  // namespace nexalink
