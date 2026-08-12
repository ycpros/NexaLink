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
#include <string>

namespace nexalink {

// 引擎库版本号（语义化版本 x.y.z）：构建产物标识与日志头使用；
// 骨架阶段初始版本，后续切片完成核心功能后按里程碑递增。
extern const char* const kEngineVersion;

// 会话事件类型（spec：会话事件即推——连接/断开/心跳超时三种；注册成功不产生独立事件，
// 由 Connected 后的注册应答体现。注：注册成功曾作为独立事件实现，code review 规格轴
// 判定为范围膨胀后移除，见 ticket 12 Comments）
enum class SessionEventType {
    Connected,        // 连接建立（TCP accept / UDP 首包创建会话）
    Disconnected,     // 断开（对端关闭 / 错误 / 引擎踢出 / 服务器停止）
    HeartbeatTimeout, // 心跳超时断开（服务器主动断开）
};

// 会话事件负载（GUI 客户端列表/系统日志展示数据源；统计快照/消息行轨道随 ticket 14 接入）
struct SessionEvent {
    SessionEventType type = SessionEventType::Connected;
    std::string clientId;   // 已注册会话的客户端 ID（未注册/被拒连接为空串）
    std::string peerIp;     // 对端 IP（文本形式，IPv4/IPv6 随 ZLToolKit SockInfo）
    uint16_t peerPort = 0;  // 对端端口
    std::string reason;     // 断开原因描述（Connected 时为空）
};

// 启动错误分类（spec：配置错误详情 / 端口冲突 / 初始化失败）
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
// 生命周期：start（配置目录）/ stop（幂等、可重复）；事件订阅：会话事件回调集合（GUI 包装为 Qt 信号）；
// 会话操作：按客户端 ID 断开会话；启动错误：结构化返回。
// 线程安全：start/stop/kickClient/事件订阅可任意线程调用；事件回调在引擎内部线程（会话 poller）触发，
// 须快速返回且不得抛异常（引擎侧有异常保护，阻塞回调会拖慢 poller 线程）；
// GUI 侧将回调转 queued connection（spec：GUI→引擎命令经引擎 API 异步投递 poller 线程）。
// 本切片实现会话事件轨道与断开会话；统计快照/消息行轨道随 ticket 14 统计层接入。
class Engine {
public:
    using SessionEventCallback = std::function<void(const SessionEvent&)>;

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

    // 按客户端 ID 断开会话（GUI「断开所选」；跨线程安全——注册表定位 → 会话表定位 →
    // 经事件循环投递到会话 poller 线程执行，spec：发送纪律——引擎对外命令一律经 EventPoller::async 投递）。
    // 会话不存在或已断开时静默忽略（无错误返回）。
    void kickClient(const std::string& clientId);

    // 最近一次 start 的失败详情（start 返回 false 后读取；成功后重置为 None）
    const StartError& lastStartError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace nexalink
