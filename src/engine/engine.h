/**
 * @file engine.h
 * @brief 引擎库公共入口：库命名空间、版本声明与引擎公共 API（生命周期/事件订阅/会话操作）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "config/ServerConfig.h"  // ServerConfig / ConfigFieldError（updateServerConfig 入参与错误返回）
#include "router/RuleMatcher.h"   // RouteConfig（routeConfig 查询返回类型——GUI 路由页数据源）

namespace nexalink {

// 引擎库版本号（语义化版本 x.y.z）：构建产物标识与日志头使用；
// 骨架阶段初始版本，后续切片完成核心功能后按里程碑递增。
extern const char* const kEngineVersion;

// 客户端类型未知哨兵（会话事件/快照行 clientType 缺省值）：
// 未注册会话无注册载荷类型可言，事件与快照行暴露「未知」（spec：未注册为未知）。
// 与注册载荷枚举（protocol/ControlMessages.h ClientType）对应：0–3 为已知类型；
// 其他值（未知枚举值原样保留——ControlMessages.h 容忍未知类型哲学；本哨兵）语义归
// 展示层归一（GUI 类型列一律显示「—」）
constexpr uint8_t kClientTypeUnknown = 0xFF;

// 会话事件类型（spec：会话事件即推——连接/断开/心跳超时三种；注册成功不产生独立事件，
// 由 Connected 后的注册应答体现。注：注册成功曾作为独立事件实现，code review 规格轴
// 判定为范围膨胀后移除，见 ticket 12 Comments）
enum class SessionEventType {
    Connected,        // 连接建立（TCP accept / UDP 首包创建会话）
    Disconnected,     // 断开（对端关闭 / 错误 / 引擎踢出 / 服务器停止）
    HeartbeatTimeout, // 心跳超时断开（服务器主动断开）
};

// 会话事件负载（GUI 客户端列表/系统日志展示数据源）
struct SessionEvent {
    SessionEventType type = SessionEventType::Connected;
    std::string clientId;   // 已注册会话的客户端 ID（未注册/被拒连接为空串）
    uint8_t clientType = kClientTypeUnknown;  // 客户端类型（注册载荷 1B 枚举；未注册为未知，ticket 20）
    std::string peerIp;     // 对端 IP（文本形式，IPv4/IPv6 随 ZLToolKit SockInfo）
    uint16_t peerPort = 0;  // 对端端口
    std::string protocol;   // 会话协议（"TCP"/"UDP"，会话类型；ticket 18 客户端管理页协议列数据源）
    std::string reason;     // 断开原因描述（Connected 时为空）
};

// 会话统计行（统计快照 per-session 条目；总览页「最近客户端」表与客户端列表 RX/TX 列数据源。
// 口径（ticket 03 定案）：字节 = 完整线上帧（帧头+载荷+CRC）或 TCP 原始读量；消息数 = 解析成功的帧数；
// 速率 = 相邻快照累计值差值 / 窗口时长（1s 窗口）；累计值只增不减，断开即弃。
// 身份/时序字段（ticket 18 扩展）：protocol/groupName 为会话身份展示列数据源；
// connectedAtMs/lastHeartbeatMs 为服务器毫秒时钟（getCurrentMillisecond），GUI 以快照 timestampMs
// 差值派生「连接时长/最后心跳/心跳状态」——引擎只给原始时间戳，状态语义归展示层（ticket 17 挂账关闭）
struct SessionStatsRow {
    std::string clientId;      // 客户端 ID（未注册会话为空串）
    uint8_t clientType = kClientTypeUnknown;  // 客户端类型（注册载荷 1B 枚举；未注册为未知，ticket 20）
    std::string peerIp;        // 对端 IP（文本形式）
    uint16_t peerPort = 0;     // 对端端口
    std::string protocol;      // 会话协议（"TCP"/"UDP"，会话类型；ticket 18 协议列）
    std::string groupName;     // 注册时锁定的分组（未注册会话为空串；注册表查询）
    uint64_t connectedAtMs = 0;    // 会话建立时刻（服务器毫秒时钟；attachContext 记录）
    uint64_t lastHeartbeatMs = 0;  // 最近心跳到达时刻（服务器毫秒时钟；连接建立时起算，心跳刷新）
    uint64_t rxBytes = 0;      // 接收字节累计（TCP 含组帧前原始流，UDP 为 datagram 量）
    uint64_t txBytes = 0;      // 发送字节累计（完整线上帧字节数）
    uint64_t rxMsgs = 0;       // 接收消息累计（解析成功帧数：控制 + 业务）
    uint64_t txMsgs = 0;       // 发送消息累计
    uint64_t rxBytesPerSec = 0;  // 接收字节速率（1s 窗口；首帧/新会话为 0）
    uint64_t txBytesPerSec = 0;  // 发送字节速率
    uint64_t rxMsgsPerSec = 0;   // 接收消息速率
    uint64_t txMsgsPerSec = 0;   // 发送消息速率
};

// 统计快照（spec：三轨推送①——统计快照 1s 一次；总览页数据源）。
// 字段口径（ticket 03 定案）：速率/吞吐 = 相邻快照累计差值（1s 窗口）；吞吐 = 每秒进入路由器的
// 业务消息数（路由前计数，含被丢弃的）；延迟 = 解析→路由完成处单调时钟计时（微秒），1s 窗口平均/最大；
// 心跳超时/解析失败/路由丢弃/消息行计数为累计计数。
struct StatsSnapshot {
    uint64_t timestampMs = 0;            // 快照时间戳（服务器毫秒时钟）
    size_t onlineClients = 0;            // 已注册在线客户端数（注册表实时值）
    size_t connections = 0;              // 当前连接数（TCP 连接 + UDP peer 会话）
    size_t tcpConnections = 0;           // TCP 连接数（会话对象计数）
    size_t udpConnections = 0;           // UDP peer 会话数
    uint64_t rxBytesPerSec = 0;          // 接收字节速率（窗口内全会话聚合）
    uint64_t txBytesPerSec = 0;          // 发送字节速率
    uint64_t rxMsgsPerSec = 0;           // 接收消息速率
    uint64_t txMsgsPerSec = 0;           // 发送消息速率
    uint64_t throughputPerSec = 0;       // 消息吞吐（进入路由器的业务消息数/秒，含被丢弃）
    uint64_t latencyAvgUs = 0;           // 引擎处理延迟平均（1s 窗口；无样本为 0）
    uint64_t latencyMaxUs = 0;           // 引擎处理延迟最大（1s 窗口）
    uint64_t heartbeatTimeouts = 0;      // 心跳超时断开累计（服务器主动断开）
    uint64_t parseFailures = 0;          // 帧解析失败累计（魔数/CRC/长度/载荷结构非法）
    uint64_t routeDrops = 0;             // 路由丢弃累计（defaultAction=drop 未匹配）
    uint64_t messageLinesSent = 0;       // 消息行放行累计（限速窗口内放行数）
    uint64_t messageLinesDropped = 0;    // 消息行限速丢弃累计（UI「已丢弃 N 条」）
    std::vector<SessionStatsRow> sessionStats;  // 在线会话统计行（断开即弃，无历史）
};

// 消息行方向（三态，ticket 21；监控页方向过滤数据源）：
// RX = 接收——业务消息进入路由产生的行（Router 生产者，恒接收方向）；
// TX = 发送——投递方向行当前无生产者（消息行定义 = 业务消息摘要一行，投递不产生行），
//     枚举与过滤下拉保持完整供后续切片接线（界面无数据时诚实显示空）；
// SYS = 系统——解析失败/CRC 错误/载荷结构非法事件行（会话层生产者，spec：SYS 承载事件行）
enum class MessageDirection {
    Rx = 0,  // 接收（Router 业务消息行）
    Tx = 1,  // 发送（预留：当前无生产者）
    Sys = 2, // 系统（会话层解析失败/CRC 错误事件行）
};

// 消息行事件（GUI 实时消息终端数据源；spec：三轨推送③——消息行限速，超限丢弃 + 计数，
// 计数随统计快照可读）。每条进入路由器的业务消息产生一行（RX，含被丢弃的），
// 解析失败/CRC 错误产生系统事件行（SYS）；限速阈值 server.json 可配，两类行共享窗口。
// 截断报文 hex：载荷前 64B 大写 hex + 省略标记（"..."，展示行性能有界）——
// 引擎侧组装（truncatePayloadHex，见 HexFormat.h），GUI 展示零成本；
// SYS 行与空载荷 hex 为空串（失败帧字节不可得——TCP 组帧失败字节已消费，不跨路径造假数据）
struct MessageLineEvent {
    MessageDirection direction = MessageDirection::Rx;  // 方向（默认接收：Router 行恒 RX，向后兼容）
    uint64_t timestampMs = 0;      // 事件时刻（服务器毫秒时钟 getCurrentMillisecond；GUI 转本地时间展示）
    uint16_t msgId = 0;            // 消息 ID（十六进制展示，GUI 可经消息名注册表映射；SYS 行为 0）
    uint32_t seq = 0;              // 帧序号（追踪定位用，原样转发；SYS 行为 0）
    uint32_t payloadLen = 0;       // 载荷原始长度（截断 hex 无法还原长度，监控页 Len 列数据源；SYS 行为 0）
    std::string sourceClientId;    // 来源客户端 ID（业务消息进入路由时必有；SYS 行取会话注册身份，未注册为空）
    std::string detail;            // 结果描述（如 "→ 2 targets [rule#0 p10]" / "drop: unmatched" /
                                   // "magic error, frame dropped"）
    std::string payloadHex;        // 截断报文 hex（载荷前 64B 大写 + "..." 省略标记；空载荷/SYS 行为空串）
};

// 报文记录条目（导出快照行；spec：记录字段——时间戳/方向/会话 ID/消息名/长度/完整帧 hex）。
// 记录范围（ticket 22 定案）：RX = 业务消息进入路由（与消息行同范围，含被 defaultAction 丢弃的）
// 与 TX = 每次投递一条（消息行 TX 预留无生产者，记录层先接线——投递方向完整报文服务导出）；
// SYS 事件不记录——失败帧字节不可得（TCP 组帧失败字节已消费，不跨路径造假数据），
// 方向过滤 RX/TX 二态可滤。
// 消息名不单独存字段：msgId 为规范字段（名称注册表 const 不漂移），导出时由展示层映射
//（GUI formatMessageName，与消息行同源，单一来源）。
struct RecordedMessage {
    MessageDirection direction = MessageDirection::Rx;  // 方向（RX 接收 / TX 发送；无 SYS——见上）
    uint64_t timestampMs = 0;      // 记录时刻（服务器毫秒时钟 getCurrentMillisecond）
    std::string clientId;          // 会话 ID（RX = 来源会话 / TX = 目标会话，注册身份；未注册为空）
    uint16_t msgId = 0;            // 消息 ID（消息名由展示层映射；未知 ID 显示 "0xXXXX" 原始形式）
    uint32_t payloadLen = 0;       // 载荷原始长度（CSV「长度」列数据源；hex 帧长 = 14+Len+4 可推）
    std::string fullFrameHex;      // 完整线上帧 hex（帧头+载荷+CRC32 重编码，大写；恒完整不截断——
                                   // 记录须拷贝 Buffer，重编码产物即独立拷贝，性能代价 ticket 03 明示）
};

// 报文记录过滤条件（导出 API：会话/消息 ID/方向；空字段 = 不过滤——全部空 = 全量快照）。
// 匹配语义：会话 ID 精确匹配（RX 来源/TX 目标注册身份）；消息 ID 精确匹配（十六进制值）；
// 方向精确匹配（RX/TX；SYS 恒无记录，过滤 SYS 返回空——诚实空）
struct RecordFilter {
    std::string clientId;                       // 会话 ID 精确匹配（空 = 不过滤）
    std::optional<uint16_t> msgId;              // 消息 ID 精确匹配（空 = 不过滤）
    std::optional<MessageDirection> direction;  // 方向精确匹配（空 = 不过滤）
};

// 日志级别（与 ZLToolKit LogLevel 数值一一对应；引擎公共头不泄漏 ZLToolKit 类型——
// GUI 目标仅依赖公共 API，ticket 18 系统日志页级别过滤数据源）
enum class LogLevel {
    Trace = 0,  // 跟踪（最细粒度；界面过滤最低到 Debug——Trace 不进入日志页）
    Debug,      // 调试
    Info,       // 信息
    Warn,       // 警告
    Error,      // 错误
};

// 日志行事件（GUI 系统日志页数据源；spec：日志自定义输出继承 LogChannel——
// 引擎 GUI 日志通道聚合后批量回调，GUI 包装为 Qt 信号）。
// 批量语义：引擎按固定窗口（100ms）聚合通道收到的日志行后一次性回调，
// 高频日志只产生低频回调（「日志通道不阻塞引擎」：异步 + 限频不丢关键日志，ticket 18 验收）
struct LogLineEvent {
    LogLevel level = LogLevel::Info;  // 日志级别（GUI 级别过滤判定依据）
    std::string text;                 // 格式化完整行（时间/级别/线程/文件:行/内容，通道 format 产物）
};
enum class StartErrorKind {
    None = 0,        // 无错误
    Config,          // 配置错误（文件缺失 / JSON 非法 / 字段缺失、类型错或范围错）
    PortConflict,    // 端口冲突（TCP 监听 / UDP 绑定失败，或端口被占）
    Init,            // 初始化失败（含状态冲突，如重复启动）
};

// 启动错误（结构化返回，供 GUI 错误对话框展示；spec：引擎公共 API 启动错误结构化返回）
struct StartError {
    StartErrorKind kind = StartErrorKind::None;  // 错误分类
    std::string message;                         // 错误详情（配置字段路径 / 系统错误信息，中文）
    explicit operator bool() const { return kind != StartErrorKind::None; }  // 有错误时为真
};

// Engine 是引擎公共入口（spec 引擎公共 API——测试 seam）。
// 生命周期：start（配置目录）/ stop（幂等、可重复）；事件订阅：三类回调集合（会话事件/统计快照/
// 消息行，GUI 包装为 Qt 信号）；会话操作：按客户端 ID 断开会话；启动错误：结构化返回。
// 线程安全：start/stop/kickClient/事件订阅可任意线程调用；事件回调在引擎内部线程触发
//（会话事件/消息行在会话 poller，统计快照在管理 poller），须快速返回且不得抛异常
//（引擎侧有异常保护，阻塞回调会拖慢 poller 线程）；
// GUI 侧将回调转 queued connection（spec：GUI→引擎命令经引擎 API 异步投递 poller 线程）。
class Engine {
public:
    using SessionEventCallback = std::function<void(const SessionEvent&)>;
    using StatsSnapshotCallback = std::function<void(const StatsSnapshot&)>;  // 统计快照（1s 一次）
    using MessageLineCallback = std::function<void(const MessageLineEvent&)>;  // 消息行（限速放行后触发）
    using LogLineCallback = std::function<void(const std::vector<LogLineEvent>&)>;  // 日志行（100ms 聚合批量）
    using RecordExportCallback = std::function<void(const std::vector<RecordedMessage>&)>;  // 报文记录快照（导出 API 回调式返回）

    // 构造引擎（PIMPL：网络资源延迟到 start 创建；事件分发器随构造建立，订阅可先于启动登记）
    Engine();

    // 析构引擎：自动 stop（幂等）确保网络资源释放后再销毁实现对象
    ~Engine();

    // 启动服务器。configDir: 配置目录（须含 server.json 与 routes.json；为空使用可执行文件同目录，
    // GUI 解析 --config-dir 后传入，spec：--config-dir 覆盖默认配置目录）。
    // 返回 true = 启动成功（开始监听）；false = 失败（详情见 lastStartError；已在运行时也返回 false）。
    // 启动顺序：加载并校验配置 → 创建共享上下文 → 启动 TCP 监听 → 启动 UDP 监听；
    // UDP 失败时回滚已启动的 TCP 监听后返回失败（fail-fast，spec：端口冲突启动失败）。
    bool start(const std::string& configDir = "");

    // 停止服务器（幂等、可重复）：主动断开全部会话（广播断开事件 + 注册表清理）→ 关闭监听 →
    // 释放网络资源。同步等待全部网络资源释放完成后返回；stop 后可再次 start（重启生效）。
    void stop();

    // 订阅会话事件（回调集合；重复订阅则多次回调）。订阅在 start 前后均可（stop 后保留，
    // 由 clearSessionEventCallbacks 显式清除）。
    void addSessionEventCallback(SessionEventCallback cb);

    // 清空全部会话事件订阅（GUI 关闭时调用；回调触发与清除跨线程，集合访问有锁）
    void clearSessionEventCallbacks();

    // 订阅统计快照（回调集合；快照 1s 一次，管理 poller 线程触发；订阅在 start 前后均可，
    // stop 后保留，由 clearStatsSnapshotCallbacks 显式清除）
    void addStatsSnapshotCallback(StatsSnapshotCallback cb);

    // 清空全部统计快照订阅（GUI 关闭时调用；跨线程安全）
    void clearStatsSnapshotCallbacks();

    // 订阅消息行（回调集合；限速放行后触发——超限丢弃并计数，计数随统计快照可读）
    void addMessageLineCallback(MessageLineCallback cb);

    // 清空全部消息行订阅（GUI 关闭时调用；跨线程安全）
    void clearMessageLineCallbacks();

    // 订阅日志行（回调集合；任意线程订阅）。批量回调：GUI 日志通道（LogChannel 子类，进程级
    // 一次性挂载全局 Logger——ZLToolKit 通道表非线程安全，运行期增删会与日志线程并发破坏通道表）
    // 按 100ms 窗口聚合，管理 poller 线程触发——回调须快速返回且不得抛异常
    //（引擎侧有异常保护，阻塞回调会拖慢 poller 线程；GUI 侧包装为 Qt 信号）。
    // 限频语义（ticket 18 验收「不丢关键日志」）：通道缓冲满时优先丢弃非关键（Debug/Info）行，
    // 关键行（Warn/Error）只可能在全缓冲均为关键行的极端场景被覆盖。
    // 进程级共享：多引擎实例共享同一通道与回调集合——单实例 GUI 与串行测试无碍，
    // 并发多实例的回调互扰由调用方保证
    void addLogLineCallback(LogLineCallback cb);

    // 清空全部日志行订阅（GUI 关闭时调用；跨线程安全）
    void clearLogLineCallbacks();

    // 按客户端 ID 断开会话（GUI「断开所选」；跨线程安全——注册表定位 → 会话表定位 →
    // 经事件循环投递到会话 poller 线程执行，spec：发送纪律——引擎对外命令一律经 EventPoller::async 投递）。
    // 会话不存在或已断开时静默忽略（无错误返回）。
    void kickClient(const std::string& clientId);

    // 报文记录导出（spec：按过滤条件（会话/消息 ID/方向）取环形缓冲快照，回调式返回——
    // 快照为锁内拷贝，回调在调用线程同步执行（GUI 格式化写文件，不阻塞引擎线程）。
    // 记录未开启 / 引擎未启动 / 无匹配 → 回调空快照（GUI 侧区分提示：未开启时提示「报文记录未开启」）。
    // 环形缓冲容量定案（ticket 03）：每会话 500 + 全局 10000，满则滚动丢弃最旧。
    // 线程安全：任意线程调用；与 stop 的竞态同 kickClient（start/stop 单线程调用方保护，
    // 停止后缓冲随上下文释放——记录生命周期 = 运行期，与统计断开即弃同哲学）
    void exportRecordings(const RecordFilter& filter, RecordExportCallback cb);

    // 报文记录开关当前状态（导出提示「报文记录未开启」的引擎侧数据源——GUI 经此查询
    // 而非重读磁盘 server.json，避免运行期配置改动与引擎实际状态分叉；未启动返回 false——
    // 引擎未运行时缓冲恒空，提示未开启比「无匹配」更诚实）
    bool isRecordingEnabled() const;

    // 路由配置快照（运行期 routes.json 解析结果；GUI 消息路由页数据源——规则表展示与
    // 启用状态判定。引擎侧查询而非重读磁盘（同 isRecordingEnabled 哲学——避免运行期
    // 配置改动与引擎实际状态分叉，且保存写回后重启生效的语义下引擎即权威）；
    // 未启动返回 nullopt——配置随 start 加载、stop 释放，生命周期 = 运行期（与统计同哲学）。
    // 线程安全：返回快照拷贝（start 时保存的解析结果副本）；routeCfg 读写由 start/stop
    // 单线程调用方保护（同 kickClient），查询线程可安全持有拷贝
    std::optional<RouteConfig> routeConfig() const;

    // 路由规则整体写回（ticket 24：在线编辑写回 routes.json，重启生效——ADR 0004 不做热生效）。
    // configDir: 配置目录（与 start 同语义：空 = 可执行文件同目录）；rules: 编辑后的完整
    // 规则表（GUI 草稿：新增/删除/启用禁用均体现于该表；顺序 = 展示顺序 = 优先级升序——
    // 写盘后启动加载会再次稳定排序，顺序不漂移语义）。
    // 流程：读取现有 routes.json（groups/defaultAction 及未知键保留——本 API 只编辑规则）→
    // 以 ordered_json 重建 rules 数组（键序：priority/msgId/src/targets/enabled；msgId 归一
    // 为大写 0x 前缀；src 为 ANY 时省略；enabled=true 省略——与示例文件同形）→ 复用启动
    // 同一套校验链（validateRoutesConfig：控制区 ID 豁免 fail-fast / msgId 格式 / 组存在性 /
    // 目标合法）对最终文档整体校验 → 通过后 ConfigWriter 写回（.bak 备份 + 原子写，键序保持）。
    // 返回 nullopt = 写盘成功（含备份）；否则校验/写盘错误（field 定位到具体规则字段如
    // "rules[2].msgId"，reason 中文——GUI 保存失败对话框数据源）。校验失败不写盘：返回错误
    // 时原文件与 .bak 均未改动。
    // 与运行状态无关（停止时也可保存——文件层操作；「重启后生效」语义天然覆盖两种状态；
    // 运行中写回后引擎运行态不变，界面以「重启后生效」提示弥合，ADR 0004）。
    // 线程安全：GUI 保存路径单线程调用；与 start/stop 竞态由调用方保证（同 kickClient 语义）。
    std::optional<ConfigFieldError> updateRoutes(const std::string& configDir,
                                                 const std::vector<RouteRule>& rules);

    // 服务器配置整体写回（ticket 25：服务器配置页在线编辑写回 server.json，重启生效——
    // ADR 0004 不做热生效）。
    // configDir: 配置目录（与 start 同语义：空 = 可执行文件同目录）；cfg: 编辑后的完整
    // 服务器配置（GUI 表单组装：全部真实字段，spec：只展示真实字段——认证开关/协议版本
    // 等幻影字段不在配置模型中）。
    // 流程：读取现有 server.json 并逐字段更新值（ordered_json 键序保持——已存在键保持
    // 原位置，缺失键按规范顺序追加，未知键保留：写回不丢内容哲学，同 updateRoutes）→
    // 复用启动同一套校验链整体校验（validateServerConfig：端口范围/线程数/布尔/整数/
    // 断线阈值 ≥ 心跳周期/日志级别枚举）→ 通过后 ConfigWriter 写回（.bak 备份 + 原子写）。
    // 读取失败（文件缺失/JSON 语法非法）时从零构造规范文档（键序与示例文件一致）——
    // 配置文件损坏时仍可经 GUI 保存修复（免手编 JSON 承诺：写回以表单值为准）。
    // 返回 nullopt = 写盘成功（含备份）；否则校验/写盘错误（field 定位到具体字段如
    // "tcpPort" / "heartbeatTimeoutSec" / "log.level"，reason 中文——GUI 保存失败对话框
    // 数据源；field 为空 = 文件级错误（写盘失败））。校验失败不写盘：返回错误时原文件
    // 与 .bak 均未改动。
    // 与运行状态无关（停止时亦可保存——文件层操作；「重启后生效」语义天然覆盖两种状态；
    // 运行中写回后引擎运行态不变，界面以「重启后生效」提示弥合，ADR 0004）。
    // 线程安全：GUI 保存路径单线程调用；与 start/stop 竞态由调用方保证（同 kickClient 语义）。
    std::optional<ConfigFieldError> updateServerConfig(const std::string& configDir,
                                                       const ServerConfig& cfg);

    // 最近一次 start 的失败详情（start 返回 false 后读取；成功后重置为 None）
    const StartError& lastStartError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace nexalink
