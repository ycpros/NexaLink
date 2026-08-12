/**
 * @file FrameProtocolTest.h
 * @brief 帧协议单元测试类：帧编解码、CRC32、TCP 组帧器、UDP datagram 解析。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 帧协议测试：FrameCodec 与 FrameAssembler 的纯逻辑测试，不碰网络（spec：单元测试 seam）。
// 覆盖 ticket 10 全部验收点；入口在 TestMain.cpp 聚合注册。
class FrameProtocolTest : public QObject {
    Q_OBJECT

private slots:
    // ---- CRC32 ----
    void crc32KnownVector();        // 标准校验向量：crc32("123456789") == 0xCBF43926
    void crc32EmptyInput();         // 空输入 CRC == 0
    void crc32DiffersOnByteFlip();  // 任一字节翻转后 CRC 必变（覆盖头+载荷的校验强度）

    // ---- 帧编码 ----
    void encodeMatchesSpecLayout();        // 编码输出与 spec 逐字节一致（字段顺序/字节序/CRC 附尾）
    void encodeEmptyPayload();             // 空载荷编码：最小帧，Len=0
    void encodePayloadLengthBoundary();    // 大载荷编码后 Len 字段与 CRC 覆盖正确

    // ---- 帧解码 ----
    void decodeRoundTripFields();               // 编码→解码回环：全部字段与载荷一致
    void decodeEmptyAndOneBytePayload();        // 空载荷 / 单字节载荷帧解码
    void decodeTruncatedHeader();               // 截断头 → NeedMoreData，不崩溃
    void decodeIncompleteFrame();               // 头完整但载荷/CRC 未齐 → NeedMoreData
    void decodeMagicMismatch();                 // Magic 错误分类
    void decodeCrcMismatch();                   // 载荷/帧头翻转 → CRC 不匹配分类
    void decodeLengthOverrun();                 // Len 超过最大包长 → 长度超限分类
    void decodeCustomMaxPacketSize();           // 自定义最大包长边界（== max 通过 / > max 拒绝）
    void decodeAllZeroInput();                  // 全零输入 → 魔数错误，不崩溃
    void decodeRandomBytesNoCrash();            // 随机字节输入：不崩溃、不产生垃圾帧
    void decodeToleratesTrailingBytes();        // 多给的尾部字节被忽略，只消费声明的帧长
    void decodeVerFlagsPassthrough();           // Ver/Flags 原样透传（版本策略在会话层）
    void decodeNullDataWithZeroSize();          // data=nullptr 且 size=0 安全返回
    void decodeFailureLeavesOutputUntouched();  // 失败时 out 不被触碰（不产生部分帧）

    // ---- UDP 单 datagram 解析 ----
    void decodeDatagramValid();          // 合法帧单 datagram → Ok
    void decodeDatagramTruncated();      // datagram 装不下声明的帧 → 长度超限分类
    void decodeDatagramTrailingBytes();  // datagram 尾部多余字节 → 长度超限分类
    void decodeDatagramFailures();       // 坏 Magic / 坏 CRC / 超长 Len 分类
    void decodeDatagramTinyInput();      // 0–8B 小 datagram：不崩溃，归入失败分类

    // ---- TCP 组帧器：半包/粘包 ----
    void assembleSingleFrameOneFeed();    // 一读一帧
    void assembleSplitAtEveryOffset();    // 帧内每个切分点（含帧头/载荷/CRC 内）半包重组
    void assembleTwoFramesOneFeed();      // 一读多帧（粘包）
    void assembleTwoFramesAcrossFeeds();  // 跨读切帧（帧界恰在两次读之间）
    void assembleEmptyPayloadFrames();    // 两个空载荷帧粘包
    void assembleOneBytePayloadFrames();  // 两个单字节载荷帧粘包
    void assemblePartialMagicAcrossFeeds();  // 0xAA 单独到达跨读保留（半包不计数）

    // ---- TCP 组帧器：三类失败与重同步 ----
    void assembleGarbageThenRecover();       // 垃圾字节逐字节计魔数错，随后恢复正常帧
    void assembleAllZeroStream();            // 全零流：逐字节魔数错，无帧产出
    void assembleBadCrcThenGoodFrame();      // CRC 失败帧后恢复后续正常帧
    void assembleLengthOverrunThenGoodFrame();  // 长度超限头后恢复后续正常帧
    void assembleMaxPacketSizeBoundary();    // 组帧器最大包长边界（== max / > max）
    void assembleNoPartialFromFailedData();  // 失败帧载荷含伪 Magic：不产生部分帧，最终恢复正确帧
    void assembleResyncKeepsTrailingMagic(); // 重同步保留末尾 0xAA 跨读
    void assembleResetDiscardsPartial();     // reset 丢弃半包残留
};
