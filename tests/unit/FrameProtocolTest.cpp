/**
 * @file FrameProtocolTest.cpp
 * @brief 帧协议单元测试实现：帧编解码、CRC32、TCP 组帧器、UDP datagram 解析。
 *
 * 覆盖 ticket 10 全部验收点：编码与规格一致 / 解码全部字段 / 半包粘包重组 /
 * 三类失败分类不产生部分帧 / 最大包长限制 / 空载荷与单字节载荷 / 异常输入不崩溃不产错。
 * 入口在 TestMain.cpp 聚合注册（QTEST_MAIN 每进程仅限一个）。
 *
 * @project NexaLink Server
 */

#include "FrameProtocolTest.h"

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "protocol/FrameAssembler.h"  // FrameAssembler（含 FrameCodec.h）
#include "protocol/FrameCodec.h"      // 帧常量 / 编解码 / CRC32

using namespace nexalink;

// ---- 文件级测试辅助（类外静态函数：避免在测试头暴露实现细节）----

// 构造编码用帧头（默认合法示例值）
static FrameHeader makeHeader(uint16_t msgId = 0x1001, uint32_t seq = 1, uint32_t payloadLen = 0,
                              uint8_t ver = kFrameProtocolVersion, uint8_t flags = 0) {
    FrameHeader h;
    h.msgId = msgId;
    h.seq = seq;
    h.payloadLen = payloadLen;
    h.ver = ver;
    h.flags = flags;
    return h;
}

// 按固定模式生成载荷（长度 n 的递增字节，避开 0xAA/0x55 以免干扰重同步用例）
static std::vector<uint8_t> payloadPattern(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) {
        v[i] = static_cast<uint8_t>(0x10 + (i % 8));  // 0x10–0x17 循环
    }
    return v;
}

// 编码一帧（载荷为模式字节）
static std::vector<uint8_t> encodeSample(uint16_t msgId, uint32_t seq, size_t payloadLen,
                                         uint8_t ver = kFrameProtocolVersion) {
    const auto payload = payloadPattern(payloadLen);
    return encodeFrame(makeHeader(msgId, seq, static_cast<uint32_t>(payloadLen), ver),
                       payload.data(), payload.size());
}

// 构造 Len 字段虚高的帧：编码空帧后覆写 Len 字段。
// 注意 encodeFrame 的 Len 以参数（而非 header.payloadLen）为准，构造超限帧须直接覆写 wire 字节；
// 覆写后 CRC 随之失配，但长度超限判定先于 CRC 校验，不影响用例。
static std::vector<uint8_t> makeOverrunFrame(uint32_t bogusLen) {
    auto bytes = encodeFrame(makeHeader(0x1001, 1, 0), nullptr, 0);
    writeBigEndianU32(bytes.data() + 10, bogusLen);
    return bytes;
}

// vector → QByteArray（QCOMPARE 友好比对）
static QByteArray toQba(const std::vector<uint8_t>& v) {
    return QByteArray(reinterpret_cast<const char*>(v.data()), static_cast<int>(v.size()));
}

// 循环提取组帧器直到 NeedMoreData；返回全部状态，Ok 帧收集到 outFrames（可选）
static std::vector<FrameStatus> drain(FrameAssembler& assembler, std::vector<Frame>* outFrames = nullptr) {
    std::vector<FrameStatus> statuses;
    Frame frame;
    FrameStatus st;
    while ((st = assembler.extract(frame)) != FrameStatus::NeedMoreData) {
        statuses.push_back(st);
        if (outFrames != nullptr && st == FrameStatus::Ok) {
            outFrames->push_back(frame);
        }
    }
    return statuses;
}

// 状态序列断言：逐元素比对并输出数值诊断（QCOMPARE 不支持非可打印容器，手动遍历）
static void expectStatuses(const std::vector<FrameStatus>& actual,
                           std::initializer_list<FrameStatus> expected) {
    QCOMPARE(actual.size(), expected.size());
    size_t i = 0;
    for (FrameStatus want : expected) {
        QCOMPARE(static_cast<int>(actual[i]), static_cast<int>(want));
        ++i;
    }
}

// 断言帧与预期载荷一致（头字段 + 载荷字节）
static void expectFrame(const Frame& frame, uint16_t msgId, uint32_t seq,
                        const std::vector<uint8_t>& payload) {
    QCOMPARE(frame.header.msgId, msgId);
    QCOMPARE(frame.header.seq, seq);
    QCOMPARE(frame.header.payloadLen, static_cast<uint32_t>(payload.size()));
    QCOMPARE(toQba(frame.payload), toQba(payload));
}

// ---- CRC32 ----

// 标准校验向量：CRC-32/IEEE（zlib 兼容）对 "123456789" 的校验值固定为 0xCBF43926
void FrameProtocolTest::crc32KnownVector() {
    const char* data = "123456789";
    QCOMPARE(crc32(reinterpret_cast<const uint8_t*>(data), 9), 0xCBF43926U);
}

