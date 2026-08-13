/**
 * @file RuleMatcher.h
 * @brief 路由规则模型与匹配器：routes.json 加载校验（fail-fast）与优先级首条匹配（纯逻辑）。
 *
 * 职责边界：本模块是路由层的数据结构与纯逻辑部分（spec 单元 seam：RuleMatcher）——
 * 配置解析校验、规则匹配、命中结果（可观测数据）的载体；不含网络投递（Router）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：validateRoutesConfig 入参（内存文档校验）

#include "config/ServerConfig.h"    // ConfigFieldError（配置错误结构化返回）
#include "protocol/Identifier.h"    // isValidIdentifier（组名/src/targets 格式校验）
#include "protocol/MessageRegistry.h"  // classifyMessage（控制区/保留 ID 豁免与校验）

namespace nexalink {

// 默认行为（无规则匹配时对消息的处理；routes.json 顶层 defaultAction）
enum class DefaultAction {
    Drop,       // 丢弃 + 计数（缺省默认；spec：drop 默认）
    Broadcast,  // 广播给全部已注册业务会话（不含来源）
    Log,        // 只写日志不转发（spec：log——只写日志不转发）
};

// 路由规则（routes.json 规则行解析结果；加载后按 priority 稳定升序排序）
struct RouteRule {
    int priority = 0;                // 优先级（数值小优先；同优先级保持文件顺序，取先写者）
    std::optional<uint16_t> msgId;   // 消息 ID（nullopt = 通配 "*"，匹配全部业务区/用户区消息）
    std::optional<std::string> src;  // 来源（nullopt 或 "*" = ANY；否则先按客户端 ID 精确、后按组名匹配）
    std::vector<std::string> targets;  // 目标列表（客户端 ID / 组名 / "ALL" 混写；组名须在组列表）
    bool enabled = true;             // 启用状态（schema 可选字段，缺省 true 兼容现有 routes.json；
                                     // false = 跳过匹配但仍参与启动校验——防禁用规避控制区 ID 校验）
};

// 路由配置（routes.json 解析结果；groups 是注册校验与路由目标展开共用的数据源，spec）
struct RouteConfig {
    std::unordered_set<std::string> groups;              // 组列表（注册校验数据源；组名不得为保留字 "ALL"）
    DefaultAction defaultAction = DefaultAction::Drop;   // 无规则匹配时的默认行为（缺省 drop）
    std::vector<RouteRule> rules;                        // 规则表（已按 priority 稳定升序排序；下标即展示用序号）
};

// 路由匹配结果（可观测数据：监控/日志显示命中的规则——优先级 + 规则序号，spec）
struct RouteMatch {
    bool matched = false;  // 是否命中规则（一条消息一个确定结果，spec：优先级升序首条命中）
    int ruleIndex = -1;    // 命中规则在规则表中的序号（0 起，展示用；未命中为 -1）
    int priority = -1;     // 命中规则的优先级（展示用；未命中为 -1）
};

// 解析规则 msgId 字符串："*" 全通配 → out=nullopt 并返回 true；"0xXXXX"（0x/0X 前缀，
// 1–4 位十六进制，≤ 0xFFFF）→ 值；其余格式非法返回 false。
// 启动校验（parseRule）与 GUI 编辑对话框共用，单一来源不漂移（ticket 24）
bool parseMsgIdText(const std::string& s, std::optional<uint16_t>& out);

// 校验规则目标元素合法性（三选一）："ALL" 广播关键字 / 组列表中的组名 / 合法客户端 ID 格式
//（动态 ID 存在性运行时判定——启动校验只能验格式）。启动校验（parseRule 步骤 4）与
// GUI 编辑对话框共用，单一来源不漂移（ticket 24——与 parseMsgIdText 同模式）
bool isValidRuleTarget(const std::string& target, const std::unordered_set<std::string>& groups);

// 加载并校验 routes.json（fail-fast，spec：配置错误启动失败）。
// path: routes.json 路径。成功返回 nullopt 并填充 out（rules 已按优先级排序）；
// 失败返回首个错误（field 为 JSON 路径如 "rules[2].msgId"，reason 含规则位置与中文详情）。
// 校验范围（ticket 13 验收）：顶层 groups（必填字符串数组，元素为合法 ID 格式且非保留字 "ALL"）/
// defaultAction（可选，缺省 drop，值 ∈ drop|broadcast|log）/ rules（可选数组，缺省空；
// 每行 priority 必填整数、msgId 必填（"*" 或 0x 前缀十六进制；保留/控制区 ID 报错且错误信息含规则位置）、
// src 可选（合法 ID 格式或 "*"）、targets 必填非空数组（元素 = ALL | 组名 | 合法客户端 ID 格式）、
// enabled 可选布尔（缺省 true，ticket 23）——全部字段校验不因 enabled=false 豁免（防禁用规避校验）。
std::optional<ConfigFieldError> loadRoutesConfig(const std::string& path, RouteConfig& out);

// 校验路由配置文档（内存形态；ticket 24 保存写回前复用启动同一套校验链——
// loadRoutesConfig = loadJsonFile + validateRoutesConfig，两份校验路径单一一处不漂移）。
// j: 路由配置文档（顶层对象；普通 json 读入或 ordered_json 转换均可）；out: 校验通过时
// 填充解析结果（rules 已按优先级稳定排序）。失败返回首个错误（与 loadRoutesConfig 相同
// 语义：field 为 JSON 路径，reason 含规则位置与中文详情——GUI 保存失败对话框数据源）。
// 校验范围与 loadRoutesConfig 完全一致（控制区 ID 豁免 fail-fast / msgId 格式 / 组存在性 /
// 目标合法 / enabled 类型），启动与保存对同一文档的判定永不漂移。
std::optional<ConfigFieldError> validateRoutesConfig(const nlohmann::json& j, RouteConfig& out);

// 规则匹配（纯逻辑，spec 单元 seam：RuleMatcher）。
// msgId: 帧消息 ID；srcClientId/srcGroup: 来源会话的注册身份（客户端 ID 与分组）。
// 匹配语义（spec：优先级升序首条命中，一个消息一个确定结果）：控制区/保留 ID 硬性豁免（永不匹配）；
// 消息 ID 具体十六进制或全通配 "*"（匹配全部业务区/用户区消息）；来源三态——
// 空或 "*" = ANY，否则先按客户端 ID 精确、后按组名（组全部成员）；
// 禁用规则（enabled=false）跳过匹配——视为不在规则表中，消息落到后续规则或 defaultAction；
// 未命中返回 matched=false。
RouteMatch matchRule(const RouteConfig& cfg, uint16_t msgId,
                     const std::optional<std::string>& srcClientId,
                     const std::optional<std::string>& srcGroup);

}  // namespace nexalink
