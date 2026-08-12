/**
 * @file TxCliClient.h
 * @brief tx_cli 协议客户端：ZLToolKit TcpClient/UdpClient 之上的仿真客户端封装。
 *
 * 职责边界：本模块只做网络收发与帧级处理（连接/发送/组帧/控制消息解码显示），
 * 不承载命令行语义——动作序列（注册/心跳/发送/断开）编排在 main.cpp。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Network/TcpClient.h"  // toolkit::TcpClient（TCP 客户端基类）
#include "Network/UdpClient.h"  // toolkit::UdpClient（UDP 客户端基类）

#include "protocol/FrameAssembler.h"  // FrameAssembler（TCP 收流组帧）
#include "protocol/FrameCodec.h"      // Frame / FrameHeader / FrameStatus（帧结构）

namespace nexalink {

// TcpCliSession 是 TCP 仿真客户端（ZLToolKit TcpClient 子类）：覆写 onConnect/onRecv/onError
// 转发到外观对象 TxCliClient。线程安全：回调均在所属 poller 线程；外观经 weak_ptr 判活——
// 主线程析构外观后，在途回调 lock 失败即跳过，无悬垂访问。
class TcpCliSession : public toolkit::TcpClient {
public:
    // 构造。owner: 外观对象（weak_ptr 判活；外观生命周期短于本对象时回调安全跳过）
    explicit TcpCliSession(std::weak_ptr<class TxCliClient> owner);

protected:
    // 连接结果回调（成功与否；poller 线程）
    void onConnect(const toolkit::SockException& ex) override;
    // TCP 收包入口（poller 线程；Buffer 数据区复用不可缓存——须拷贝进组帧器）
    void onRecv(const toolkit::Buffer::Ptr& buf) override;
    // 断开回调（对端关闭/主动 shutdown；poller 线程）
    void onError(const toolkit::SockException& err) override;

private:
    std::weak_ptr<class TxCliClient> m_owner;  // 外观弱引用（判活转发）
};

// UdpCliSession 是 UDP 仿真客户端（ZLToolKit UdpClient 子类）：onRecvFrom 收 datagram，
// 转发同 TcpCliSession。线程安全：同 TcpCliSession。
class UdpCliSession : public toolkit::UdpClient {
public:
    // 构造。owner: 外观对象（weak_ptr 判活）
    explicit UdpCliSession(std::weak_ptr<class TxCliClient> owner);

protected:
    // UDP 收包入口（poller 线程；单 datagram = 一帧）
    void onRecvFrom(const toolkit::Buffer::Ptr& buf, struct sockaddr* addr, int addrLen) override;
    // 断开回调（主动 shutdown；poller 线程）
    void onError(const toolkit::SockException& err) override;

private:
    std::weak_ptr<class TxCliClient> m_owner;  // 外观弱引用（判活转发）
};

// TxCliClient 是 tx_cli 的客户端外观：TCP/UDP 统一接口（连接/发送/断开/回调）。
// 线程安全：网络回调（连接结果/收帧/断开）在 poller 线程触发；send/start/disconnect
// 可从主线程直接调用——ZLToolKit 客户端 Socket 默认开互斥锁（createSocket(poller, true)），
// 跨线程 send 安全（spec 发送纪律仅约束服务器端 enable_mutex=false 的会话）。
// 收帧路径：TCP 经 FrameAssembler 组帧（半包/粘包），UDP 单 datagram 即一帧；
// 完整帧统一走 handleFrame（打印 + 控制消息解码 + 帧回调通知等待方）。
class TxCliClient : public std::enable_shared_from_this<TxCliClient> {
public:
    // 连接结果回调（poller 线程；ok=false 时 reason 为失败原因）
    using ConnectCallback = std::function<void(bool ok, const std::string& reason)>;
    // 帧到达回调（poller 线程；已解析的完整帧——控制/业务统一；须快速返回）
    using FrameCallback = std::function<void(const Frame&)>;
    // 断开回调（poller 线程；reason 为断开原因）
    using DisconnectCallback = std::function<void(const std::string& reason)>;

    // 构造。udp: true 用 UDP 客户端；host/port: 服务器地址（host 支持 IP 或域名）。
    // 内部会话在 start 时创建（非构造——enable_shared_from_this 的 weak 引用须对象
    // 构造完成后才可用，构造函数内 shared_from_this() 会抛 bad_weak_ptr）
    TxCliClient(bool udp, std::string host, uint16_t port);

    // 析构：释放内部会话（socket 关闭，连接断开）。在途回调的排空由 main 退出路径负责
    //（EventPollerPool::for_each 同步等待）——会话持外观弱引用，外观析构后回调安全跳过
    ~TxCliClient();

    // 启动连接（内部会话首次创建；TCP 异步连接，结果经连接回调通知；UDP 立即可发）。
    // 跨平台说明：TCP 超时 5s（ZLToolKit startConnect 默认），总时长受 main 的 --timeout 约束
    void start();

    // 发送一帧（帧头 + 载荷 → 编码完整线上帧；控制/业务通用底层）。
    // 返回 false = 未连接/发送失败
    bool sendFrame(const FrameHeader& header, const std::vector<uint8_t>& payload);

    // 发送注册请求（载荷：ID/分组 1B 长度前缀 + 类型 1B，spec 控制消息表 0x0001；seq 内部递增）。
    // 返回 false = 未连接/发送失败（注册应答经帧回调异步到达）
    bool sendRegRequest(const std::string& clientId, const std::string& groupName,
                        uint8_t clientType);

    // 发送心跳（记录发送时刻供应答 RTT 计算；seq 内部递增；应答经帧回调异步到达）
    bool sendHeartbeat();

    // 发送业务消息（msgId/载荷；seq 内部递增——与注册/心跳共用序列）
    bool sendBusiness(uint16_t msgId, const std::vector<uint8_t>& payload);

    // 发送原始字节（--send-raw / 坏帧场景：原样下发，不校验内容）
    bool sendBytes(const std::vector<uint8_t>& bytes);

    // 主动断开（模拟断线；断开事件经断开回调通知——TCP 为 FIN/关闭，UDP 为 socket 关闭）
    void disconnect();

    // 打印一行事件（[+SS.mmm] 前缀 + 正文；stdout 行缓冲由系统保证单次写入原子性）。
    // public static：main.cpp 的动作行（send-raw/坏帧/错误提示）与客户端内部共用同一格式
    static void printLine(const std::string& line);

    // 注册回调（构造后、start 前调用；poller 线程触发，须快速返回不得阻塞）
    void setConnectCallback(ConnectCallback cb) { m_connectCb = std::move(cb); }
    void setFrameCallback(FrameCallback cb) { m_frameCb = std::move(cb); }
    void setDisconnectCallback(DisconnectCallback cb) { m_disconnectCb = std::move(cb); }

private:
    friend class TcpCliSession;
    friend class UdpCliSession;

    // ---- 内部会话事件转发（poller 线程；外观判活由会话弱引用保证）----
    void onTcpConnect(const toolkit::SockException& ex);
    void onTcpRecv(const toolkit::Buffer::Ptr& buf);
    void onTcpError(const toolkit::SockException& err);
    void onUdpRecv(const toolkit::Buffer::Ptr& buf);
    void onUdpError(const toolkit::SockException& err);

    // 完整帧统一处理（poller 线程）：打印帧信息（含控制消息解码详情）→ 帧回调。
    // 控制消息解码失败（ProtocolException）只打印警告不回调（服务器不回坏帧，防御性）
    void handleFrame(const Frame& frame);

    // 创建内部会话（start 首次调用；对象构造完成后 shared_from_this 可用——
    // 会话持外观弱引用判活，回调经 lock 转发）
    void createSessions();

    // 帧载荷十六进制预览（前 64B，超长加省略号；空载荷显示 "-"）
    static std::string payloadHex(const std::vector<uint8_t>& payload);

    // 内部会话是否已创建（start 后为真；sendBytes/disconnect 前置检查——未 start 空操作）
    bool sessionReady() const {
        return m_udp ? static_cast<bool>(m_udpSess) : static_cast<bool>(m_tcpSess);
    }

    bool m_udp;                                 // 传输类型（构造定，不可变）
    std::string m_host;                         // 服务器地址（文本；IP 或域名）
    uint16_t m_port = 0;                        // 服务器端口
    std::shared_ptr<TcpCliSession> m_tcpSess;   // TCP 会话（udp=false 时持有；poller 绑定构造时）
    std::shared_ptr<UdpCliSession> m_udpSess;   // UDP 会话（udp=true 时持有）
    std::unique_ptr<FrameAssembler> m_assembler;  // TCP 组帧器（仅 poller 线程访问；默认 8MB 与服务器默认一致）
    std::string m_peerInfo;                     // 对端展示串（"127.0.0.1:9000 (tcp)" 形式）
    uint32_t m_seq = 0;                         // 帧序号计数器（每帧 +1；spec：Seq 仅追踪用途，4B 回绕自然处理）
    uint64_t m_lastHbTsMs = 0;                  // 最近发送心跳的时刻（启动起毫秒；应答 RTT = 收到时刻 - 发送时刻，
                                                // 回显对照 = 应答回显时间戳与本值比较）
    ConnectCallback m_connectCb;                // 连接结果回调（poller 线程）
    FrameCallback m_frameCb;                    // 帧回调（poller 线程）
    DisconnectCallback m_disconnectCb;          // 断开回调（poller 线程）
};

}  // namespace nexalink