// 空输入：初值 0xFFFFFFFF 与终值异或相消，结果为 0
void FrameProtocolTest::crc32EmptyInput() {
    QCOMPARE(crc32(nullptr, 0), 0U);
}

// 翻转任一字节（含帧头与载荷位）CRC 必变——保证解码侧能检出任何单字节损坏
void FrameProtocolTest::crc32DiffersOnByteFlip() {
    const auto bytes = encodeSample(0x1001, 1, 8);
    QVERIFY(bytes.size() > 2);
    for (size_t i = 0; i < bytes.size() - kFrameCrcSize; ++i) {
        std::vector<uint8_t> flipped = bytes;
        flipped[i] ^= 0x01;  // 翻转覆盖范围内的任一字节
        QVERIFY2(crc32(flipped.data(), kFrameHeaderSize + 8) != crc32(bytes.data(), kFrameHeaderSize + 8),
                 "帧内任一字节翻转后 CRC 未变化");
    }
}

// ---- 帧编码 ----

// 编码输出与 spec 逐字节一致：字段顺序 Magic/Ver/Flags/MsgId/Seq/Len、全部大端、CRC 附包尾
void FrameProtocolTest::encodeMatchesSpecLayout() {
    const uint8_t payload[] = {0x01, 0x02, 0x03};
    const FrameHeader header = makeHeader(0x1001, 0x12345678U, 3, kFrameProtocolVersion, 0x01);
    const auto bytes = encodeFrame(header, payload, sizeof(payload));
    QCOMPARE(bytes.size(), kFrameHeaderSize + 3 + kFrameCrcSize);
    // 步骤 1：Magic 2B（0xAA55）
    QCOMPARE(bytes[0], uint8_t(0xAA));
    QCOMPARE(bytes[1], uint8_t(0x55));
    // 步骤 2：Ver / Flags 各 1B
    QCOMPARE(bytes[2], uint8_t(kFrameProtocolVersion));
    QCOMPARE(bytes[3], uint8_t(0x01));
    // 步骤 3：MsgId 2B 大端（0x1001）
    QCOMPARE(bytes[4], uint8_t(0x10));
    QCOMPARE(bytes[5], uint8_t(0x01));
    // 步骤 4：Seq 4B 大端（0x12345678）
    QCOMPARE(bytes[6], uint8_t(0x12));
    QCOMPARE(bytes[7], uint8_t(0x34));
    QCOMPARE(bytes[8], uint8_t(0x56));
    QCOMPARE(bytes[9], uint8_t(0x78));
    // 步骤 5：Len 4B 大端（3）
    QCOMPARE(bytes[10], uint8_t(0x00));
    QCOMPARE(bytes[11], uint8_t(0x00));
    QCOMPARE(bytes[12], uint8_t(0x00));
    QCOMPARE(bytes[13], uint8_t(0x03));
    // 步骤 6：载荷原样
    QCOMPARE(bytes[14], uint8_t(0x01));
    QCOMPARE(bytes[15], uint8_t(0x02));
    QCOMPARE(bytes[16], uint8_t(0x03));
    // 步骤 7：CRC32 覆盖帧头 + 载荷，大端附包尾
    const uint32_t crc = readBigEndianU32(bytes.data() + kFrameHeaderSize + 3);
    QCOMPARE(crc, crc32(bytes.data(), kFrameHeaderSize + 3));
}

// 空载荷编码：最小帧，Len 字段为 0
void FrameProtocolTest::encodeEmptyPayload() {
    const auto bytes = encodeFrame(makeHeader(0x1001, 1, 0), nullptr, 0);
    QCOMPARE(bytes.size(), kMinFrameSize);
    QCOMPARE(readBigEndianU32(bytes.data() + 10), 0U);
    QCOMPARE(readBigEndianU32(bytes.data() + kFrameHeaderSize), crc32(bytes.data(), kFrameHeaderSize));
}

// 大载荷（跨多字节边界）编码：Len 字段与 CRC 覆盖长度正确
void FrameProtocolTest::encodePayloadLengthBoundary() {
    const auto payload = payloadPattern(1024);
    const auto bytes = encodeFrame(makeHeader(0x1001, 7, 1024), payload.data(), payload.size());
    QCOMPARE(bytes.size(), kFrameHeaderSize + 1024 + kFrameCrcSize);
    QCOMPARE(readBigEndianU32(bytes.data() + 10), 1024U);
    QCOMPARE(readBigEndianU32(bytes.data() + kFrameHeaderSize + 1024),
             crc32(bytes.data(), kFrameHeaderSize + 1024));
}

// ---- 帧解码 ----

