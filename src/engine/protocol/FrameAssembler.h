/**
 * @file FrameAssembler.h
 * @brief TCP 流组帧器：按定长帧头 + Len 字段重组半包/粘包为完整帧。
 *
 * 任意字节流输入，输出三种结果：完整帧 / 待拼接（NeedMoreData）/ 失败分类（魔数/CRC/长度超限）；
 * 解析失败不产生部分帧，失败后静默重同步扫描下一 Magic（spec：FrameAssembler 自建）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "FrameCodec.h"  // Frame / FrameStatus / kDefaultMaxPacketSize / kFrameHeaderSize

namespace nexalink {

// FrameAssembler 是 TCP 流组帧器：处理半包/粘包拼接与三类解析失败分类上报（spec：ZLToolKit 无组帧组件）。
// 线程安全：非线程安全——须在所属会话的 poller 线程回调内串行调用（onRecv 一次回调内按帧循环提取）。
// 数据纪律：feed 必须拷贝——ZLToolKit onRecv 的 Buffer 数据区复用，不可缓存指针（spec：组帧必须拷贝数据）。
class FrameAssembler {
public:
    // 构造组帧器。maxPacketSize: Len 字段上限（spec：最大包长可配，默认 8MB），超过即按长度超限拒绝。
    explicit FrameAssembler(uint32_t maxPacketSize = kDefaultMaxPacketSize);

    // 追加一段线上字节（内部拷贝；onRecv 得到的 Buffer 直接喂入）。
    // data/size: 本次读到的字节；size == 0 时 data 可为空，等价于空追加。
    void feed(const uint8_t* data, size_t size);

    // 提取一帧（每次调用产出一个结果，调用方循环直到 NeedMoreData）。
    // 返回 Ok → out 为完整帧（载荷为独立拷贝）；NeedMoreData → 待拼接，等待下次 feed 后再调；
    // MagicError → 丢弃 1 字节（每坏字节计一次）；LengthOverrun/CrcError → 丢弃 1 字节并静默重同步（各计一次）。
    // 调用方惯例（会话层 onRecv 内）：
    //   Frame frame; FrameStatus st;
    //   while ((st = assembler.extract(frame)) != FrameStatus::NeedMoreData) {
    //       if (st == FrameStatus::Ok) { ...处理完整帧... }
    //       else { ...按分类计数 + WARN（spec：丢弃 + 计数）... }
    //   }
    // 线程安全：与 feed 同一线程。
    FrameStatus extract(Frame& out);

    // 复位组帧器：丢弃待拼接缓冲与重同步状态（会话断开时调用，半包残留不得串入下次连接）。
    void reset();

private:
    // 在窗口内扫描下一处 Magic 起点（2B 对齐检查）；未找到返回 size_t 最大值。
    // 末尾单字节 0xAA 可能是下一帧 Magic 的首字节，调用方须保留它再等数据。
    static size_t findMagic(const uint8_t* data, size_t size);

    std::vector<uint8_t> m_buffer;  // 累积字节缓冲（待拼接的头/载荷/CRC），消费经 m_offset 前移，feed 时摊销压缩
    size_t m_offset = 0;            // 已消费前缀长度（提取成功/失败丢弃后前移）
    uint32_t m_maxPacketSize;       // Len 字段上限（构造注入，默认 8MB；spec：最大包长可配）
    bool m_resync = false;          // 静默重同步标记：LengthOverrun/CrcError 后置位，扫描到下一 Magic 前不报错
};

}  // namespace nexalink
