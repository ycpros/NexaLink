/**
 * @file ServerConfig.h
 * @brief server.json 加载与校验：监听/心跳/包长等服务器运行参数（结构化错误返回）。
 *
 * 职责边界：本模块只负责 server.json 的读取与字段校验（缺字段/类型错/范围错 → fail-fast 返回首个错误）。
 * messageLineRateLimit 由 ticket 14 统计层切片接入（消息行限速阈值，统计层实际使用者）；
 * recordMessagePayload / log 段由 ticket 15「配置层完成」切片校验，本切片加载的字段以实际使用者为限。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "protocol/FrameCodec.h"  // kDefaultMaxPacketSize（maxPacketBytes 默认值）

namespace nexalink {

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
};

// 配置错误（结构化：字段路径 + 中文详情；供 GUI 对话框展示与集成测试断言）
struct ConfigFieldError {
    std::string field;    // 出错字段路径（如 "tcpPort"；文件级错误如 JSON 语法非法时为空）
    std::string reason;   // 详情（缺字段 / 类型错 / 范围错，中文描述）
};

// 加载并校验 server.json。
// path: 配置文件路径（引擎按 configDir 拼出）。
// 成功返回 nullopt 并填充 out；失败返回首个错误（fail-fast，spec：配置错误启动失败）。
// 校验范围：会话层（ticket 12）与统计层（ticket 14 消息行限速）使用的字段（见 ServerConfig 成员注释）；
// recordMessagePayload / log 段存在与否、类型与否本切片不校验（ticket 15）。
std::optional<ConfigFieldError> loadServerConfig(const std::string& path, ServerConfig& out);

// 注：routes.json 的加载与校验（组列表 + defaultAction + rules）在路由层
// （router/RuleMatcher.h 的 loadRoutesConfig），注册校验与路由共用同一数据源（spec）。

}  // namespace nexalink