// 编码→解码回环：全部字段与载荷一致
void FrameProtocolTest::decodeRoundTripFields() {
    const auto payload = payloadPattern(5);
    const auto bytes = encodeFrame(makeHeader(0x2201, 0xDEADBEEFU, 5, kFrameProtocolVersion, 0x80),
                                   payload.data(), payload.size());
    Frame frame;
    QCOMPARE(decodeFrame(bytes.data(), bytes.size(), frame), FrameStatus::Ok);
    QCOMPARE(frame.header.ver, uint8_t(kFrameProtocolVersion));
    QCOMPARE(frame.header.flags, uint8_t(0x80));
    QCOMPARE(frame.header.msgId, uint16_t(0x2201));
    QCOMPARE(frame.header.seq, 0xDEADBEEFU);
    QCOMPARE(frame.header.payloadLen, 5U);
    QCOMPARE(toQba(frame.payload), toQba(payload));
}

// 空载荷 / 单字节载荷帧解码
void FrameProtocolTest::decodeEmptyAndOneBytePayload() {
    // 空载荷
    const auto emptyBytes = encodeFrame(makeHeader(0x0003, 2, 0), nullptr, 0);
    Frame emptyFrame;
    QCOMPARE(decodeFrame(emptyBytes.data(), emptyBytes.size(), emptyFrame), FrameStatus::Ok);
    QVERIFY(emptyFrame.payload.empty());
    QCOMPARE(emptyFrame.header.payloadLen, 0U);
    // 单字节载荷
    const uint8_t oneByte = 0x7F;
    const auto oneBytes = encodeFrame(makeHeader(0x1001, 3, 1), &oneByte, 1);
    Frame oneFrame;
    QCOMPARE(decodeFrame(oneBytes.data(), oneBytes.size(), oneFrame), FrameStatus::Ok);
    QCOMPARE(oneFrame.header.payloadLen, 1U);
    QCOMPARE(oneFrame.payload.size(), size_t(1));
    QCOMPARE(oneFrame.payload[0], uint8_t(0x7F));
}

// 截断头（0–13B）：NeedMoreData，不崩溃、不产出帧
void FrameProtocolTest::decodeTruncatedHeader() {
    const auto bytes = encodeSample(0x1001, 1, 3);
    for (size_t n = 0; n < kFrameHeaderSize; ++n) {
        Frame frame;
        QCOMPARE(decodeFrame(bytes.data(), n, frame), FrameStatus::NeedMoreData);
    }
}

// 头完整但载荷/CRC 未齐：NeedMoreData，等更多数据
void FrameProtocolTest::decodeIncompleteFrame() {
    const auto bytes = encodeSample(0x1001, 1, 8);  // 总长 14+8+4=26B
    for (size_t n = kFrameHeaderSize; n < bytes.size(); ++n) {
        Frame frame;
        QCOMPARE(decodeFrame(bytes.data(), n, frame), FrameStatus::NeedMoreData);
    }
    // 数据齐整后恰好一帧
    Frame frame;
    QCOMPARE(decodeFrame(bytes.data(), bytes.size(), frame), FrameStatus::Ok);
    QCOMPARE(frame.header.payloadLen, 8U);
}

// Magic 错误分类：首字节或次字节破坏均按魔数失败
void FrameProtocolTest::decodeMagicMismatch() {
    const auto bytes = encodeSample(0x1001, 1, 3);
    // 首字节破坏
    std::vector<uint8_t> bad1 = bytes;
    bad1[0] ^= 0xFF;
    Frame frame;
    QCOMPARE(decodeFrame(bad1.data(), bad1.size(), frame), FrameStatus::MagicError);
    // 次字节破坏
    std::vector<uint8_t> bad2 = bytes;
    bad2[1] ^= 0xFF;
    QCOMPARE(decodeFrame(bad2.data(), bad2.size(), frame), FrameStatus::MagicError);
}

// CRC 不匹配分类：载荷位或帧头位翻转均检出
void FrameProtocolTest::decodeCrcMismatch() {
    const auto bytes = encodeSample(0x1001, 1, 8);
    Frame frame;
    // 载荷位翻转 → CrcError
    std::vector<uint8_t> badPayload = bytes;
    badPayload[kFrameHeaderSize + 2] ^= 0x01;
    QCOMPARE(decodeFrame(badPayload.data(), badPayload.size(), frame), FrameStatus::CrcError);
    // 帧头位（Ver）翻转 → CrcError（CRC 覆盖帧头）
    std::vector<uint8_t> badHeader = bytes;
    badHeader[2] ^= 0x01;
    QCOMPARE(decodeFrame(badHeader.data(), badHeader.size(), frame), FrameStatus::CrcError);
}

// Len 超过最大包长 → 长度超限分类（无需等待载荷数据，仅帧头即判定）
void FrameProtocolTest::decodeLengthOverrun() {
    const auto bytes = makeOverrunFrame(kDefaultMaxPacketSize + 1);
    Frame frame;
    // 仅凭帧头即可判长度超限（载荷并不存在）
    QCOMPARE(decodeFrame(bytes.data(), kFrameHeaderSize, frame, kDefaultMaxPacketSize),
             FrameStatus::LengthOverrun);
}

