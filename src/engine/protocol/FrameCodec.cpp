/**
 * @file FrameCodec.cpp
 * @brief 帧编解码器实现：CRC32、帧编码、帧解码与 UDP datagram 解析。
 *
 * @project NexaLink Server
 */

#include "FrameCodec.h"

#include <array>
#include <cstring>  // memcpy

namespace nexalink {

// CRC32 实现（IEEE 802.3 / zlib 兼容）。实现要点：
// - 反射多项式 0xEDB88320（标准 CRC-32，PNG/zlib/以太网 FCS 同款），初值/终值 0xFFFFFFFF
// - 256 项查找表一次初始化：C++11 起局部静态初始化线程安全（多 poller 线程并发解析安全）
uint32_t crc32(const uint8_t* data, size_t size) {
    static const std::array<uint32_t, 256> kTable = [] {
        std::array<uint32_t, 256> table{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
            }
            table[i] = crc;
        }
        return table;
    }();

    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < size; ++i) {
        crc = kTable[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

// 编码一帧：帧头字段按大端顺序写入，CRC 覆盖帧头 + 载荷，按大端附包尾
std::vector<uint8_t> encodeFrame(const FrameHeader& header, const uint8_t* payload, size_t payloadLen) {
    std::vector<uint8_t> out(kFrameHeaderSize + payloadLen + kFrameCrcSize);
    uint8_t* p = out.data();
    writeBigEndianU16(p, kFrameMagic);
    p[2] = header.ver;
    p[3] = header.flags;
    writeBigEndianU16(p + 4, header.msgId);
    writeBigEndianU32(p + 6, header.seq);
    writeBigEndianU32(p + 10, static_cast<uint32_t>(payloadLen));
    if (payloadLen > 0) {
        std::memcpy(p + kFrameHeaderSize, payload, payloadLen);
    }
    // 步骤 2：CRC32 覆盖帧头 + 载荷，大端附尾（spec：CRC32 附包尾）
    writeBigEndianU32(p + kFrameHeaderSize + payloadLen, crc32(p, kFrameHeaderSize + payloadLen));
    return out;
}

// 便捷重载：载荷为字节串。注意空串的 data() 可能为 nullptr（C++17 允许），按空载荷编码即可
std::vector<uint8_t> encodeFrame(const FrameHeader& header, std::string_view payload) {
    if (payload.empty()) {
        return encodeFrame(header, nullptr, 0);
    }
    return encodeFrame(header, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
}

// 解码一帧：按 帧头 → Len 上限 → 数据完整 → CRC 的顺序校验，全部通过才产出帧（失败不产生部分帧）
FrameStatus decodeFrame(const uint8_t* data, size_t size, Frame& out, uint32_t maxPacketSize) {
    // 步骤 1：不足 2B 无法判断 Magic；空输入/单字节输入短路返回，不触碰 data（data 可为空指针）
    if (size < 2) {
        return FrameStatus::NeedMoreData;
    }
    // 步骤 2：Magic 校验——帧起始标记错误按魔数失败分类（spec：魔数错误）
    if (readBigEndianU16(data) != kFrameMagic) {
        return FrameStatus::MagicError;
    }
    // 步骤 3：帧头未齐（2–13B），等待更多数据
    if (size < kFrameHeaderSize) {
        return FrameStatus::NeedMoreData;
    }
    // 步骤 4：Len 上限校验——超过最大包长的帧直接拒绝（spec：长度超限，帧被拒绝）
    const uint32_t len = readBigEndianU32(data + 10);
    if (len > maxPacketSize) {
        return FrameStatus::LengthOverrun;
    }
    // 步骤 5：帧数据未齐（头 + 载荷 + CRC 不足），等待更多数据（TCP 半包路径）
    const size_t total = static_cast<size_t>(len) + kFrameHeaderSize + kFrameCrcSize;
    if (size < total) {
        return FrameStatus::NeedMoreData;
    }
    // 步骤 6：CRC32 校验——覆盖帧头 + 载荷，与包尾 4B 大端比对（spec：CRC 不匹配）
    const uint32_t crc = readBigEndianU32(data + kFrameHeaderSize + len);
    if (crc32(data, kFrameHeaderSize + len) != crc) {
        return FrameStatus::CrcError;
    }
    // 步骤 7：全部校验通过，提取字段并拷贝载荷；尾部多余字节忽略（消费边界由调用方决定）
    out.header.ver = data[2];
    out.header.flags = data[3];
    out.header.msgId = readBigEndianU16(data + 4);
    out.header.seq = readBigEndianU32(data + 6);
    out.header.payloadLen = len;
    out.payload.assign(data + kFrameHeaderSize, data + kFrameHeaderSize + len);
    return FrameStatus::Ok;
}

// UDP 单 datagram 解析：与 TCP 同一解码器；datagram 须恰好装下声明的帧。
// 截断（NeedMoreData 在 UDP 无后续数据）与多余字节均按 LengthOverrun 分类（长度与 datagram 不符）。
// 长度不符在解码前预检——失败路径 out 不被触碰（与 decodeFrame「失败 out 不变」契约一致）。
FrameStatus decodeDatagram(const uint8_t* data, size_t size, Frame& out, uint32_t maxPacketSize) {
    // 长度预检：帧头可读且 Len 在限内时，datagram 大小必须恰为 帧头 + Len + CRC（单 datagram = 一帧）。
    // Len 超限的帧不在此预检（size_t 加法可能溢出），交给 decodeFrame 的长度超限分支判定。
    if (size >= kFrameHeaderSize && readBigEndianU16(data) == kFrameMagic) {
        const uint32_t len = readBigEndianU32(data + 10);
        if (len <= maxPacketSize &&
            size != kFrameHeaderSize + static_cast<size_t>(len) + kFrameCrcSize) {
            return FrameStatus::LengthOverrun;
        }
    }
    const FrameStatus st = decodeFrame(data, size, out, maxPacketSize);
    if (st == FrameStatus::NeedMoreData) {
        // 截断：datagram 装不下声明的帧（帧头未齐/载荷缺失），无更多数据可等，按长度超限处理
        return FrameStatus::LengthOverrun;
    }
    return st;
}

}  // namespace nexalink
