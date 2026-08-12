/**
 * @file PayloadRecorder.cpp
 * @brief 报文记录模块实现：环形缓冲滚动（每会话 500 + 全局 10000）与过滤快照导出。
 *
 * @project NexaLink Server
 */

#include "PayloadRecorder.h"

#include <cstdint>

#include "HexFormat.h"  // fullHex（完整帧 hex 组装——hex 格式化单一来源）

namespace nexalink {

PayloadRecorder::PayloadRecorder(bool enabled) : m_enabled(enabled) {}

// 记录一帧完整报文（会话 poller 线程；开关关闭零成本——单 bool 判定后直接返回，
// 不触碰缓冲与锁；性能代价 ticket 03 明示：开启后每帧重编码 + hex 转换，均为拷贝）
void PayloadRecorder::record(MessageDirection direction, uint64_t timestampMs,
                             std::string clientId, const FrameHeader& header,
                             const uint8_t* payload, size_t payloadLen) {
    if (!m_enabled) {
        return;  // 记录开关关闭：不记录不拷贝（spec：recordMessagePayload 默认关）
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    appendLocked(direction, timestampMs, std::move(clientId), header, payload, payloadLen);
}

// 记录一帧（调用方已持锁）：重编码完整帧 → hex → 会话上限滚动 → 追加 → 全局上限滚动
void PayloadRecorder::appendLocked(MessageDirection direction, uint64_t timestampMs,
                                   std::string clientId, const FrameHeader& header,
                                   const uint8_t* payload, size_t payloadLen) {
    // 步骤 1：会话上限滚动——该会话已达 500 条时擦除其最旧一条（时间升序下首个同名条目即最旧）。
    // 中段擦除 O(n)（n ≤ 全局上限 10000）：单会话持续灌满时每帧一次扫描，诊断性功能接受
    //（性能代价 ticket 03 明示；替代方案（按会话独立环 + 全局合并视图）复杂度不成比例）
    const auto it = m_sessionCount.find(clientId);
    if (it != m_sessionCount.end() && it->second >= kPerSessionRecordLimit) {
        for (auto entry = m_entries.begin(); entry != m_entries.end(); ++entry) {
            if (entry->clientId == clientId) {
                m_sessionCount[clientId] = it->second - 1;
                m_entries.erase(entry);
                break;
            }
        }
    }
    // 步骤 2：重编码完整线上帧（帧头 + 载荷 + CRC32；产物为独立字节拷贝——记录须拷贝 Buffer，
    // ticket 01 定案 Buffer 不可缓存，本模块不持有任何 ZLToolKit Buffer 引用）
    const std::vector<uint8_t> frame = encodeFrame(header, payload, payloadLen);
    // 步骤 3：完整帧 hex（大写，恒完整不截断——与展示行截断 hex 分层：
    // 展示性能有界用截断，记录诊断用完整，spec：完整报文只在报文记录缓冲；
    // fullHex 为 HexFormat.h 单一来源）
    const std::string hex = fullHex(frame.data(), frame.size());
    // 步骤 4：组装条目并入缓冲（全局上限滚动：满 10000 弹出最旧，计数同步递减）
    RecordedMessage entry;
    entry.direction = direction;
    entry.timestampMs = timestampMs;
    entry.clientId = std::move(clientId);
    entry.msgId = header.msgId;
    entry.payloadLen = static_cast<uint32_t>(payloadLen);
    entry.fullFrameHex = std::move(hex);
    m_entries.push_back(std::move(entry));
    ++m_sessionCount[m_entries.back().clientId];
    while (m_entries.size() > kGlobalRecordLimit) {
        auto& oldest = m_sessionCount[m_entries.front().clientId];
        --oldest;
        if (oldest == 0) {
            m_sessionCount.erase(m_entries.front().clientId);  // 会话条目清零即移除计数（无泄漏增长）
        }
        m_entries.pop_front();
    }
}

// 导出快照：锁内逐条判定过滤条件并拷贝（追加顺序；跨 poller 并发下时间戳为锁外取样，
// 相邻条目可能轻微逆序——展示层容错；回调锁外执行——本函数返回独立快照，调用方持快照调用回调）
std::vector<RecordedMessage> PayloadRecorder::exportSnapshot(const RecordFilter& filter) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<RecordedMessage> out;
    out.reserve(m_entries.size());
    for (const RecordedMessage& entry : m_entries) {
        if (matchesFilter(entry, filter)) {
            out.push_back(entry);
        }
    }
    return out;
}

// 过滤判定（空条件恒真——全部条件为空 = 全量快照；精确匹配语义，见 engine.h RecordFilter）
bool PayloadRecorder::matchesFilter(const RecordedMessage& entry, const RecordFilter& filter) {
    if (!filter.clientId.empty() && entry.clientId != filter.clientId) {
        return false;
    }
    if (filter.msgId.has_value() && entry.msgId != *filter.msgId) {
        return false;
    }
    if (filter.direction.has_value() && entry.direction != *filter.direction) {
        return false;
    }
    return true;
}

}  // namespace nexalink
