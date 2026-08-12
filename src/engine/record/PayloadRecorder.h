/**
 * @file PayloadRecorder.h
 * @brief 报文记录模块：环形缓冲（每会话 500 + 全局 10000）保存完整线上帧，导出 API 数据源。
 *
 * 记录范围（ticket 22 定案）：RX = 业务消息进入路由（会话层 handleFrame 步骤 5 接入）、
 * TX = 每次投递一条（会话层 deliverFrame 接入）；SYS 事件不记录（失败帧字节不可得，无报文可记）。
 * 性能代价（ticket 03 明示）：记录须拷贝 Buffer——本模块在 record 时重编码完整帧并转 hex
 * （产物为独立拷贝，不持有 ZLToolKit Buffer 引用），开关关闭时 record 零成本（单 bool 判定）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "engine.h"              // RecordedMessage / RecordFilter / MessageDirection
#include "protocol/FrameCodec.h"  // FrameHeader（记录入参：完整帧重编码数据源）

namespace nexalink {

// 报文记录器（会话共享上下文持有，随引擎运行期生命周期）。
// 线程安全：record/exportSnapshot 跨会话 poller 线程与导出调用方（GUI/测试线程）并发调用，
// 内部互斥锁保护缓冲与计数；enabled 构造后只读（无锁）。
class PayloadRecorder {
public:
    // 构造。enabled: recordMessagePayload 开关（server.json，默认关——关闭时 record 零成本）
    explicit PayloadRecorder(bool enabled);

    // 记录一帧完整报文（会话 poller 线程调用；开关关闭时立即返回）。
    // direction: 方向（RX/TX；记录范围见文件头注释）；timestampMs: 记录时刻（服务器毫秒时钟）；
    // clientId: 会话注册身份（RX 来源 / TX 目标，未注册为空串）；
    // header: 帧头（RX 取解码原值——ver/flags 如实记录；TX 按发送侧构造，与 sendFrame 一致）；
    // payload/payloadLen: 载荷字节（完整帧 hex = 帧头+载荷+CRC32 重编码，字节与线上帧一致）。
    // 容量定案（ticket 03）：全局 10000 满则滚动丢弃最旧；会话 500 满则丢弃该会话最旧一条
    //（deque 中段擦除 O(n)，n ≤ 全局上限——记录为诊断性功能，性能代价 ticket 03 明示）
    void record(MessageDirection direction, uint64_t timestampMs, std::string clientId,
                const FrameHeader& header, const uint8_t* payload, size_t payloadLen);

    // 导出快照（任意线程）：按过滤条件（会话 ID 精确 / 消息 ID 精确 / 方向精确；
    // 空条件不过滤）锁内拷贝匹配条目（追加顺序——跨 poller 并发下时间戳在锁外取样，
    // 相邻条目时间戳可能轻微逆序，展示层容错），返回独立快照
    std::vector<RecordedMessage> exportSnapshot(const RecordFilter& filter) const;

    // 记录开关状态（构造后只读；GUI 导出提示「报文记录未开启」的引擎侧数据源，无锁）
    bool enabled() const { return m_enabled; }

    // 每会话记录上限（条）：会话满上限后滚动丢弃该会话最旧一条（ticket 03 定案 500）
    static constexpr uint32_t kPerSessionRecordLimit = 500;
    // 全局记录上限（条）：总缓冲满上限后滚动丢弃全局最旧一条（ticket 03 定案 10000）
    static constexpr uint32_t kGlobalRecordLimit = 10000;

private:
    // 记录一帧（enabled 已判定）：重编码完整帧 → hex → 会话上限滚动（中段擦除最旧）→ 追加 →
    // 全局上限滚动（队首弹出）。调用方须已持锁
    void appendLocked(MessageDirection direction, uint64_t timestampMs, std::string clientId,
                      const FrameHeader& header, const uint8_t* payload, size_t payloadLen);

    // 缓冲内条目是否满足过滤条件（导出快照逐条判定；空条件恒真）
    static bool matchesFilter(const RecordedMessage& entry, const RecordFilter& filter);

    const bool m_enabled;                          // 记录开关（recordMessagePayload；构造后只读）
    mutable std::mutex m_mutex;                    // 保护以下成员（多 poller 记录 + 导出并发）
    std::deque<RecordedMessage> m_entries;         // 全局环形缓冲（时间升序，最新在后；上限 kGlobalRecordLimit）
    std::unordered_map<std::string, uint32_t> m_sessionCount;  // 会话 ID → 缓冲内条目数（会话上限判定）
};

}  // namespace nexalink
