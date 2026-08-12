/**
 * @file main.cpp
 * @brief tx_cli 模拟客户端入口：命令行解析、动作序列编排（注册/心跳/发帧/断开）与帮助输出。
 *
 * 职责边界：本文件只做命令行语义（参数解析与动作编排），网络收发与帧处理在 TxCliClient。
 * 输出统一英文 ASCII（跨平台纪律：不依赖 GUI/控制台特定编码——Windows 控制台 GBK 代码页
 * 下中文输出会乱码，工具输出全 ASCII；服务器返回的错误描述为 UTF-8 原样透传，
 * 帮助文本提示 Windows 用户 chcp 65001）。
 *
 * @project NexaLink Server
 */

#include <algorithm>  // std::fill（坏帧 CRC 清零）
#include <chrono>     // steady_clock（总超时 deadline 与心跳周期节奏）
#include <condition_variable>
#include <cstdint>
#include <cstdio>     // std::printf / std::fprintf
#include <cstdlib>    // std::atoi
#include <future>     // std::promise/future（退出前排空 poller 队列）
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>    // std::pair / std::move
#include <vector>

#include "Poller/EventPoller.h"   // EventPollerPool（退出前排空在途回调）
#include "Util/logger.h"          // ZLToolKit 日志（AsyncLogWriter 设置，多线程安全前提）

#include "protocol/ControlMessages.h"  // 控制消息 ID 与编解码（注册应答结果码判定）
#include "protocol/FrameCodec.h"       // 帧常量/编解码（坏帧构造）
#include "protocol/Identifier.h"       // isValidIdentifier（注册参数预检）
#include "protocol/MessageRegistry.h"  // 消息 ID 常量（名称解析用）
#include "protocol/ProtocolException.h"  // ProtocolException（注册应答解码防御）
#include "TxCliClient.h"               // 客户端外观（本文件编排调用）

using namespace nexalink;

namespace {

// ---- 命令行模型 ----

// 动作类型（命令行按序执行的每一条命令；字段按类型复用）
enum class ActionKind {
    Register,     // 注册（clientId/group/clientType 字段）
    Heartbeat,    // 心跳（heartbeatCount：-1 = 无限）
    Send,         // 发送业务消息（msgId/payload）
    SendRaw,      // 发送原始帧（rawBytes）
    BadFrame,     // 发送解析失败帧（CRC 错误）
    Disconnect,   // 模拟断开
};

// 一条命令动作（kind 决定使用的字段；其余字段默认空）
struct Action {
    ActionKind kind = ActionKind::Disconnect;
    std::string clientId;             // Register：客户端 ID（[A-Za-z0-9_-] 1–32）
    std::string group;                // Register：分组名（须存在于服务器组列表）
    int clientType = 0;               // Register：客户端类型（0-3）
    int heartbeatCount = -1;          // Heartbeat：次数；-1 = 无限（直到断开/超时/Ctrl+C）
    uint16_t msgId = 0;               // Send：消息 ID
    std::vector<uint8_t> payload;     // Send：载荷字节
    std::vector<uint8_t> rawBytes;    // SendRaw：原始字节（完整线上帧）
};

// 命令行解析结果
struct Options {
    bool udp = false;                 // 传输类型：true = UDP，false = TCP
    std::string host = "127.0.0.1";   // 服务器地址（IP 或域名）
    uint16_t port = 0;                // 服务器端口
    std::vector<Action> actions;      // 动作序列（按序执行）
    int timeoutSec = 30;              // 总超时（秒）
    bool showHelp = false;            // 请求帮助（-h/--help）
};

// ---- 同步状态（主线程等待 / poller 线程回调通知）----

// 主线程与客户端回调之间的同步状态（互斥 + 条件变量；回调在 poller 线程写入）
struct SyncState {
    std::mutex mtx;                   // 保护全部字段（主线程读 + poller 线程写）
    std::condition_variable cv;       // 状态变化通知
    bool connectDone = false;         // 连接结果已到（TCP 回调 / UDP 立即可用）
    bool connectOk = false;           // 连接成功
    std::string connectErr;           // 连接失败原因（打印用）
    bool regDone = false;             // 注册应答已到
    bool regOk = false;               // 注册应答结果码 0（成功）
    int hbAckCount = 0;               // 心跳应答累计计数（心跳缺失提示用）
    bool disconnected = false;        // 断开事件已发生
};

// 等待谓词满足或 deadline 到达（返回谓词最终值；wait_until 让出 CPU，poller 线程照常运行）
template <typename Pred>
bool waitFor(SyncState& s, Pred pred, std::chrono::steady_clock::time_point deadline) {
    std::unique_lock<std::mutex> lock(s.mtx);
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return pred();
        }
        s.cv.wait_until(lock, deadline);
    }
    return true;
}

