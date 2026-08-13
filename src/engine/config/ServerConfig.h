/**
 * @file ServerConfig.h
 * @brief server.json 加载与校验：监听/心跳/包长等服务器运行参数（结构化错误返回）。
 *
 * 职责边界：本模块只负责 server.json 的读取与字段校验（缺字段/类型错/范围错 → fail-fast 返回首个错误）。
 * messageLineRateLimit 由 ticket 14 统计层切片接入（消息行限速阈值，统计层实际使用者）；
 * recordMessagePayload 由 ticket 22 报文记录切片接入（开关消费：PayloadRecorder 随上下文创建）；
 * log 段由 ticket 15 校验完成——字段仅承载校验结果（含默认值），日志通道初始化在引擎 start 消费。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：validateServerConfig 入参（内存文档校验）

#include "protocol/FrameCodec.h"  // kDefaultMaxPacketSize（maxPacketBytes 默认值）

namespace nexalink {

// 日志级别白名单（log.level 取值，与 ZLToolKit LogLevel 名称一致；单一来源——
// ServerConfig.cpp 校验链（std::find 白名单判定）与 GUI 服务器配置页组合框共用，
// 增删级别只改一处，ticket 25 code review 裁定）
inline constexpr const char* const kLogLevels[] = {"trace", "debug", "info", "warn", "error", "fatal"};

// 服务器运行配置（server.json 解析结果；默认值与 spec 配置层一致）
struct ServerConfig {
    std::string listenAddr = "0.0.0.0";      // 监听地址（IPv4/IPv6 字符串，透传 ZLToolKit bind）
    uint16_t tcpPort = 9000;                 // TCP 监听端口（1–65535）
    uint16_t udpPort = 9001;                 // UDP 监听端口（1–65535）
    uint32_t workerThreads = 0;              // 工作线程数（0 = 自动：CPU 核数；仅首次创建 poller 池前生效）
    uint32_t maxConnections = 2048;          // 最大连接数（TCP 连接 + UDP peer 会话总数，超限拒连）
    uint32_t heartbeatIntervalSec = 3;       // 心跳周期（秒，客户端主动心跳的预期周期，WARN 判定用）
    uint32_t heartbeatTimeoutSec = 10;       // 断线阈值（秒，超过即断开；须 ≥ 心跳周期）
    uint32_t maxPacketBytes = kDefaultMaxPacketSize;  // 最大包长（Len 字段上限，字节）
    bool crcFailureKick = false;             // CRC 失败断开开关（默认关：CRC 失败不计入升级断开计数）
    uint32_t parseFailureKickThreshold = 10; // 解析失败升级阈值（连续 N 次失败断开，成功一帧清零）
    uint32_t messageLineRateLimit = 100;     // 消息行限速阈值（条/秒；超限丢弃 + 计数，spec：默认 100）
    bool recordMessagePayload = false;       // 记录完整消息报文开关（默认关；ticket 22 消费——PayloadRecorder 开关）
    std::string logLevel = "info";           // 日志级别（log.level；∈ trace/debug/info/warn/error/fatal，缺省 info）
    uint32_t logFileMaxSizeMB = 128;         // 日志文件滚动大小上限（log.fileMaxSizeMB，缺省 128）
    uint32_t logFileMaxCount = 30;           // 日志文件滚动保留份数（log.fileMaxCount，缺省 30）
};

// 配置错误（结构化：字段路径 + 中文详情；供 GUI 对话框展示与集成测试断言）
struct ConfigFieldError {
    std::string field;    // 出错字段路径（如 "tcpPort"；文件级错误如 JSON 语法非法时为空）
    std::string reason;   // 详情（缺字段 / 类型错 / 范围错，中文描述）
};

// 加载并校验 server.json。
// path: 配置文件路径（引擎按 configDir 拼出，见 config/ConfigPaths.h）。
// 成功返回 nullopt 并填充 out；失败返回首个错误（fail-fast，spec：配置错误启动失败）。
// 校验范围：会话层/统计层使用的字段 + recordMessagePayload（可选 bool，缺省 false）+
// log 段（可选对象，出现时 level 必填 ∈ 枚举、fileMaxSizeMB/fileMaxCount 必填正整数，
// 与全字段示例 config/server.json 对齐）；全部字段默认值与 spec 配置层一致。
std::optional<ConfigFieldError> loadServerConfig(const std::string& path, ServerConfig& out);

// 校验 server.json 文档（内存形态；ticket 25 保存写回前复用启动同一套校验链——
// loadServerConfig = loadJsonFile + validateServerConfig，两份校验路径单一一处不漂移）。
// j: 服务器配置文档（顶层对象；普通 json 读入或 ordered_json 转换均可）；out: 校验通过时
// 填充解析结果。失败返回首个错误（与 loadServerConfig 相同语义：field 定位具体字段如
// "tcpPort" / "log.level"，reason 中文——GUI 服务器配置页表单标红与保存失败对话框数据源）。
// 校验范围与 loadServerConfig 完全一致（端口范围/线程数/布尔/整数/断线阈值 ≥ 心跳周期/
// 日志级别枚举），启动与保存对同一文档的判定永不漂移。
std::optional<ConfigFieldError> validateServerConfig(const nlohmann::json& j, ServerConfig& out);

// 注：routes.json 的加载与校验（组列表 + defaultAction + rules）在路由层
// （router/RuleMatcher.h 的 loadRoutesConfig），注册校验与路由共用同一数据源（spec）。

}  // namespace nexalink
