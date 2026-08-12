/**
 * @file ControlMessagesTest.h
 * @brief 控制消息编解码单元测试类：5 条消息（0x0001–0x0005）载荷编解码与结构校验。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 控制消息编解码测试：载荷布局与 spec 控制消息表逐字节一致、编解码回环、
// 结构非法（长度不足/前缀越界/超长字符串）抛 ProtocolException（错误码 5）。
// 入口在 TestMain.cpp 聚合注册。
class ControlMessagesTest : public QObject {
    Q_OBJECT

private slots:
    // ---- 注册请求（0x0001）----
    void regRequestRoundTrip();          // 编码→解码回环：全部字段一致
    void regRequestLayoutMatchesSpec();  // 逐字节布局与 spec 一致（len 前缀/字段顺序/类型）
    void regRequestEmptyFields();        // 空 ID/分组可编解码（语义拒绝在状态机，错误码 2/3）
    void regRequestTruncatedPayload();   // 载荷截断各位置 → ProtocolException 错误码 5

    // ---- 注册应答（0x0002）----
    void regResponseRoundTrip();         // 带描述/不带描述回环
    void regResponseLayoutMatchesSpec(); // 固定段 10B 逐字节布局
    void regResponseTruncatedPayload();  // <10B / 描述前缀越界 → 错误码 5
    void regResponseDescTruncatedTo64(); // 描述超 64B 编码侧截断

    // ---- 心跳（0x0003）/ 心跳应答（0x0004）----
    void heartbeatRoundTrip();           // 8B 时间戳回环
    void heartbeatTruncatedPayload();    // <8B → 错误码 5
    void heartbeatAckRoundTrip();        // 16B 回环 + 逐字节布局

    // ---- 错误报告（0x0005）----
    void errorReportRoundTrip();         // 带/不带描述回环
    void errorReportTruncatedPayload();  // 0B / 描述前缀越界 → 错误码 5

    // ---- 编码侧防御 ----
    void encodeOverlongStringThrows();   // 字符串 >255B（1B 前缀装不下）→ 错误码 5
};