// ---- 参数解析辅助 ----

// 大小写不敏感字符串比较（消息 ID 名称 / 客户端类型名称解析用）
bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const char ca = a[i], cb = b[i];
        const char la = (ca >= 'A' && ca <= 'Z') ? static_cast<char>(ca - 'A' + 'a') : ca;
        const char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<char>(cb - 'A' + 'a') : cb;
        if (la != lb) {
            return false;
        }
    }
    return true;
}

// 十六进制字符串 → 字节序列（允许空格/逗号/分号分隔与 0x 前缀；奇数半字节/非法字符 → false）。
// 用于 --send 载荷与 --send-raw 原始帧解析（覆盖任意字节场景，spec：发送十六进制原始帧）
bool parseHex(std::string_view s, std::vector<uint8_t>& out) {
    out.clear();
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    int hi = 0;              // 当前字节高半字节（有半字节时有效）
    bool haveNibble = false; // 半字节对齐状态（true = 已收高半字节，待低半字节）
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        // 分隔符跳过
        if (c == ' ' || c == '\t' || c == ',' || c == ';') {
            continue;
        }
        // 0x/0X 前缀跳过（仅允许出现在字节边界——半字节中间出现即非法）
        if (c == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
            if (haveNibble) {
                return false;
            }
            ++i;  // 跳过 'x'（外层循环 +1 跳过 '0'）
            continue;
        }
        const int v = nibble(c);
        if (v < 0) {
            return false;
        }
        if (!haveNibble) {
            hi = v;
            haveNibble = true;
        } else {
            out.push_back(static_cast<uint8_t>((hi << 4) | v));
            haveNibble = false;
        }
    }
    return !haveNibble;  // 奇数个半字节（如 "ABC"）→ 非法
}

// 名称 → ID 反向表（按名称发送的便利；与 protocol/MessageRegistry 的 ID→名称表同步维护——
// 表项变更须两处同时更新；11 项小表线性扫描 + 大小写不敏感）
const std::pair<std::string_view, uint16_t> kNameToId[] = {
    {"RegRequest", kMsgIdRegRequest},
    {"RegResponse", kMsgIdRegResponse},
    {"Heartbeat", kMsgIdHeartbeat},
    {"HeartbeatAck", kMsgIdHeartbeatAck},
    {"ErrorReport", kMsgIdErrorReport},
    {"PositionUpdate", kMsgIdPositionUpdate},
    {"ControlCommand", kMsgIdControlCommand},
    {"WeaponEvent", kMsgIdWeaponEvent},
    {"FormationState", kMsgIdFormationState},
    {"EntityState", kMsgIdEntityState},
    {"TrackBatch", kMsgIdTrackBatch},
};

// 消息 ID 解析：0x 前缀十六进制 / 裸十六进制数字 / 内置名称（大小写不敏感）。
// 裸数字按十六进制理解（协议 ID 的十六进制表示惯例，帮助文本说明）
std::optional<uint16_t> parseMsgId(std::string_view s) {
    for (const auto& [name, id] : kNameToId) {
        if (iequals(s, name)) {
            return id;
        }
    }
    size_t i = 0;
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        i = 2;
    }
    // 无 0x 前缀时也按十六进制（1–4 位）；"0" 单独出现歧义拒绝（0x0000 保留 ID 无发送意义）
    if (i >= s.size() || s.size() - i > 4) {
        return std::nullopt;
    }
    uint32_t v = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        const int d = (c >= '0' && c <= '9')   ? c - '0'
                      : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                      : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                               : -1;
        if (d < 0) {
            return std::nullopt;
        }
        v = (v << 4) | static_cast<uint32_t>(d);
    }
    if (v == 0 && s.size() == 1) {
        return std::nullopt;
    }
    return static_cast<uint16_t>(v);
}

