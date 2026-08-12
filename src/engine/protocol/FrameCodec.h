/**
 * @file FrameCodec.h
 * @brief 帧编解码器：帧头字段的编码/解码、CRC32 校验与 UDP 单 datagram 解析路径。
 *
 * 职责边界：本模块只做帧的结构校验（Magic/Len/CRC）与字段编解码，不承载协议语义——
 * Ver 不符、MsgId 保留值、错误码等版本/消息层策略由会话层（ticket 11/12）处理。
 *
 * @project NexaLink Server
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace nexalink {

// ---- 帧格式常量（spec「帧格式」；术语见根 CONTEXT.md）----

// 帧头 Magic（2B 大端）：帧起始标记，组帧器以此做流对齐与失败后重同步
inline constexpr uint16_t kFrameMagic = 0xAA55;
// Magic 高/低字节（0xAA / 0x55）：组帧器字节级扫描用，与 kFrameMagic 单一来源避免漂移
inline constexpr uint8_t kFrameMagicHigh = static_cast<uint8_t>(kFrameMagic >> 8);
inline constexpr uint8_t kFrameMagicLow = static_cast<uint8_t>(kFrameMagic);

// 帧头定长尺寸。spec 字段尺寸：Magic(2B)+Ver(1B)+Flags(1B)+MsgId(2B)+Seq(4B)+Len(4B)=14B；
// spec/map/CONTEXT.md 行文「12B 头」系笔误——与 Len 4B、Seq 4B（「4 字节回绕」）及
// 8MB 最大包长矛盾，任何 12B 布局都无法同时满足上述钉死的字段尺寸。
// 本实现按字段尺寸布线（14B），调整说明见 ticket 10 备注。
inline constexpr size_t kFrameHeaderSize = 14;

// CRC32 尾部长度（4B 大端），覆盖帧头 + 载荷
inline constexpr size_t kFrameCrcSize = 4;

// 最小帧总长：帧头 14 + 空载荷 + CRC 4 = 18B（Len=0 的合法帧）
inline constexpr size_t kMinFrameSize = kFrameHeaderSize + kFrameCrcSize;

// 最大包长默认值（Len 字段上限，可配；spec：最大包长可配，默认 8MB）
inline constexpr uint32_t kDefaultMaxPacketSize = 8 * 1024 * 1024;

// 帧协议版本（帧头结构版本），spec 定案当前 v1；
// 版本不符的策略（注册应答错误码 1 / 业务帧丢弃计数）在会话层，编解码器不拦截
inline constexpr uint8_t kFrameProtocolVersion = 1;

// 帧头字段（大端序列化；解码结果 / 编码输入）
struct FrameHeader {
    uint8_t ver = 0;         // 帧协议版本
    uint8_t flags = 0;       // 标志位：bit0 预留 QoS 位，接收方忽略未知位（spec：Flags 语义）
    uint16_t msgId = 0;      // 消息 ID：三段分区（控制 0x0001–0x0FFF / 业务 0x1000–0xEFFF / 用户 0xF000–0xFFFF）
    uint32_t seq = 0;        // 序号：仅追踪用途（展示/日志/错误定位），不做重放去重（spec：Seq 语义）
    uint32_t payloadLen = 0; // 载荷长度（Len 字段，大端 4B）；解码器填充，编码时以参数为准
};

// 解码后的完整帧：帧头 + 载荷（CRC 已校验并剥离；payload 为独立拷贝，生命周期独立于源缓冲）
struct Frame {
    FrameHeader header;             // 帧头字段
    std::vector<uint8_t> payload;   // 载荷字节，长度 == header.payloadLen
};

// 帧解析结果（spec：输出「完整帧 / 待拼接 / 失败分类」三种结果，失败不产生部分帧）
enum class FrameStatus {
    Ok,            // 成功产出完整帧（out 已填充）
    NeedMoreData,  // 数据不足一帧：TCP 待拼接（等下次 feed）；UDP 视为截断（装不下声明的帧）
    MagicError,    // 帧头 Magic 校验失败（≠ 0xAA55）
    CrcError,      // 尾部 CRC32 与帧头+载荷不符
    LengthOverrun, // Len 超限：超过最大包长，或 UDP datagram 装不下声明的帧（长度与 datagram 不符）
};

// 协议字节序工具：大端读写，无对齐要求（帧头与 CRC 字段全部大端）。
// 供协议层内部与 tx_cli 等工具使用。
// 大端读 u16（两字节移位拼装，不依赖主机字节序）
inline uint16_t readBigEndianU16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
// 大端读 u32（四字节移位拼装；先转 uint32_t 再移位，避免 int 提升溢出）
inline uint32_t readBigEndianU32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
// 大端写 u16（高字节在前）
inline void writeBigEndianU16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}
// 大端写 u32（最高字节在前）
inline void writeBigEndianU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

// 大端读 u64（8B 时间戳字段用：心跳/心跳应答/注册应答载荷，spec：时间戳 8B；先转 uint64_t 再移位避免溢出）
inline uint64_t readBigEndianU64(const uint8_t* p) {
    return (static_cast<uint64_t>(p[0]) << 56) | (static_cast<uint64_t>(p[1]) << 48) |
           (static_cast<uint64_t>(p[2]) << 40) | (static_cast<uint64_t>(p[3]) << 32) |
           (static_cast<uint64_t>(p[4]) << 24) | (static_cast<uint64_t>(p[5]) << 16) |
           (static_cast<uint64_t>(p[6]) << 8) | static_cast<uint64_t>(p[7]);
}
// 大端写 u64（最高字节在前）
inline void writeBigEndianU64(uint8_t* p, uint64_t v) {
    p[0] = static_cast<uint8_t>(v >> 56);
    p[1] = static_cast<uint8_t>(v >> 48);
    p[2] = static_cast<uint8_t>(v >> 40);
    p[3] = static_cast<uint8_t>(v >> 32);
    p[4] = static_cast<uint8_t>(v >> 24);
    p[5] = static_cast<uint8_t>(v >> 16);
    p[6] = static_cast<uint8_t>(v >> 8);
    p[7] = static_cast<uint8_t>(v);
}

// CRC32（IEEE 802.3 / zlib 兼容：反射多项式 0xEDB88320，初值与终值 0xFFFFFFFF）。
// 校验标准向量：crc32("123456789") == 0xCBF43926。
// 线程安全：查找表为线程安全的一次性初始化，可多 poller 线程并发调用。
uint32_t crc32(const uint8_t* data, size_t size);

// 编码一帧：帧头 + 载荷 → 完整线上帧（帧头 + 载荷 + CRC 尾部，全部大端）。
// header.payloadLen 不参与编码，载荷长度以参数为准；CRC 覆盖帧头 + 载荷（spec：CRC32 附包尾）。
// 编码侧不做长度校验（发送侧保证 ≤ 最大包长，解码侧 enforce）；payloadLen > 0 时 payload 须非空。
std::vector<uint8_t> encodeFrame(const FrameHeader& header, const uint8_t* payload, size_t payloadLen);

// 便捷重载：载荷为字节串（控制消息编码等场景；空串按空载荷编码）
std::vector<uint8_t> encodeFrame(const FrameHeader& header, std::string_view payload);

// 解码一帧：data/size 为一帧候选（帧头 + 载荷 + CRC）。
// 校验顺序：Magic → Len ≤ max → 数据完整 → CRC；返回 Ok 时 out 填充完整帧，其余状态 out 不变。
// 允许多给数据（尾部多余字节忽略，只消费声明的帧长 14+Len+4）——供组帧器对粘包整窗调用后按帧界切片。
// data 可传空指针，但仅限 size == 0（短输入先短路返回，不触碰 data）。
FrameStatus decodeFrame(const uint8_t* data, size_t size, Frame& out,
                        uint32_t maxPacketSize = kDefaultMaxPacketSize);

// UDP 单 datagram 即一帧的解析路径（与 TCP 同一校验器，spec：同一解析器）。
// datagram 必须恰好装下声明的帧：截断（装不下）或多余字节（长度与 datagram 不符）均按 LengthOverrun 分类。
FrameStatus decodeDatagram(const uint8_t* data, size_t size, Frame& out,
                           uint32_t maxPacketSize = kDefaultMaxPacketSize);

}  // namespace nexalink
