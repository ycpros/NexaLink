/**
 * @file FrameAssembler.cpp
 * @brief TCP 组帧器实现：字节级 Magic 扫描、按 Len 分帧、失败静默重同步。
 *
 * @project NexaLink Server
 */

#include "FrameAssembler.h"

#include <limits>  // numeric_limits

namespace nexalink {

// 构造组帧器：保存最大包长（Len 字段上限，超限帧按长度超限分类）
FrameAssembler::FrameAssembler(uint32_t maxPacketSize) : m_maxPacketSize(maxPacketSize) {}

// 追加线上字节：先摊销压缩已消费前缀（保证缓冲 ≤ 一帧上限 + 单次追加块），再拷贝新数据。
// 拷贝是必须的：ZLToolKit onRecv 的 Buffer 数据区复用，不能缓存指针（spec：组帧必须拷贝数据）。
void FrameAssembler::feed(const uint8_t* data, size_t size) {
    if (m_offset != 0) {
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    m_buffer.insert(m_buffer.end(), data, data + size);
}

// 提取一帧：内部循环处理 字节级 Magic 扫描 → 失败丢弃/静默重同步 → 解码器校验，直至产出一个结果。
// 每次调用只产出一个结果，调用方循环调用即逐字节消费——保证失败计数粒度稳定（每坏字节一次魔数错）。
FrameStatus FrameAssembler::extract(Frame& out) {
    for (;;) {
        const uint8_t* data = m_buffer.data() + m_offset;
        const size_t size = m_buffer.size() - m_offset;
        if (m_resync) {
            // 重同步：静默扫描下一 Magic 起点，找到前不报错——失败帧的残留字节不重复计数
            const size_t pos = findMagic(data, size);
            if (pos == std::numeric_limits<size_t>::max()) {
                // 窗口内无完整 Magic：丢弃全部字节，但保留末尾单字节 Magic 高字节（可能是下一帧首字节）
                m_offset = m_buffer.size() - (size > 0 && data[size - 1] == kFrameMagicHigh ? 1 : 0);
                return FrameStatus::NeedMoreData;
            }
            m_offset += pos;
            m_resync = false;
            continue;  // 命中 Magic 起点，进入常规解析
        }
        if (size == 0) {
            return FrameStatus::NeedMoreData;
        }
        // 步骤 1：Magic 字节级扫描——首字节非 Magic 高字节即计一次魔数错并前移（每坏字节计一次）
        if (data[0] != kFrameMagicHigh) {
            ++m_offset;
            return FrameStatus::MagicError;
        }
        // Magic 高字节是缓冲内唯一字节：等低字节（半包，保留该字节不计数）
        if (size < 2) {
            return FrameStatus::NeedMoreData;
        }
        // 步骤 2：高字节后非 Magic 低字节：计一次魔数错，从第二个字节重新扫描
        if (data[1] != kFrameMagicLow) {
            ++m_offset;
            return FrameStatus::MagicError;
        }
        // 步骤 3：Magic 命中，交解码器做 Len/完整性/CRC 校验与字段提取（对整窗调用，解码器按帧界消费）
        const FrameStatus st = decodeFrame(data, size, out, m_maxPacketSize);
        if (st == FrameStatus::Ok) {
            // 消费声明的帧长（头 + Len 载荷 + CRC），剩余字节是粘包中的下一帧
            m_offset += kFrameHeaderSize + out.header.payloadLen + kFrameCrcSize;
            return FrameStatus::Ok;
        }
        if (st == FrameStatus::NeedMoreData) {
            return FrameStatus::NeedMoreData;  // 帧未齐（半包），等下次 feed
        }
        // LengthOverrun/CrcError：当前 14B 头的对齐不可信（Len 虚高或 CRC 校验失败）。
        // 丢弃 1 字节并静默重同步——不按「声明帧长」整段跳过：那可能吞掉失败帧残留中的真实 Magic；
        // 逐字节重扫让 CRC 校验作最终过滤器，重同步期间不报错（一次失败计一次，残留字节不重复计数）
        ++m_offset;
        m_resync = true;
        return st;
    }
}

// 在窗口内扫描下一处 Magic 起点；找不到返回 size_t 最大值。
// 注意：末尾单字节 Magic 高字节也可能是 Magic 起点（下一帧首字节未到齐），由调用方决定保留。
size_t FrameAssembler::findMagic(const uint8_t* data, size_t size) {
    for (size_t i = 0; i + 1 < size; ++i) {
        if (data[i] == kFrameMagicHigh && data[i + 1] == kFrameMagicLow) {
            return i;
        }
    }
    return std::numeric_limits<size_t>::max();
}

// 复位：清空缓冲与重同步标记（会话断开时调用，半包残留不得串入下次连接）
void FrameAssembler::reset() {
    m_buffer.clear();
    m_offset = 0;
    m_resync = false;
}

}  // namespace nexalink