// 客户端类型解析：数字 0-3 或名称（simnode/display/sensor/generic，大小写不敏感）
std::optional<uint8_t> parseClientType(std::string_view s) {
    if (s.size() == 1 && s[0] >= '0' && s[0] <= '3') {
        return static_cast<uint8_t>(s[0] - '0');
    }
    if (iequals(s, "simnode") || iequals(s, "node")) {
        return static_cast<uint8_t>(ClientType::SimNode);
    }
    if (iequals(s, "display")) {
        return static_cast<uint8_t>(ClientType::Display);
    }
    if (iequals(s, "sensor")) {
        return static_cast<uint8_t>(ClientType::Sensor);
    }
    if (iequals(s, "generic")) {
        return static_cast<uint8_t>(ClientType::Generic);
    }
    return std::nullopt;
}

// 主机:端口解析（按最后一个 ':' 分隔；host 支持 IP 或域名，端口 1–65535）
bool parseHostPort(std::string_view s, std::string& host, uint16_t& port) {
    const size_t sep = s.rfind(':');
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= s.size()) {
        return false;
    }
    uint32_t v = 0;
    for (const char c : s.substr(sep + 1)) {
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10 + static_cast<uint32_t>(c - '0');
        if (v > 65535) {
            return false;
        }
    }
    if (v == 0) {
        return false;
    }
    host = std::string(s.substr(0, sep));
    port = static_cast<uint16_t>(v);
    return true;
}

// 纯十进制数字判定（--heartbeat N / --timeout N 的参数消费判定）
bool isDecimal(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    for (const char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

// ---- 命令行解析 ----

// 解析命令行（手写逐参数解析：参数集小且固定，无引号/转义语义）。
// 返回 false 时 err 为失败原因（用法错误，退出码 2）；-h/--help → showHelp=true 直接返回
bool parseArgs(int argc, char** argv, Options& opt, std::string& err) {
    int i = 1;
    // 参数消费辅助：取当前参数的下一个（越界 → 报"缺少参数"）。
    // 注意 ++i 前置自增：调用时 i 指向选项名自身，须取 argv[i+1] 并让循环跳过已消费的参数
    auto needArg = [&](const char* name) -> std::optional<std::string_view> {
        if (i + 1 >= argc) {
            err = std::string("missing argument for ") + name;
            return std::nullopt;
        }
        return std::string_view(argv[++i]);
    };
    for (; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            opt.showHelp = true;
            return true;  // 帮助优先：不再校验其他参数
        }
        if (arg == "--tcp" || arg == "--udp") {
            // 连接方式（二选一）：解析 host:port
            if (opt.port != 0) {
                err = "specify only one of --tcp/--udp";
                return false;
            }
            const auto val = needArg(arg.data());
            if (!val) {
                return false;
            }
            if (!parseHostPort(*val, opt.host, opt.port)) {
                err = std::string("invalid host:port '") + std::string(*val) +
                      "' (expect e.g. 127.0.0.1:9000)";
                return false;
            }
            opt.udp = (arg == "--udp");
            continue;
        }
        if (arg == "--register") {
            // 注册：ID / 分组 / 类型（ID 与分组预检复用引擎校验——字符集 [A-Za-z0-9_-] 1–32，
            // 非法在本地提示而非等服务器拒绝）
            Action a;
            a.kind = ActionKind::Register;
            const auto id = needArg("--register");
            if (!id) {
                return false;
            }
            if (!isValidIdentifier(*id)) {
                err = "invalid client id '" + std::string(*id) +
                      "' (charset [A-Za-z0-9_-], length 1-32)";
                return false;
            }
            a.clientId = std::string(*id);
            const auto group = needArg("--register");
            if (!group) {
                return false;
            }
            if (!isValidIdentifier(*group)) {
                err = "invalid group name '" + std::string(*group) +
                      "' (charset [A-Za-z0-9_-], length 1-32)";
                return false;
            }
            a.group = std::string(*group);
            const auto type = needArg("--register");
            if (!type) {
                return false;
            }
            const auto t = parseClientType(*type);
            if (!t) {
                err = "invalid client type '" + std::string(*type) +
                      "' (0-3 or simnode/display/sensor/generic)";
                return false;
            }
            a.clientType = *t;
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--heartbeat") {
            // 心跳：可选次数（纯十进制才消费；缺省 -1 = 无限）
            Action a;
            a.kind = ActionKind::Heartbeat;
            if (i + 1 < argc && isDecimal(argv[i + 1])) {
                const int n = std::atoi(argv[++i]);
                if (n < 1) {
                    err = "--heartbeat count must be >= 1";
                    return false;
                }
                a.heartbeatCount = n;
            }
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--send") {
            // 业务消息：消息 ID 必填；载荷 hex 可选（下一参数以 '-' 开头视为缺省）
            Action a;
            a.kind = ActionKind::Send;
            const auto id = needArg("--send");
            if (!id) {
                return false;
            }
            const auto mid = parseMsgId(*id);
            if (!mid) {
                err = "invalid message id '" + std::string(*id) +
                      "' (hex like 0x1001, or name like PositionUpdate)";
                return false;
            }
            a.msgId = *mid;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                if (!parseHex(argv[++i], a.payload)) {
                    err = "invalid hex payload for --send";
                    return false;
                }
            }
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--send-raw") {
            // 原始帧：完整线上帧字节（头 + 载荷 + CRC），原样发送
            Action a;
            a.kind = ActionKind::SendRaw;
            const auto hex = needArg("--send-raw");
            if (!hex) {
                return false;
            }
            if (!parseHex(*hex, a.rawBytes) || a.rawBytes.empty()) {
                err = "invalid hex for --send-raw (expect full frame bytes: header+payload+crc)";
                return false;
            }
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--bad-frame") {
            // 解析失败帧：工具构造 CRC 错误的业务帧，服务器按 spec 丢弃 + 计数
            Action a;
            a.kind = ActionKind::BadFrame;
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--disconnect") {
            Action a;
            a.kind = ActionKind::Disconnect;
            opt.actions.push_back(std::move(a));
            continue;
        }
        if (arg == "--timeout") {
            const auto val = needArg("--timeout");
            if (!val) {
                return false;
            }
            if (!isDecimal(*val)) {
                err = "invalid --timeout value (expect seconds)";
                return false;
            }
            opt.timeoutSec = std::atoi(val->data());
            if (opt.timeoutSec < 1) {
                err = "--timeout must be >= 1";
                return false;
            }
            continue;
        }
        err = "unknown argument '" + std::string(arg) + "'";
        return false;
    }
    // 连接方式必填（帮助文本提示：--tcp 或 --udp 必须出现）
    if (opt.port == 0) {
        err = "missing connection endpoint (--tcp HOST:PORT or --udp HOST:PORT)";
        return false;
    }
    return true;
}