// 自定义最大包长边界：Len == max 通过，Len == max+1 拒绝
void FrameProtocolTest::decodeCustomMaxPacketSize() {
    constexpr uint32_t kMax = 16;
    // Len == max：完整帧可解码
    const auto okBytes = encodeSample(0x1001, 1, kMax);
    Frame frame;
    QCOMPARE(decodeFrame(okBytes.data(), okBytes.size(), frame, kMax), FrameStatus::Ok);
    // Len == max + 1：长度超限
    const auto overBytes = makeOverrunFrame(kMax + 1);
    QCOMPARE(decodeFrame(overBytes.data(), overBytes.size(), frame, kMax), FrameStatus::LengthOverrun);
    // 默认最大包长下 Len == max 依然合法
    QCOMPARE(decodeFrame(okBytes.data(), okBytes.size(), frame, kDefaultMaxPacketSize), FrameStatus::Ok);
}

// 全零输入：魔数错误分类，不崩溃
void FrameProtocolTest::decodeAllZeroInput() {
    std::vector<uint8_t> zeros(64, 0x00);
    Frame frame;
    QCOMPARE(decodeFrame(zeros.data(), zeros.size(), frame), FrameStatus::MagicError);
}

// 随机字节输入：固定种子确定性；不崩溃，且产出帧时回环校验成立（不产生垃圾帧）
void FrameProtocolTest::decodeRandomBytesNoCrash() {
    uint32_t state = 0x12345678U;  // 固定种子（LCG）：测试确定性
    auto nextByte = [&state]() {
        state = state * 1664525U + 1013904223U;
        return static_cast<uint8_t>(state >> 24);
    };
    for (size_t trial = 0; trial < 200; ++trial) {
        std::vector<uint8_t> random(nextByte() % 256);
        for (auto& b : random) {
            b = nextByte();
        }
        Frame frame;
        const FrameStatus st = decodeFrame(random.data(), random.size(), frame);
        // 结果必须是合法状态之一（不崩溃即达标）
        QVERIFY2(st == FrameStatus::Ok || st == FrameStatus::NeedMoreData ||
                     st == FrameStatus::MagicError || st == FrameStatus::CrcError ||
                     st == FrameStatus::LengthOverrun,
                 "解码随机输入返回了未知状态");
        if (st == FrameStatus::Ok) {
            // 偶然凑成合法帧：回环校验——重编码后应与输入前段一致
            const auto reencoded =
                encodeFrame(frame.header, frame.payload.data(), frame.payload.size());
            QCOMPARE(toQba(reencoded), toQba(random));
        }
    }
}

// 多给的尾部字节被忽略：只消费声明的帧长，后续字节属粘包下一帧
void FrameProtocolTest::decodeToleratesTrailingBytes() {
    const auto frameBytes = encodeSample(0x1001, 1, 3);
    std::vector<uint8_t> combined = frameBytes;
    combined.insert(combined.end(), {0xDE, 0xAD, 0xBE, 0xEF});
    Frame frame;
    QCOMPARE(decodeFrame(combined.data(), combined.size(), frame), FrameStatus::Ok);
    QCOMPARE(frame.header.payloadLen, 3U);
    QCOMPARE(toQba(frame.payload), toQba(payloadPattern(3)));
}

// Ver/Flags 原样透传：编解码器不拦截版本与预留位（版本策略在会话层）
void FrameProtocolTest::decodeVerFlagsPassthrough() {
    const auto payload = payloadPattern(2);
    const auto bytes = encodeFrame(makeHeader(0x1001, 9, 2, 7, 0xFE), payload.data(), payload.size());
    Frame frame;
    QCOMPARE(decodeFrame(bytes.data(), bytes.size(), frame), FrameStatus::Ok);
    QCOMPARE(frame.header.ver, uint8_t(7));
    QCOMPARE(frame.header.flags, uint8_t(0xFE));
}

// data=nullptr 且 size=0：短路返回，不触碰 data
void FrameProtocolTest::decodeNullDataWithZeroSize() {
    Frame frame;
    QCOMPARE(decodeFrame(nullptr, 0, frame), FrameStatus::NeedMoreData);
}

