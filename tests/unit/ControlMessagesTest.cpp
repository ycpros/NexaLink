/**
 * @file ControlMessagesTest.cpp
 * @brief 控制消息编解码单元测试实现：5 条消息（0x0001–0x0005）载荷编解码与结构校验。
 *
 * 覆盖 ticket 11 验收点 1：字段与 spec 控制消息表一致、编解码正确；
 * 结构非法路径统一抛 ProtocolException（错误码 5，spec 异常纪律）。
 *
 * @project NexaLink Server
 */

#include "ControlMessagesTest.h"

#include <cstdint>
#include <vector>

#include "protocol/ControlMessages.h"  // 5 条控制消息结构与编解码
#include "protocol/FrameCodec.h"        // readBigEndianU64（布局断言用）
#include "protocol/ProtocolException.h"  // ProtocolException（结构非法抛出）

using namespace nexalink;

// ---- 文件级测试辅助（类外静态函数：避免在测试头暴露实现细节）----

// 断言调用抛 ProtocolException 且错误码为 5（消息格式错误，spec：解析器异常统一错误码 5）
template <typename Fn>
static void expectFormatError(Fn&& fn) {
    try {
        fn();
        QFAIL("应当抛出 ProtocolException");
    } catch (const ProtocolException& e) {
        QCOMPARE(static_cast<int>(e.errorCode()), 5);
    }
}

// ---- 注册请求（0x0001）----

// 编码→解码回环：ID/分组/类型逐字段一致
void ControlMessagesTest::regRequestRoundTrip() {
    const RegRequest in{"sim-node_01", "SIM", static_cast<uint8_t>(ClientType::SimNode)};
    const auto bytes = encodeRegRequest(in);
    const RegRequest out = decodeRegRequest(bytes.data(), bytes.size());
    QCOMPARE(out.clientId, in.clientId);
    QCOMPARE(out.groupName, in.groupName);
    QCOMPARE(out.clientType, in.clientType);
}

// 逐字节布局：len(1B) + id + len(1B) + group + type(1B)，与 spec 控制消息表一致
void ControlMessagesTest::regRequestLayoutMatchesSpec() {
    const RegRequest in{"ABC", "SIM", static_cast<uint8_t>(ClientType::Sensor)};
    const auto bytes = encodeRegRequest(in);
    // 步骤 1：ClientId 长度前缀 1B + 字节
    QCOMPARE(bytes[0], uint8_t(3));
    QCOMPARE(bytes[1], uint8_t('A'));
    QCOMPARE(bytes[2], uint8_t('B'));
    QCOMPARE(bytes[3], uint8_t('C'));
    // 步骤 2：分组名长度前缀 1B + 字节
    QCOMPARE(bytes[4], uint8_t(3));
    QCOMPARE(bytes[5], uint8_t('S'));
    QCOMPARE(bytes[6], uint8_t('I'));
    QCOMPARE(bytes[7], uint8_t('M'));
    // 步骤 3：客户端类型 1B（Sensor = 2）
    QCOMPARE(bytes[8], uint8_t(2));
}

// 空 ID/分组可正常编解码（结构层不拒绝——语义校验在状态机：空 ID → 错误码 2、空分组 → 错误码 3）
void ControlMessagesTest::regRequestEmptyFields() {
    const RegRequest in{"", "", static_cast<uint8_t>(ClientType::Generic)};
    const auto bytes = encodeRegRequest(in);
    QCOMPARE(bytes.size(), size_t(3));  // 两个 len=0 前缀 + 1B 类型
    const RegRequest out = decodeRegRequest(bytes.data(), bytes.size());
    QVERIFY(out.clientId.empty());
    QVERIFY(out.groupName.empty());
}