// ---- 动作执行 ----

// 构造坏帧（解析失败帧）：合法帧编码后把 CRC 尾部 4B 清零——服务器 CRC 校验失败 →
// 丢弃 + 计数 + WARN（spec：CRC 失败默认关升级断开，仅丢弃）。seq 固定 0（坏帧无追踪价值）
std::vector<uint8_t> makeBadFrame() {
    FrameHeader header;
    header.ver = kFrameProtocolVersion;
    header.msgId = kMsgIdPositionUpdate;
    header.seq = 0;
    std::vector<uint8_t> frame = encodeFrame(header, "BADFRAME!");
    std::fill(frame.end() - static_cast<ptrdiff_t>(kFrameCrcSize), frame.end(), 0);
    return frame;
}

// 字节 → 十六进制展示串（发送原始帧/坏帧的 sent 行打印用；大端逐字节）
std::string formatBytesHex(const std::vector<uint8_t>& bytes) {
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (const uint8_t b : bytes) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02X", b);
        hex += buf;
    }
    return hex;
}

// 执行一条动作（等待其完成条件或超时）。
// 返回 true 继续下一动作；false = 运行错误（连接失败/注册被拒/发送失败/等待超时）已打印
bool runAction(const Action& a, const std::shared_ptr<TxCliClient>& client, SyncState& sync,
               std::chrono::steady_clock::time_point deadline) {
    switch (a.kind) {
    case ActionKind::Register: {
        // 注册：发送后等待注册应答（结果码 0 = 成功；服务器拒绝时应答行已含原因，
        // 这里按失败退出——脚本化场景以退出码区分成功/被拒）
        {
            std::lock_guard<std::mutex> lock(sync.mtx);
            sync.regDone = false;
            sync.regOk = false;
        }
        if (!client->sendRegRequest(a.clientId, a.group,
                                    static_cast<uint8_t>(a.clientType))) {
            TxCliClient::printLine("error: not connected, register failed");
            return false;
        }
        waitFor(sync, [&] { return sync.regDone || sync.disconnected; }, deadline);
        std::lock_guard<std::mutex> lock(sync.mtx);
        if (!sync.regDone) {
            if (sync.disconnected) {
                TxCliClient::printLine("error: connection closed before registration response");
            } else {
                TxCliClient::printLine("error: timeout waiting for registration response");
            }
            return false;
        }
        if (!sync.regOk) {
            TxCliClient::printLine("error: registration rejected by server");
            return false;
        }
        return true;
    }
    case ActionKind::Heartbeat: {
        // 周期心跳：3s 间隔发送并等待应答（应答行与 RTT 由客户端打印，这里按发送次数编排节奏）。
        // 周期固定 3s：工具是通用客户端不解析服务器配置，取 spec 默认心跳周期值——
        // 服务器可配周期时（如集成测试 1s/4s 加速配置）工具周期不变，应答缺失由下方提示行暴露。
        // 次数指定 → 发满 N 次即止（应答缺失仅提示不报错——发送已成功，服务器无响应非工具责任）；
        // 无限 → 直到断开 / 总超时 / Ctrl+C（后两者为预期退出，非错误）。
        const auto period = std::chrono::seconds(3);
        int sent = 0;
        while (a.heartbeatCount < 0 || sent < a.heartbeatCount) {
            {
                std::lock_guard<std::mutex> lock(sync.mtx);
                if (sync.disconnected) {
                    TxCliClient::printLine("connection lost, heartbeat stopped");
                    return true;  // 断开结束心跳：模拟断线场景的预期路径，非错误
                }
            }
            if (!client->sendHeartbeat()) {
                TxCliClient::printLine("error: not connected, heartbeat failed");
                return false;
            }
            ++sent;
            // 等待窗口 = 3s 周期与全局 deadline 的较小者（应答不到不阻塞，周期节奏照走）
            auto tickDeadline = std::chrono::steady_clock::now() + period;
            if (tickDeadline > deadline) {
                tickDeadline = deadline;
            }
            waitFor(sync, [&] { return sync.disconnected; }, tickDeadline);
            if (std::chrono::steady_clock::now() >= deadline) {
                if (a.heartbeatCount > 0) {
                    TxCliClient::printLine("error: timeout, heartbeat acks incomplete");
                    return false;  // 次数指定而全局超时 = 未完成任务 → 错误
                }
                TxCliClient::printLine("timeout reached, heartbeat stopped");
                return true;  // 无限心跳超时 = 预期退出 → 正常
            }
        }
        // 发满 N 次后核对应答：缺失时提示（服务器无响应 / 周期不匹配；不改变退出码）
        {
            std::lock_guard<std::mutex> lock(sync.mtx);
            if (sync.hbAckCount < sent) {
                TxCliClient::printLine("warn: " + std::to_string(sent - sync.hbAckCount) +
                                       " of " + std::to_string(sent) + " heartbeat acks missing");
            }
        }
        return true;
    }
    case ActionKind::Send: {
        // 发送业务消息：立即完成（无确认协议——路由投递由接收方显示证明；
        // 未注册等身份错误服务器回错误报告，经帧回调异步打印）
        if (!client->sendBusiness(a.msgId, a.payload)) {
            TxCliClient::printLine("error: not connected, send failed");
            return false;
        }
        return true;
    }
    case ActionKind::SendRaw: {
        // 发送原始帧：原样下发（覆盖任意字节场景；帧内容合法性由用户负责）
        if (!client->sendBytes(a.rawBytes)) {
            TxCliClient::printLine("error: not connected, send failed");
            return false;
        }
        TxCliClient::printLine("sent raw frame len=" + std::to_string(a.rawBytes.size()) +
                               " hex=" + formatBytesHex(a.rawBytes));
        return true;
    }
    case ActionKind::BadFrame: {
        // 发送解析失败帧：CRC 错误帧原样下发，服务器丢弃 + 计数（日志可见）
        const std::vector<uint8_t> frame = makeBadFrame();
        if (!client->sendBytes(frame)) {
            TxCliClient::printLine("error: not connected, send failed");
            return false;
        }
        TxCliClient::printLine("sent bad frame (crc corrupted) len=" + std::to_string(frame.size()) +
                               " hex=" + formatBytesHex(frame));
        return true;
    }
    case ActionKind::Disconnect: {
        // 模拟断开：本地 shutdown（TCP 发 FIN；UDP 关闭 socket）。
        // 断开回调通常毫秒级到达；5s 内未确认仅警告不失败（连接状态由后续动作自然暴露）
        client->disconnect();
        auto discDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        if (discDeadline > deadline) {
            discDeadline = deadline;
        }
        waitFor(sync, [&] { return sync.disconnected; }, discDeadline);
        std::lock_guard<std::mutex> lock(sync.mtx);
        if (!sync.disconnected) {
            TxCliClient::printLine("warn: disconnect not confirmed, continuing");
        }
        return true;
    }
    }
    return true;
}

