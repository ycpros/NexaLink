/**
 * @file RuleMatcher.cpp
 * @brief 路由规则模型实现：routes.json 加载校验与优先级首条匹配。
 *
 * @project NexaLink Server
 */

#include "RuleMatcher.h"

#include <algorithm>  // stable_sort
#include <utility>    // move

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：配置解析（spec：nlohmann/json 单头）

#include "config/JsonFileLoader.h"  // loadJsonFile（server.json / routes.json 共用）

namespace nexalink {

namespace {

// 规则位置描述（错误信息含规则位置——优先级 + 序号，ticket 13 验收；JSON 路径含序号，
// 描述含优先级，两者齐备）
static std::string rulePosition(size_t index, int priority) {
    return "rules[" + std::to_string(index) + "](priority=" + std::to_string(priority) + ")";
}

// 解析并校验一条规则（下标 index 用于错误定位；groups 供 targets 组名判定）。
// 校验顺序：priority → msgId → src → targets → enabled，返回首个错误（fail-fast）；
// enabled 的校验放在最后（缺省 true 不阻断既有字段校验）——全部字段校验
// 不因 enabled=false 豁免（ticket 23：防禁用规避控制区 ID 校验）
static std::optional<ConfigFieldError> parseRule(const nlohmann::json& r, size_t index,
                                                 const std::unordered_set<std::string>& groups,
                                                 RouteRule& out) {
    if (!r.is_object()) {
        return ConfigFieldError{"rules[" + std::to_string(index) + "]",
                                "类型错误：规则应为对象"};
    }
    const std::string path = "rules[" + std::to_string(index) + "]";
    // 步骤 1：priority 必填整数（范围 0–1000000；负数/超上限为配置错误）
    if (!r.contains("priority")) {
        return ConfigFieldError{path + ".priority", "缺少必需字段"};
    }
    if (!r["priority"].is_number_integer()) {
        return ConfigFieldError{path + ".priority", "类型错误：应为整数"};
    }
    const int64_t p = r["priority"].get<int64_t>();
    if (p < 0 || p > 1000000) {
        return ConfigFieldError{path + ".priority", "取值范围错误：应在 0–1000000 之间"};
    }
    out.priority = static_cast<int>(p);
    // 步骤 2：msgId 必填字符串（"*" 全通配或 0x 前缀十六进制；保留/控制区 ID 报错——
    // 控制区消息由会话层直接处理，永不进路由，规则引用即配置错误，spec：fail-fast）
    if (!r.contains("msgId")) {
        return ConfigFieldError{path + ".msgId", "缺少必需字段"};
    }
    if (!r["msgId"].is_string()) {
        return ConfigFieldError{path + ".msgId", "类型错误：应为字符串"};
    }
    const std::string msgIdStr = r["msgId"].get<std::string>();
    if (!parseMsgIdText(msgIdStr, out.msgId)) {
        return ConfigFieldError{path + ".msgId",
                                "格式错误：应为 \"*\" 或 0x 前缀十六进制（0x0000–0xFFFF）"};
    }
    if (out.msgId.has_value()) {
        const MessageClass cls = classifyMessage(*out.msgId);
        if (cls == MessageClass::Control || cls == MessageClass::Reserved) {
            // 规则位置（优先级 + 序号）随错误返回，供启动失败信息定位（ticket 13 验收）
            return ConfigFieldError{path + ".msgId",
                                    "规则 " + rulePosition(index, out.priority) +
                                        " 的 msgId " + msgIdStr +
                                        " 为保留/控制区消息 ID：控制区消息由会话层处理，不得出现在路由规则"};
        }
    }
    // 步骤 3：src 可选（出现时须为 "*" 或合法 ID 格式——客户端 ID 或组名，两者格式同构）
    if (r.contains("src")) {
        if (!r["src"].is_string()) {
            return ConfigFieldError{path + ".src", "类型错误：应为字符串"};
        }
        const std::string srcStr = r["src"].get<std::string>();
        if (srcStr != "*" && !isValidIdentifier(srcStr)) {
            return ConfigFieldError{path + ".src",
                                    "格式错误：应为客户端 ID / 组名（[A-Za-z0-9_-] 1–32）或 \"*\""};
        }
        out.src = srcStr;
    }
    // 步骤 4：targets 必填非空数组（元素 = "ALL" 广播关键字 | 组名（须在组列表）| 客户端 ID 格式。
    // 空 targets 的规则无任何投递效果，属于配置意图错误，fail-fast）
    if (!r.contains("targets")) {
        return ConfigFieldError{path + ".targets", "缺少必需字段"};
    }
    if (!r["targets"].is_array()) {
        return ConfigFieldError{path + ".targets", "类型错误：应为数组"};
    }
    if (r["targets"].empty()) {
        return ConfigFieldError{path + ".targets", "取值范围错误：不能为空"};
    }
    for (size_t i = 0; i < r["targets"].size(); ++i) {
        const nlohmann::json& t = r["targets"][i];
        if (!t.is_string()) {
            return ConfigFieldError{path + ".targets[" + std::to_string(i) + "]",
                                    "类型错误：元素应为字符串"};
        }
        const std::string ts = t.get<std::string>();
        // 目标三选一判定（isValidRuleTarget 公共函数——GUI 编辑对话框共用，单一来源不漂移，
        // ticket 24；动态 ID 存在性运行时判定：不在线即跳过投递，启动校验只能验格式）
        if (!isValidRuleTarget(ts, groups)) {
            return ConfigFieldError{path + ".targets[" + std::to_string(i) + "]",
                                    "取值范围错误：目标不在组列表且不是合法客户端 ID（[A-Za-z0-9_-] 1–32）/ALL"};
        }
        out.targets.push_back(ts);
    }
    // 步骤 5：enabled 可选布尔（缺省 true——ticket 23 schema 可选字段，兼容现有 routes.json。
    // 非布尔类型为配置错误 fail-fast；禁用只影响匹配（跳过），不影响本规则其余字段校验——
    // 步骤 1–4 已在本步之前执行完毕，enabled=false 的规则同样经受控制区 ID 等全部校验）
    if (r.contains("enabled")) {
        if (!r["enabled"].is_boolean()) {
            return ConfigFieldError{path + ".enabled", "类型错误：应为布尔值 true/false"};
        }
        out.enabled = r["enabled"].get<bool>();
    }
    return std::nullopt;
}

}  // namespace

// 规则目标元素合法性（三选一）："ALL" 广播关键字 / 组列表中的组名 / 合法客户端 ID 格式。
// 公共函数（RuleMatcher.h 声明）：启动校验（parseRule 内部）与 GUI 编辑对话框共用，
// 单一来源不漂移（ticket 24——与 parseMsgIdText 同模式）；定义置于匿名 namespace 之外
bool isValidRuleTarget(const std::string& target, const std::unordered_set<std::string>& groups) {
    return target == "ALL" || groups.count(target) != 0 || isValidIdentifier(target);
}

// 解析规则 msgId 字符串：全通配 "*" → nullopt；"0xXXXX"（1–4 位十六进制，0x/0X 前缀）→ 值。
// 返回 false 表示格式非法（非 0x 前缀 / 非十六进制字符 / 超过 0xFFFF）。
// 公共函数（RuleMatcher.h 声明）：启动校验（parseRule 内部）与 GUI 编辑对话框共用，
// 单一来源不漂移（ticket 24）。定义置于匿名 namespace 之外——GUI 链接需要外部链接性
bool parseMsgIdText(const std::string& s, std::optional<uint16_t>& out) {
    if (s == "*") {
        out = std::nullopt;
        return true;
    }
    if (s.size() < 3 || s.size() > 6 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
        return false;
    }
    uint32_t v = 0;
    for (size_t i = 2; i < s.size(); ++i) {
        const char c = s[i];
        uint32_t d;
        if (c >= '0' && c <= '9') {
            d = static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            d = static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
        v = (v << 4) | d;
    }
    // 长度约束（≤ 4 位十六进制）保证 v ≤ 0xFFFF，无需范围复查
    out = static_cast<uint16_t>(v);
    return true;
}

// 加载并校验 routes.json：文件读取（loadJsonFile）→ 内存文档整体校验（validateRoutesConfig，
// ticket 24：保存写回复用同一校验链——本函数与 updateRoutes 对同一文档的判定永不漂移）
std::optional<ConfigFieldError> loadRoutesConfig(const std::string& path, RouteConfig& out) {
    nlohmann::json j;
    if (auto err = loadJsonFile(path, j)) {
        return err;
    }
    return validateRoutesConfig(j, out);
}

// 校验路由配置文档（内存形态；ticket 24 保存写回前整体校验——groups/defaultAction/rules
// 全部字段，与控制区 ID 豁免 fail-fast 语义与启动完全一致）
std::optional<ConfigFieldError> validateRoutesConfig(const nlohmann::json& j, RouteConfig& out) {
    if (!j.is_object()) {
        return ConfigFieldError{"", "顶层应为 JSON 对象"};
    }
    // 步骤 1：groups 必填字符串数组（注册校验数据源；元素须为合法 ID 格式。
    // "ALL" 为 targets 广播保留字：组名取它会导致 targets 无法表达该组，配置陷阱 → fail-fast）
    if (!j.contains("groups")) {
        return ConfigFieldError{"groups", "缺少必需字段"};
    }
    if (!j["groups"].is_array()) {
        return ConfigFieldError{"groups", "类型错误：应为字符串数组"};
    }
    out.groups.clear();
    for (const auto& g : j["groups"]) {
        if (!g.is_string()) {
            return ConfigFieldError{"groups", "类型错误：数组元素应为字符串"};
        }
        const std::string name = g.get<std::string>();
        if (name == "ALL") {
            return ConfigFieldError{"groups", "取值范围错误：组名不能为广播保留字 \"ALL\""};
        }
        if (!isValidIdentifier(name)) {
            return ConfigFieldError{"groups",
                                    "取值范围错误：组名须为 [A-Za-z0-9_-] 1–32"};
        }
        out.groups.insert(name);
    }
    // 步骤 2：defaultAction 可选（缺省 drop，spec：drop 默认；值 ∈ drop/broadcast/log）
    out.defaultAction = DefaultAction::Drop;
    if (j.contains("defaultAction")) {
        if (!j["defaultAction"].is_string()) {
            return ConfigFieldError{"defaultAction", "类型错误：应为字符串"};
        }
        const std::string da = j["defaultAction"].get<std::string>();
        if (da == "drop") {
            out.defaultAction = DefaultAction::Drop;
        } else if (da == "broadcast") {
            out.defaultAction = DefaultAction::Broadcast;
        } else if (da == "log") {
            out.defaultAction = DefaultAction::Log;
        } else {
            return ConfigFieldError{"defaultAction", "取值范围错误：应为 drop/broadcast/log"};
        }
    }
    // 步骤 3：rules 可选数组（缺省空——无规则 = 全部消息走 defaultAction）
    out.rules.clear();
    if (j.contains("rules")) {
        if (!j["rules"].is_array()) {
            return ConfigFieldError{"rules", "类型错误：应为数组"};
        }
        for (size_t i = 0; i < j["rules"].size(); ++i) {
            RouteRule rule;
            if (auto err = parseRule(j["rules"][i], i, out.groups, rule)) {
                return err;
            }
            out.rules.push_back(std::move(rule));
        }
    }
    // 步骤 4：规则表按优先级稳定升序排序（spec：优先级升序首条命中；同优先级保持文件顺序，
    // 先写者生效——稳定排序保证确定性）
    std::stable_sort(out.rules.begin(), out.rules.end(),
                     [](const RouteRule& a, const RouteRule& b) { return a.priority < b.priority; });
    return std::nullopt;
}

// 匹配：控制区/保留 ID 硬性豁免 → 优先级升序顺序扫描首条命中（规则表已排序）
RouteMatch matchRule(const RouteConfig& cfg, uint16_t msgId,
                     const std::optional<std::string>& srcClientId,
                     const std::optional<std::string>& srcGroup) {
    RouteMatch result;
    // 控制区/保留 ID 硬性豁免：路由只处理业务区/用户区消息（spec：控制消息永不进路由；
    // 会话层已分流，此处为匹配器自身的确定性——规则表已禁控制区 ID，双保险）
    const MessageClass cls = classifyMessage(msgId);
    if (cls == MessageClass::Control || cls == MessageClass::Reserved) {
        return result;
    }
    // 优先级升序首条命中：一个消息一个确定结果（spec：按优先级取第一条匹配，仅执行该规则）
    for (size_t i = 0; i < cfg.rules.size(); ++i) {
        const RouteRule& rule = cfg.rules[i];
        // 禁用规则跳过匹配（enabled=false 视为不在规则表中——消息落到后续规则或
        // defaultAction；ticket 23：启用禁用的运维语义，禁用不影响启动校验）
        if (!rule.enabled) {
            continue;
        }
        // 消息 ID：具体值相等或通配 "*"（nullopt）
        if (rule.msgId.has_value() && *rule.msgId != msgId) {
            continue;
        }
        // 来源三态（spec：先 ID 后组）：空或 "*" = ANY；否则先按客户端 ID 精确、后按组名
        if (rule.src.has_value() && *rule.src != "*") {
            const bool idHit = srcClientId.has_value() && *rule.src == *srcClientId;
            const bool groupHit = srcGroup.has_value() && *rule.src == *srcGroup;
            if (!idHit && !groupHit) {
                continue;
            }
        }
        result.matched = true;
        result.ruleIndex = static_cast<int>(i);  // 排序后序号（展示用，与日志/监控一致）
        result.priority = rule.priority;
        return result;
    }
    return result;
}

}  // namespace nexalink