// 载荷截断：逐段截短，均应抛 ProtocolException（错误码 5）；构造 3 种截断样本逐字节验证
void ControlMessagesTest::regRequestTruncatedPayload() {
    const RegRequest in{"AB", "SIM", static_cast<uint8_t>(ClientType::Display)};
    const auto full = encodeRegRequest(in);
    // 截断发生在：ID 内 / ID 尾+group 前缀 / group 内 / 缺 type 字节，共 4 个样本
    const std::vector<size_t> cutPoints = {1, 2, 4, static_cast<size_t>(full.size() - 1)};
    for (size_t cut : cutPoints) {
        expectFormatError([&] { decodeRegRequest(full.data(), cut); });
    }
    // 空载荷同样按格式错误
    expectFormatError([&] { decodeRegRequest(nullptr, 0); });
}

// ---- 注册应答（0x0002）----

// 带描述与不带描述回环（空描述编码 = len 0 前缀，解码为空串）
void ControlMessagesTest::regResponseRoundTrip() {
    const RegResponse withDesc{ErrorCode::GroupNotFound, 1, 0x0102030405060708ULL, "分组不存在"};
    const auto bytes = encodeRegResponse(withDesc);
    const RegResponse out = decodeRegResponse(bytes.data(), bytes.size());
    QCOMPARE(static_cast<int>(out.errorCode), static_cast<int>(ErrorCode::GroupNotFound));
    QCOMPARE(out.serverVersion, uint8_t(1));
    QCOMPARE(out.serverTsMs, 0x0102030405060708ULL);
    QCOMPARE(out.description, "分组不存在");

    const RegResponse noDesc{ErrorCode::Ok, 1, 42, ""};
    const auto emptyBytes = encodeRegResponse(noDesc);
    const RegResponse emptyOut = decodeRegResponse(emptyBytes.data(), emptyBytes.size());
    QCOMPARE(static_cast<int>(emptyOut.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(emptyOut.description.empty());
}

// 固定段 10B 逐字节布局：结果码 1B + 版本 1B + 时间戳 8B 大端，随后 len 前缀 + 描述
void ControlMessagesTest::regResponseLayoutMatchesSpec() {
    const RegResponse in{ErrorCode::VersionMismatch, 1, 0x123456789ABCDEF0ULL, "OK"};
    const auto bytes = encodeRegResponse(in);
    // 步骤 1：结果码（VersionMismatch = 1）
    QCOMPARE(bytes[0], uint8_t(1));
    // 步骤 2：服务器帧协议版本
    QCOMPARE(bytes[1], uint8_t(1));
    // 步骤 3：时间戳 8B 大端（0x123456789ABCDEF0）
    QCOMPARE(readBigEndianU64(bytes.data() + 2), 0x123456789ABCDEF0ULL);
    // 步骤 4：描述长度前缀 + 字节
    QCOMPARE(bytes[10], uint8_t(2));
    QCOMPARE(bytes[11], uint8_t('O'));
    QCOMPARE(bytes[12], uint8_t('K'));
    QCOMPARE(bytes.size(), size_t(13));
}

// 载荷 <10B 或描述前缀越界：抛 ProtocolException（错误码 5）
void ControlMessagesTest::regResponseTruncatedPayload() {
    const RegResponse in{ErrorCode::Ok, 1, 1, "desc"};
    const auto full = encodeRegResponse(in);
    // 固定段不足（0–9B 逐字节验证）
    for (size_t n = 0; n < 10; ++n) {
        expectFormatError([&] { decodeRegResponse(full.data(), n); });
    }
    // 描述前缀越界：固定段 10B + 声明 5B 但实际只有 1B
    std::vector<uint8_t> badDesc = std::vector<uint8_t>(full.begin(), full.begin() + 10);
    badDesc.push_back(5);  // 声明 5B 描述
    expectFormatError([&] { decodeRegResponse(badDesc.data(), badDesc.size()); });
}

// 描述超 64B：编码侧防御性截断至 64B（spec：可选错误描述 ≤64B）
void ControlMessagesTest::regResponseDescTruncatedTo64() {
    const RegResponse in{ErrorCode::Internal, 1, 0, std::string(70, 'x')};
    const auto bytes = encodeRegResponse(in);
    const RegResponse out = decodeRegResponse(bytes.data(), bytes.size());
    QCOMPARE(out.description.size(), size_t(64));
    QVERIFY(out.description == std::string(64, 'x'));
}

// ---- 心跳（0x0003）/ 心跳应答（0x0004）----

// 心跳 8B 时间戳回环
void ControlMessagesTest::heartbeatRoundTrip() {
    const Heartbeat in{0xFEDCBA9876543210ULL};
    const auto bytes = encodeHeartbeat(in);
    QCOMPARE(bytes.size(), size_t(8));
    const Heartbeat out = decodeHeartbeat(bytes.data(), bytes.size());
    QCOMPARE(out.clientTsMs, 0xFEDCBA9876543210ULL);
}

// 心跳载荷 <8B：抛 ProtocolException（错误码 5）
void ControlMessagesTest::heartbeatTruncatedPayload() {
    const Heartbeat in{0x1122334455667788ULL};
    const auto full = encodeHeartbeat(in);
    for (size_t n = 0; n < 8; ++n) {
        expectFormatError([&] { decodeHeartbeat(full.data(), n); });
    }
}

// 心跳应答 16B 回环 + 逐字节布局（回显时间戳 + 服务器时间戳，均 8B 大端）
void ControlMessagesTest::heartbeatAckRoundTrip() {
    const HeartbeatAck in{0x0102030405060708ULL, 0x1020304050607080ULL};
    const auto bytes = encodeHeartbeatAck(in);
    QCOMPARE(bytes.size(), size_t(16));
    // 逐字节布局：前 8B 回显、后 8B 服务器时间戳
    QCOMPARE(readBigEndianU64(bytes.data()), 0x0102030405060708ULL);
    QCOMPARE(readBigEndianU64(bytes.data() + 8), 0x1020304050607080ULL);
    const HeartbeatAck out = decodeHeartbeatAck(bytes.data(), bytes.size());
    QCOMPARE(out.clientTsMs, in.clientTsMs);
    QCOMPARE(out.serverTsMs, in.serverTsMs);
}

// ---- 错误报告（0x0005）----

// 带/不带描述回环
void ControlMessagesTest::errorReportRoundTrip() {
    const ErrorReport withDesc{ErrorCode::NotRegistered, "未注册拒绝"};
    const auto bytes = encodeErrorReport(withDesc);
    const ErrorReport out = decodeErrorReport(bytes.data(), bytes.size());
    QCOMPARE(static_cast<int>(out.errorCode), static_cast<int>(ErrorCode::NotRegistered));
    QCOMPARE(out.description, "未注册拒绝");

    const ErrorReport noDesc{ErrorCode::Ok, ""};
    const auto emptyBytes = encodeErrorReport(noDesc);
    const ErrorReport emptyOut = decodeErrorReport(emptyBytes.data(), emptyBytes.size());
    QCOMPARE(static_cast<int>(emptyOut.errorCode), static_cast<int>(ErrorCode::Ok));
    QVERIFY(emptyOut.description.empty());
}

// 空载荷或缺错误码、描述前缀越界：抛 ProtocolException（错误码 5）
void ControlMessagesTest::errorReportTruncatedPayload() {
    // 空载荷：缺错误码
    expectFormatError([&] { decodeErrorReport(nullptr, 0); });
    // 描述前缀越界：错误码 1B + 声明 3B 但实际 0B
    const uint8_t badDesc[] = {6, 3};
    expectFormatError([&] { decodeErrorReport(badDesc, sizeof(badDesc)); });
}

// ---- 编码侧防御 ----

// 超过 255B 的字符串：1B 长度前缀装不下 → ProtocolException（错误码 5）
void ControlMessagesTest::encodeOverlongStringThrows() {
    const RegRequest in{std::string(256, 'a'), "SIM", static_cast<uint8_t>(ClientType::Generic)};
    expectFormatError([&] { encodeRegRequest(in); });
}