// ---- 帮助与用法文本 ----

// 帮助文本（含端到端演示操作说明——ticket 16 验收：操作说明在工具帮助输出中）。
// 全英文 ASCII（跨平台纪律：不依赖控制台特定编码）
void printHelp() {
    std::printf(
        "tx_cli - NexaLink simulation client (TCP/UDP)\n"
        "\n"
        "Usage:\n"
        "  tx_cli <--tcp HOST:PORT | --udp HOST:PORT> [action...]\n"
        "\n"
        "Actions (executed in order):\n"
        "  --register ID GROUP TYPE    register with the server; TYPE is 0-3 or\n"
        "                              simnode|display|sensor|generic\n"
        "  --heartbeat [N]             send heartbeats every 3s and show acks (RTT);\n"
        "                              N = count, omitted = infinite (ends on\n"
        "                              disconnection, --timeout or Ctrl+C)\n"
        "  --send MSGID [HEX]          send a business message; MSGID is hex (0x1001)\n"
        "                              or a name (PositionUpdate, TrackBatch, ...);\n"
        "                              HEX payload optional (hex bytes, e.g. 01020304)\n"
        "  --send-raw HEX              send raw frame bytes as-is (header+payload+CRC)\n"
        "  --bad-frame                 send a frame with a broken CRC (parse-failure\n"
        "                              scenario; the server drops it and counts it)\n"
        "  --disconnect                disconnect from the server\n"
        "\n"
        "Options:\n"
        "  --timeout SEC               total timeout in seconds (default 30)\n"
        "  -h, --help                  show this help\n"
        "\n"
        "End-to-end demo (two clients exchanging messages through the server):\n"
        "  1. Start the server with the bundled example configs (default tcp 9000 /\n"
        "     udp 9001; example rules: PositionUpdate AIR->DISPLAY etc.).\n"
        "  2. Terminal A (display terminal):\n"
        "       tx_cli --tcp 127.0.0.1:9000 --register DISPLAY-A DISPLAY 1 --heartbeat\n"
        "  3. Terminal B (simulation node):\n"
        "       tx_cli --tcp 127.0.0.1:9000 --register AIR-A AIR 0 --send 0x1001 01020304\n"
        "  4. The PositionUpdate message is routed by the server and printed by\n"
        "     terminal A; heartbeats keep both clients alive. Press Ctrl+C to stop\n"
        "     an infinite heartbeat.\n"
        "\n"
        "Notes:\n"
        "  - Exit code: 0 = success, 1 = runtime error, 2 = usage error.\n"
        "  - Output is ASCII except server-provided descriptions (UTF-8). On Windows\n"
        "    consoles run `chcp 65001` to show UTF-8 text correctly.\n");
}