// 失败时 out 不被触碰：先填哨兵值，失败后必须原样保留（不产生部分帧）
void FrameProtocolTest::decodeFailureLeavesOutputUntouched() {
    // 哨兵帧：解码前手工填充
    Frame sentinel;
    sentinel.header.msgId = 0xEEEE;
    sentinel.header.seq = 0xEEEEEEEEU;
    sentinel.header.payloadLen = 2;
    sentinel.payload = {0xEE, 0xEE};

    // 三类失败输入 + 半包输入，逐一断言 out 未被改动
    const auto valid = encodeSample(0x1001, 1, 4);
    std::vector<uint8_t> badCrc = valid;
    badCrc[kFrameHeaderSize] ^= 0x01;  // 破坏载荷字节 → CRC 校验失败
    const std::vector<std::pair<std::vector<uint8_t>, FrameStatus>> cases = {
        {std::vector<uint8_t>(valid.begin(), valid.begin() + 5), FrameStatus::NeedMoreData},  // 半包
        {std::vector<uint8_t>({0x00, 0x00, 0x00, 0x00}), FrameStatus::MagicError},              // 魔数
        {std::vector<uint8_t>(valid.begin(), valid.end() - 3), FrameStatus::NeedMoreData},     // 帧未齐
        {badCrc, FrameStatus::CrcError},                                                       // CRC 破坏
    };
    for (const auto& [input, expected] : cases) {
        Frame out = sentinel;
        QCOMPARE(decodeFrame(input.data(), input.size(), out), expected);
        // out 必须仍是哨兵值（失败不触碰输出）
        QCOMPARE(out.header.msgId, uint16_t(0xEEEE));
        QCOMPARE(out.header.seq, 0xEEEEEEEEU);
        QCOMPARE(out.header.payloadLen, 2U);
        QCOMPARE(toQba(out.payload), toQba(sentinel.payload));
    }
}

// ---- UDP 单 datagram 解析 ----

// 合法帧单 datagram：与 TCP 同一解码器产出完整帧
void FrameProtocolTest::decodeDatagramValid() {
    const auto payload = payloadPattern(4);
    const auto bytes = encodeFrame(makeHeader(0x1001, 1, 4), payload.data(), payload.size());
    Frame frame;
    QCOMPARE(decodeDatagram(bytes.data(), bytes.size(), frame), FrameStatus::Ok);
    expectFrame(frame, 0x1001, 1, payload);
}

// datagram 装不下声明的帧（截断）：无后续数据可等，按长度超限分类
void FrameProtocolTest::decodeDatagramTruncated() {
    const auto bytes = encodeSample(0x1001, 1, 10);  // 总长 28B
    Frame frame;
    // 帧头完整但载荷被截断
    QCOMPARE(decodeDatagram(bytes.data(), kFrameHeaderSize + 5, frame), FrameStatus::LengthOverrun);
    // 帧头本身被截断（magic 合法但不足 14B）
    std::vector<uint8_t> shortHeader(bytes.begin(), bytes.begin() + 8);
    QCOMPARE(decodeDatagram(shortHeader.data(), shortHeader.size(), frame), FrameStatus::LengthOverrun);
}

// datagram 尾部多余字节：单 datagram = 一帧，按长度超限分类；失败时 out 不被触碰
void FrameProtocolTest::decodeDatagramTrailingBytes() {
    const auto bytes = encodeSample(0x1001, 1, 3);
    std::vector<uint8_t> withTrailing = bytes;
    withTrailing.push_back(0x00);
    // 哨兵 out：失败路径必须原样保留（长度预检在解码前完成，契约同 decodeFrame）
    Frame sentinel;
    sentinel.header.msgId = 0xEEEE;
    sentinel.header.payloadLen = 1;
    sentinel.payload = {0xEE};
    Frame out = sentinel;
    QCOMPARE(decodeDatagram(withTrailing.data(), withTrailing.size(), out), FrameStatus::LengthOverrun);
    QCOMPARE(out.header.msgId, uint16_t(0xEEEE));
    QCOMPARE(out.header.payloadLen, 1U);
    QCOMPARE(toQba(out.payload), toQba(sentinel.payload));
}

// UDP 三类失败分类：坏 Magic / 坏 CRC / 超长 Len
void FrameProtocolTest::decodeDatagramFailures() {
    const auto bytes = encodeSample(0x1001, 1, 4);
    Frame frame;
    // 坏 Magic
    std::vector<uint8_t> badMagic = bytes;
    badMagic[0] ^= 0xFF;
    QCOMPARE(decodeDatagram(badMagic.data(), badMagic.size(), frame), FrameStatus::MagicError);
    // 坏 CRC
    std::vector<uint8_t> badCrc = bytes;
    badCrc[kFrameHeaderSize] ^= 0x01;
    QCOMPARE(decodeDatagram(badCrc.data(), badCrc.size(), frame), FrameStatus::CrcError);
    // 超长 Len（声明载荷超过最大包长）
    const auto overBytes = makeOverrunFrame(kDefaultMaxPacketSize + 1);
    QCOMPARE(decodeDatagram(overBytes.data(), overBytes.size(), frame), FrameStatus::LengthOverrun);
}

