/**
 * @file ServerConfig.cpp
 * @brief server.json 加载与校验实现：validateServerConfig（纯校验）+ loadServerConfig（文件加载）。
 *
 * @project NexaLink Server
 */

#include "ServerConfig.h"

#include <algorithm>  // find（log.level 枚举白名单判定）
#include <iterator>   // begin/end（数组式枚举白名单遍历）
#include <utility>    // move

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：配置解析（spec：nlohmann/json 单头）

#include "config/JsonFileLoader.h"  // loadJsonFile（server.json / routes.json 共用）

namespace nexalink {

namespace {

// 校验字段为整型并取值（缺字段 → Missing；类型非整数/布尔 → Type；范围越界 → Range）
template <typename T>
std::optional<ConfigFieldError> readInteger(const nlohmann::json& j, const char* field, T& out,
                                            int64_t min, int64_t max) {
    if (!j.contains(field)) {
        return ConfigFieldError{field, "缺少必需字段"};
    }
    if (!j[field].is_number_integer()) {
        return ConfigFieldError{field, "类型错误：应为整数"};
    }
    const int64_t v = j[field].get<int64_t>();
    if (v < min || v > max) {
        return ConfigFieldError{field, "取值范围错误：应在 " + std::to_string(min) + "–" +
                                           std::to_string(max) + " 之间"};
    }
    out = static_cast<T>(v);
    return std::nullopt;
}

// 校验字段为布尔并取值（缺字段 → Missing；类型错 → Type）
std::optional<ConfigFieldError> readBool(const nlohmann::json& j, const char* field, bool& out) {
    if (!j.contains(field)) {
        return ConfigFieldError{field, "缺少必需字段"};
    }
    if (!j[field].is_boolean()) {
        return ConfigFieldError{field, "类型错误：应为布尔"};
    }
    out = j[field].get<bool>();
    return std::nullopt;
}

// 校验字段为字符串并取值（缺字段 → Missing；类型错 → Type；空串 → Range）
std::optional<ConfigFieldError> readString(const nlohmann::json& j, const char* field, std::string& out) {
    if (!j.contains(field)) {
        return ConfigFieldError{field, "缺少必需字段"};
    }
    if (!j[field].is_string()) {
        return ConfigFieldError{field, "类型错误：应为字符串"};
    }
    out = j[field].get<std::string>();
    if (out.empty()) {
        return ConfigFieldError{field, "取值范围错误：不能为空"};
    }
    return std::nullopt;
}

}  // namespace

// 校验 server.json 文档：全部字段先读取后集中校验，缺任一必需字段即 fail-fast 返回首个错误。
// 纯校验（无文件 IO）——启动路径（loadServerConfig）与保存写回路径（Engine::updateServerConfig）
// 共用同一套校验链，两份路径对同一文档的判定永不漂移（ticket 25，RuleMatcher 同模式）
std::optional<ConfigFieldError> validateServerConfig(const nlohmann::json& j, ServerConfig& out) {
    if (!j.is_object()) {
        return ConfigFieldError{"", "顶层应为 JSON 对象"};
    }
    // 会话层（ticket 12）实际使用的字段，逐项校验（范围与 spec 配置层一致）
    if (auto err = readString(j, "listenAddr", out.listenAddr)) {
        return err;
    }
    if (auto err = readInteger(j, "tcpPort", out.tcpPort, 1, 65535)) {
        return err;
    }
    if (auto err = readInteger(j, "udpPort", out.udpPort, 1, 65535)) {
        return err;
    }
    // workerThreads 0 = 自动（CPU 核数），上限 256 防误配
    if (auto err = readInteger(j, "workerThreads", out.workerThreads, 0, 256)) {
        return err;
    }
    if (auto err = readInteger(j, "maxConnections", out.maxConnections, 1, 1000000)) {
        return err;
    }
    if (auto err = readInteger(j, "heartbeatIntervalSec", out.heartbeatIntervalSec, 1, 3600)) {
        return err;
    }
    if (auto err = readInteger(j, "heartbeatTimeoutSec", out.heartbeatTimeoutSec, 1, 86400)) {
        return err;
    }
    // 断线阈值须 ≥ 心跳周期：否则一过周期即超时，心跳机制失效（spec：周期 3s / 阈值 10s）
    if (out.heartbeatTimeoutSec < out.heartbeatIntervalSec) {
        return ConfigFieldError{"heartbeatTimeoutSec", "取值范围错误：不能小于 heartbeatIntervalSec"};
    }
    // 最大包长下限为最小帧长（帧头 14 + 空载荷 + CRC 4 = 18B），上限 2^32-1（Len 字段 4B）
    if (auto err = readInteger(j, "maxPacketBytes", out.maxPacketBytes,
                               static_cast<int64_t>(kMinFrameSize), 0xFFFFFFFFLL)) {
        return err;
    }
    if (auto err = readBool(j, "crcFailureKick", out.crcFailureKick)) {
        return err;
    }
    if (auto err = readInteger(j, "parseFailureKickThreshold", out.parseFailureKickThreshold, 1, 1000000)) {
        return err;
    }
    // 消息行限速阈值（条/秒；统计层三轨推送③使用——超限丢弃 + 计数，spec：默认 100）
    if (auto err = readInteger(j, "messageLineRateLimit", out.messageLineRateLimit, 1, 1000000)) {
        return err;
    }
    // 报文记录开关（可选，缺省 false；MVP 后生效——记录机制已设计，spec：recordMessagePayload 默认关）
    if (j.contains("recordMessagePayload")) {
        if (auto err = readBool(j, "recordMessagePayload", out.recordMessagePayload)) {
            return err;
        }
    }
    // log 段（可选对象；出现时 level/fileMaxSizeMB/fileMaxCount 三项必填——「配置日志」的完整声明，
    // 半截段（缺滚动参数）视为配置意图不完整 fail-fast。级别枚举对齐 ZLToolKit LogLevel 名称）
    if (j.contains("log")) {
        if (!j["log"].is_object()) {
            return ConfigFieldError{"log", "类型错误：应为对象"};
        }
        if (!j["log"].contains("level")) {
            return ConfigFieldError{"log.level", "缺少必需字段"};
        }
        if (!j["log"]["level"].is_string()) {
            return ConfigFieldError{"log.level", "类型错误：应为字符串"};
        }
        const std::string level = j["log"]["level"].get<std::string>();
        // 级别白名单（kLogLevels 单一来源——头文件 inline 数组，GUI 组合框共用，ticket 25）
        if (std::find(std::begin(kLogLevels), std::end(kLogLevels), level) == std::end(kLogLevels)) {
            return ConfigFieldError{"log.level", "取值范围错误：应为 trace/debug/info/warn/error/fatal"};
        }
        out.logLevel = level;
        if (auto err = readInteger(j["log"], "fileMaxSizeMB", out.logFileMaxSizeMB, 1, 4096)) {
            return err;
        }
        if (auto err = readInteger(j["log"], "fileMaxCount", out.logFileMaxCount, 1, 1000)) {
            return err;
        }
    }
    return std::nullopt;
}

// 加载并校验 server.json：文件读取（含 JSON 语法检查）→ 同一套校验链（fail-fast 首个错误）
std::optional<ConfigFieldError> loadServerConfig(const std::string& path, ServerConfig& out) {
    nlohmann::json j;
    if (auto err = loadJsonFile(path, j)) {
        return err;
    }
    return validateServerConfig(j, out);
}

}  // namespace nexalink