// 出错时打印的简短用法（一行；完整帮助见 --help）
void printUsage() {
    std::fprintf(stderr,
                 "usage: tx_cli <--tcp HOST:PORT | --udp HOST:PORT> [action...]  (tx_cli --help)\n");
}

}  // namespace

// 程序入口：解析命令行 → 建立客户端与回调 → 按序执行动作 → 退出前排空 poller 队列。
// 退出码：0 成功 / 1 运行错误（连接失败、注册被拒、发送失败、等待超时）/ 2 用法错误
int main(int argc, char** argv) {
    // 日志初始化必须先于任何网络对象：ZLToolKit 多 poller 线程并发打日志须经
    // AsyncLogWriter 串行化（无 writer 时 Logger 同步写 channels 且无锁，多线程竞争
    // 共享状态会崩溃/挂起——集成测试同先例）。替换默认通道（LTrace，写路径在
    // channels 非空时不写 default——Logger::writeChannels_l）：工具自带结构化输出，
    // ZLToolKit 库的 Trace/Debug 细节不刷屏，Warn+ 关键错误保留可见
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    toolkit::Logger::Instance().add(std::make_shared<toolkit::ConsoleChannel>("console", toolkit::LWarn));
    // 事件轮询器池设 1 线程（默认 32）：工具单客户端场景一个 poller 足够；
    // 须在池首次创建（start 建会话）之前设置，EventPollerPool::setPoolSize 仅设静态值
    toolkit::EventPollerPool::setPoolSize(1);

    Options opt;
    std::string parseErr;
    if (!parseArgs(argc, argv, opt, parseErr)) {
        std::fprintf(stderr, "tx_cli: %s\n", parseErr.c_str());
        printUsage();
        return 2;
    }
    if (opt.showHelp) {
        printHelp();
        return 0;
    }

    // 同步状态与客户端（shared_ptr：内部会话持弱引用判活，退出时按序清理）
    SyncState sync;
    auto client = std::make_shared<TxCliClient>(opt.udp, opt.host, opt.port);

    // 回调接线（poller 线程触发 → 锁内更新同步状态 + 唤醒主线程等待）
    client->setConnectCallback([&sync](bool ok, const std::string& reason) {
        std::lock_guard<std::mutex> lock(sync.mtx);
        sync.connectDone = true;
        sync.connectOk = ok;
        sync.connectErr = reason;
        sync.cv.notify_all();
    });
    client->setFrameCallback([&sync](const Frame& frame) {
        std::lock_guard<std::mutex> lock(sync.mtx);
        switch (frame.header.msgId) {
        case kMsgIdRegResponse:
            // 注册应答：解码结果码（防御：载荷非法按被拒处理）
            sync.regDone = true;
            try {
                const RegResponse resp =
                    decodeRegResponse(frame.payload.data(), frame.payload.size());
                sync.regOk = (resp.errorCode == ErrorCode::Ok);
            } catch (const ProtocolException&) {
                sync.regOk = false;
            }
            break;
        case kMsgIdHeartbeatAck:
            ++sync.hbAckCount;
            break;
        default:
            break;
        }
        sync.cv.notify_all();
    });
    client->setDisconnectCallback([&sync](const std::string&) {
        std::lock_guard<std::mutex> lock(sync.mtx);
        sync.disconnected = true;
        sync.cv.notify_all();
    });

    // 总超时 deadline（全部等待共用；无限心跳在到达时按预期退出）
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(opt.timeoutSec);

    // 启动连接（TCP 异步；UDP 立即就绪回调）
    client->start();
    waitFor(sync, [&] { return sync.connectDone || sync.disconnected; }, deadline);
    {
        std::lock_guard<std::mutex> lock(sync.mtx);
        if (!sync.connectOk) {
            TxCliClient::printLine("error: connection failed: " +
                                   (sync.connectErr.empty() ? "unknown" : sync.connectErr));
            return 1;
        }
    }

    // 按序执行动作序列（无动作 = 仅连接成功即退出——连通性检查）
    for (const Action& a : opt.actions) {
        if (!runAction(a, client, sync, deadline)) {
            return 1;
        }
    }

    // 退出前清理：断开并排空 poller 队列（在途回调执行完毕后客户端才析构——
    // 否则 poller 线程可能访问析构中的对象；同 engine.cpp 的 releaseServers 模式）
    client->disconnect();
    toolkit::EventPollerPool::Instance().for_each([](const toolkit::TaskExecutor::Ptr& executor) {
        auto poller = std::static_pointer_cast<toolkit::EventPoller>(executor);
        std::promise<void> done;
        poller->async([&done]() { done.set_value(); });
        done.get_future().wait();
    });
    client.reset();
    return 0;
}