// 0–8B 小 datagram：不崩溃，归入失败分类（长度与 datagram 不符 / 魔数错误）
void FrameProtocolTest::decodeDatagramTinyInput() {
    Frame frame;
    // 空 datagram / 单字节：无法判断 Magic，按长度超限（装不下声明帧）
    QCOMPARE(decodeDatagram(nullptr, 0, frame), FrameStatus::LengthOverrun);
    std::vector<uint8_t> one(1, 0x00);
    QCOMPARE(decodeDatagram(one.data(), 1, frame), FrameStatus::LengthOverrun);
    // 2B 以上且非 Magic：魔数错误
    std::vector<uint8_t> four(4, 0x00);
    QCOMPARE(decodeDatagram(four.data(), 4, frame), FrameStatus::MagicError);
    // 0xAA 前缀但不足 2B：按长度超限（截断）
    std::vector<uint8_t> aaOnly(1, 0xAA);
    QCOMPARE(decodeDatagram(aaOnly.data(), 1, frame), FrameStatus::LengthOverrun);
}

// ---- TCP 组帧器：半包/粘包 ----

// 一读一帧：完整帧单次 feed 即产出
void FrameProtocolTest::assembleSingleFrameOneFeed() {
    const auto bytes = encodeSample(0x1001, 1, 6);
    FrameAssembler assembler;
    assembler.feed(bytes.data(), bytes.size());
    Frame frame;
    QCOMPARE(assembler.extract(frame), FrameStatus::Ok);
    expectFrame(frame, 0x1001, 1, payloadPattern(6));
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
}

// 帧内每个切分点（1B 到整帧前）半包重组：覆盖帧头内/载荷内/CRC 内三种切分
void FrameProtocolTest::assembleSplitAtEveryOffset() {
    const auto bytes = encodeSample(0x1001, 42, 8);
    for (size_t split = 1; split < bytes.size(); ++split) {
        FrameAssembler assembler;
        // 第一段：应报待拼接（半包）
        assembler.feed(bytes.data(), split);
        Frame frame;
        QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
        // 第二段补齐：完整帧产出
        assembler.feed(bytes.data() + split, bytes.size() - split);
        QCOMPARE(assembler.extract(frame), FrameStatus::Ok);
        expectFrame(frame, 0x1001, 42, payloadPattern(8));
        QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
    }
}

// 一读多帧（粘包）：一次 feed 内依次提取两帧
void FrameProtocolTest::assembleTwoFramesOneFeed() {
    const auto f1 = encodeSample(0x1001, 1, 3);
    const auto f2 = encodeSample(0x1203, 2, 5);
    std::vector<uint8_t> combined = f1;
    combined.insert(combined.end(), f2.begin(), f2.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    expectStatuses(statuses, {FrameStatus::Ok, FrameStatus::Ok});
    QCOMPARE(frames.size(), size_t(2));
    expectFrame(frames[0], 0x1001, 1, payloadPattern(3));
    expectFrame(frames[1], 0x1203, 2, payloadPattern(5));
}

// 跨读切帧：帧界恰在两次 feed 之间
void FrameProtocolTest::assembleTwoFramesAcrossFeeds() {
    const auto f1 = encodeSample(0x1001, 1, 3);
    const auto f2 = encodeSample(0x1203, 2, 5);
    // 第一次 feed：完整 f1 + f2 的帧头前半
    std::vector<uint8_t> first = f1;
    first.insert(first.end(), f2.begin(), f2.begin() + 6);
    FrameAssembler assembler;
    assembler.feed(first.data(), first.size());

    Frame frame;
    QCOMPARE(assembler.extract(frame), FrameStatus::Ok);  // f1 完整
    expectFrame(frame, 0x1001, 1, payloadPattern(3));
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);  // f2 待拼接

    assembler.feed(f2.data() + 6, f2.size() - 6);
    QCOMPARE(assembler.extract(frame), FrameStatus::Ok);  // f2 补齐
    expectFrame(frame, 0x1203, 2, payloadPattern(5));
}

