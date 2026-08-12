# 10 — 帧协议与组帧器

**What to build:** 让引擎能可靠地把线上字节流解析成完整帧、并正确地编码出帧。交付：帧编解码（12 字节大端头：Magic 0xAA55 / Ver / Flags / MsgId / Seq / Len，CRC32 附包尾覆盖头+载荷）；TCP 组帧器——处理半包/粘包拼接、识别三类解析失败（魔数错误/CRC 不匹配/长度超限）并分类上报、最大包长限制；UDP 侧单 datagram 即一帧的解析路径。本片完成后：任意字节流输入经组帧器输出「完整帧 / 待拼接 / 失败分类」三种结果，全部由单元测试覆盖。

**Blocked by:** 09 — 工程脚手架与构建基线

**Status:** done

- [x] 帧编码：合法帧输出与规格一致（字段顺序/字节序/CRC 计算），单元测试通过
- [x] 帧解码：合法帧正确解析全部字段
- [x] 组帧器：半包/粘包（一读多帧、一帧多读）正确重组，单元测试通过
- [x] 三类失败（魔数/CRC/长度超限）被正确分类上报，不产生部分帧
- [x] 最大包长限制：超过配置上限的帧被拒绝并按长度超限处理
- [x] 空载荷与单字节载荷等边界用例通过
- [x] 解码器对异常输入（截断头、全零、随机字节）不崩溃、不产生错误输出

## Comments

- 2026-08-12：已实施（/implement）。验收 7 项全部通过：ninja Debug/Release 双配置构建（/W4 零警告）+ ctest 全绿（ScaffoldTest 3 + FrameProtocolTest 42 用例）。交付：`src/engine/protocol/FrameCodec.{h,cpp}`（帧常量/编码/解码/CRC32/UDP datagram 解析）、`FrameAssembler.{h,cpp}`（TCP 组帧器）、`tests/unit/FrameProtocolTest.{h,cpp}`；测试入口重构为 `tests/unit/TestMain.cpp` 聚合（QTEST_MAIN 每进程仅限一个，ScaffoldTest 同步拆 .h/.cpp）。已过 /code-review（标准轴无硬性违规；规格轴 7 项验收全部覆盖）。
- **Spec 冲突裁定（14B 帧头）**：spec/map/CONTEXT.md 行文「12B 头」与字段尺寸之和（Magic 2+Ver 1+Flags 1+MsgId 2+Seq 4+Len 4=14B）矛盾；且 Len 4B（8MB 最大包长）、Seq 4B（「4 字节回绕」）均被 spec 自身约束钉死，不存在可行 12B 布局。按 ticket「最小必要调整并说明」裁定：实现按字段尺寸布线 14B（Len 字段偏移 10、最小帧 18B），并已同步修订 spec.md「帧头 12B」→「14B」与 CONTEXT.md 帧定义（map.md 保留历史记录）。后续切片（会话层/tx_cli）一律以 `kFrameHeaderSize` 常量为准。
- **CRC32 变体裁定（spec 未指定）**：实现取 IEEE 802.3 CRC-32（zlib 兼容：反射多项式 0xEDB88320、初值/终值 0xFFFFFFFF、大端附尾），标准向量 crc32("123456789")==0xCBF43926 已入测试。变体已固化进 spec.md 帧格式行，tx_cli/外部客户端互操作以此为准。
- **UDP 失败分类语义**：spec 仅三类失败。UDP datagram 截断（装不下声明的帧）或多余字节（长度与 datagram 不符）均归入 LengthOverrun——「单 datagram=一帧」下长度不匹配即长度超限；已在 FrameCodec 注释与测试中固化。
- **组帧器重同步策略**：魔数错逐字节计一次（防坏客户端）；LengthOverrun/CrcError 丢弃 1 字节后静默重同步（一次失败计一次、残留字节不重复计数），逐字节重扫保证失败帧残留中的伪 Magic 不吞掉后续真实帧。计数粒度与 spec「连续 N 次失败→断开」的接线（会话层 ticket 11/12）注意：损坏帧残留字节不再计数。
- 挂账：Ver 不符/错误码等版本策略在会话层（ticket 11/12）；`maxPacketSize` 的 server.json 配置注入随配置切片（ticket 15）。