// 两个空载荷帧粘包：Len=0 帧同样按帧界切分
void FrameProtocolTest::assembleEmptyPayloadFrames() {
    const auto f1 = encodeSample(0x0003, 1, 0);
    const auto f2 = encodeSample(0x0003, 2, 0);
    std::vector<uint8_t> combined = f1;
    combined.insert(combined.end(), f2.begin(), f2.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    expectStatuses(statuses, {FrameStatus::Ok, FrameStatus::Ok});
    QCOMPARE(frames.size(), size_t(2));
    QVERIFY(frames[0].payload.empty());
    QVERIFY(frames[1].payload.empty());
    QCOMPARE(frames[0].header.seq, 1U);
    QCOMPARE(frames[1].header.seq, 2U);
}

// 两个单字节载荷帧粘包
void FrameProtocolTest::assembleOneBytePayloadFrames() {
    const auto f1 = encodeSample(0x1001, 1, 1);
    const auto f2 = encodeSample(0x1001, 2, 1);
    std::vector<uint8_t> combined = f1;
    combined.insert(combined.end(), f2.begin(), f2.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    expectStatuses(statuses, {FrameStatus::Ok, FrameStatus::Ok});
    QCOMPARE(frames[0].payload.size(), size_t(1));
    QCOMPARE(frames[1].payload.size(), size_t(1));
}

// 0xAA 单独到达跨读保留：半包不计数，等 0x55 补齐
void FrameProtocolTest::assemblePartialMagicAcrossFeeds() {
    const auto bytes = encodeSample(0x1001, 1, 4);
    FrameAssembler assembler;
    // 第一段只有 Magic 首字节 0xAA
    assembler.feed(bytes.data(), 1);
    Frame frame;
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
    // 补齐其余字节（含 0x55）
    assembler.feed(bytes.data() + 1, bytes.size() - 1);
    QCOMPARE(assembler.extract(frame), FrameStatus::Ok);
    expectFrame(frame, 0x1001, 1, payloadPattern(4));
}

// ---- TCP 组帧器：三类失败与重同步 ----

// 垃圾字节逐字节计魔数错，随后恢复正常帧（计数粒度 = 每坏字节一次）
void FrameProtocolTest::assembleGarbageThenRecover() {
    const std::vector<uint8_t> garbage = {0x00, 0x11, 0x22, 0x33};  // 避开 AA/55 组合
    const auto good = encodeSample(0x1001, 1, 4);
    std::vector<uint8_t> combined = garbage;
    combined.insert(combined.end(), good.begin(), good.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    expectStatuses(statuses, {FrameStatus::MagicError, FrameStatus::MagicError, FrameStatus::MagicError,
                              FrameStatus::MagicError, FrameStatus::Ok});
    QCOMPARE(frames.size(), size_t(1));
    expectFrame(frames[0], 0x1001, 1, payloadPattern(4));
}

// 全零流：每字节一次魔数错，不产出任何帧
void FrameProtocolTest::assembleAllZeroStream() {
    std::vector<uint8_t> zeros(32, 0x00);
    FrameAssembler assembler;
    assembler.feed(zeros.data(), zeros.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    QCOMPARE(statuses.size(), size_t(32));  // 32 字节 → 32 次魔数错
    QVERIFY(frames.empty());
    for (FrameStatus st : statuses) {
        QCOMPARE(st, FrameStatus::MagicError);
    }
}

// CRC 失败帧后恢复后续正常帧：失败帧被拒绝，静默重同步到下一 Magic 并恢复正确帧。
// 断言对失败帧 CRC 尾部内容不敏感（尾部偶含 AA55 会产生额外误判失败，但恢复结果不变）
void FrameProtocolTest::assembleBadCrcThenGoodFrame() {
    // 构造 CRC 损坏帧（载荷不含 AA/55，避免干扰重同步扫描）
    const auto bad = encodeSample(0x1001, 1, 4);
    std::vector<uint8_t> badFrame = bad;
    badFrame[kFrameHeaderSize + 2] ^= 0x01;  // 破坏载荷字节 → CRC 校验失败
    const auto good = encodeSample(0x1203, 2, 4);
    std::vector<uint8_t> combined = badFrame;
    combined.insert(combined.end(), good.begin(), good.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    QVERIFY2(statuses.front() == FrameStatus::CrcError, "首个状态应为 CRC 失败分类");
    QVERIFY2(statuses.back() == FrameStatus::Ok, "末状态应为恢复后的完整帧");
    QCOMPARE(frames.size(), size_t(1));
    expectFrame(frames[0], 0x1203, 2, payloadPattern(4));
    // 不产生部分帧：中间只允许失败分类，不得产出任何帧
    for (size_t i = 1; i + 1 < statuses.size(); ++i) {
        QVERIFY2(statuses[i] != FrameStatus::Ok, "重同步期间不得产出部分帧");
    }
}

// 长度超限头后恢复后续正常帧
void FrameProtocolTest::assembleLengthOverrunThenGoodFrame() {
    constexpr uint32_t kMax = 16;
    // 构造 Len 超过 max 的帧头（覆写 wire 字节，见 makeOverrunFrame）
    const auto overBytes = makeOverrunFrame(kMax + 1);
    const auto good = encodeSample(0x1203, 2, 4);
    std::vector<uint8_t> combined(overBytes.begin(), overBytes.begin() + kFrameHeaderSize);
    combined.insert(combined.end(), good.begin(), good.end());

    FrameAssembler assembler(kMax);
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    expectStatuses(statuses, {FrameStatus::LengthOverrun, FrameStatus::Ok});
    QCOMPARE(frames.size(), size_t(1));
    expectFrame(frames[0], 0x1203, 2, payloadPattern(4));
}

// 组帧器最大包长边界：Len == max 通过，Len == max+1 拒绝
void FrameProtocolTest::assembleMaxPacketSizeBoundary() {
    constexpr uint32_t kMax = 64;
    // Len == max：完整帧可产出
    const auto atLimit = encodeSample(0x1001, 1, kMax);
    FrameAssembler okAssembler(kMax);
    okAssembler.feed(atLimit.data(), atLimit.size());
    Frame frame;
    QCOMPARE(okAssembler.extract(frame), FrameStatus::Ok);
    expectFrame(frame, 0x1001, 1, payloadPattern(kMax));
    // Len == max + 1：按长度超限拒绝
    const auto overBytes = makeOverrunFrame(kMax + 1);
    FrameAssembler overAssembler(kMax);
    overAssembler.feed(overBytes.data(), overBytes.size());
    QCOMPARE(overAssembler.extract(frame), FrameStatus::LengthOverrun);
}

// 失败帧载荷内含有伪 Magic（AA55）：重同步可能误判但绝不产出部分帧，最终恢复正确帧
void FrameProtocolTest::assembleNoPartialFromFailedData() {
    // 损坏帧载荷：前 2B 为 AA55（伪 Magic）+ 10 个 0xFF（伪帧头 Len 字段会超限）
    const std::vector<uint8_t> decoyPayload = {0xAA, 0x55, 0xFF, 0xFF, 0xFF, 0xFF,
                                               0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const FrameHeader badHeader = makeHeader(0x1001, 1, static_cast<uint32_t>(decoyPayload.size()));
    const auto badFrame = encodeFrame(badHeader, decoyPayload.data(), decoyPayload.size());
    std::vector<uint8_t> badFrameBroken = badFrame;
    badFrameBroken[kFrameHeaderSize + 3] ^= 0x01;  // 破坏载荷 → CRC 校验失败
    const auto good = encodeSample(0x1203, 2, 4);
    std::vector<uint8_t> combined = badFrameBroken;
    combined.insert(combined.end(), good.begin(), good.end());

    FrameAssembler assembler;
    assembler.feed(combined.data(), combined.size());
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    // 伪 Magic 会触发一次长度超限误判，但最终恢复正确帧
    QVERIFY2(statuses.front() == FrameStatus::CrcError, "首状态应为 CRC 失败分类");
    QVERIFY2(statuses.back() == FrameStatus::Ok, "末状态应为恢复后的完整帧");
    QCOMPARE(frames.size(), size_t(1));
    expectFrame(frames[0], 0x1203, 2, payloadPattern(4));
    // 不产生部分帧：整个过程中仅有 1 帧产出
    for (size_t i = 1; i + 1 < statuses.size(); ++i) {
        QVERIFY2(statuses[i] != FrameStatus::Ok, "失败帧残留字节不得产出任何部分帧");
    }
}

// 重同步扫描保留窗口末尾的 0xAA：该字节可能是下一帧 Magic 首字节，跨读后仍能恢复。
// 断言对失败帧 CRC 尾部内容不敏感（偶含 AA55 会产生额外误判失败，但恢复结果不变）
void FrameProtocolTest::assembleResyncKeepsTrailingMagic() {
    // 损坏帧（载荷不含 AA/55）+ 良好帧的 Magic 首字节 0xAA 同批到达
    const auto bad = encodeSample(0x1001, 1, 4);
    std::vector<uint8_t> badFrame = bad;
    badFrame[kFrameHeaderSize + 2] ^= 0x01;
    const auto good = encodeSample(0x1203, 2, 4);
    std::vector<uint8_t> firstFeed = badFrame;
    firstFeed.push_back(good[0]);  // 仅 Magic 首字节 0xAA 到达

    FrameAssembler assembler;
    assembler.feed(firstFeed.data(), firstFeed.size());
    Frame frame;
    QCOMPARE(assembler.extract(frame), FrameStatus::CrcError);  // 损坏帧先被拒绝
    // 重同步扫描：末尾 0xAA 保留等待补齐（不因扫描失败丢弃）
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
    // 补齐良好帧其余字节：最终恢复正确帧（中间可能经误判失败，只断言末态与帧内容）
    assembler.feed(good.data() + 1, good.size() - 1);
    std::vector<Frame> frames;
    const auto statuses = drain(assembler, &frames);
    QVERIFY2(!statuses.empty() && statuses.back() == FrameStatus::Ok, "补齐后应恢复完整帧");
    QCOMPARE(frames.size(), size_t(1));
    expectFrame(frames[0], 0x1203, 2, payloadPattern(4));
}

// reset 丢弃半包残留：断开重连后旧半包不串入新连接
void FrameProtocolTest::assembleResetDiscardsPartial() {
    const auto bytes = encodeSample(0x1001, 1, 8);
    FrameAssembler assembler;
    // 半包残留
    assembler.feed(bytes.data(), bytes.size() - 3);
    Frame frame;
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
    // 模拟断开：复位后旧半包全部作废
    assembler.reset();
    // 新连接喂入同一帧的前 3B：若旧半包未被丢弃会直接拼出完整帧，此处必须仍为待拼接
    assembler.feed(bytes.data(), 3);
    QCOMPARE(assembler.extract(frame), FrameStatus::NeedMoreData);
    // 补全后正常产出
    assembler.feed(bytes.data() + 3, bytes.size() - 3);
    QCOMPARE(assembler.extract(frame), FrameStatus::Ok);
    expectFrame(frame, 0x1001, 1, payloadPattern(8));
}
