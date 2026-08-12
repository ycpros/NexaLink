# 21 — 消息监控页（实时 hex 流）

**What to build:** 消息监控页实时展示业务消息 hex 报文，可过滤/暂停/清空——深度诊断的实时层。交付：**引擎消息行事件扩展**——`direction`（RX/TX/SYS 三态，SYS 承载解析失败/CRC 错误事件行）、`timestampMs`、**截断报文 hex**（载荷前 64B + 省略标记，展示行性能有界）；解析失败/CRC 错误经会话层上报接线（原只有 Router 业务消息行）；**彩色标签终端组件**（RX/TX/SYS 三色标签 + 时间戳，QPlainTextEdit 富文本，总览页实时消息终端与消息监控页共用）；**监控页**——hex 流式终端（方向标签/时间戳/Msg 名/Seq/Len/截断 hex + 结果描述）、过滤（消息 ID/客户端 ID 子串 + 方向下拉）、暂停滚动、清空、「已丢弃 N 条」提示（限速 100 条/s 有损展示）。本片完成后：监控页实时流式 hex 展示可用（导出随 22）。

**Blocked by:** 20 — 导航骨架重构与既有页对齐

**Status:** ready-for-agent

- [x] 集成测试：消息行事件含 direction/timestampMs/截断 hex + 省略标记；解析失败产生 SYS 事件行
- [x] UIA：监控页实时 hex 流（方向标签/时间戳/Msg/Seq/Len/截断 hex）、过滤正确生效、暂停滚动与清空正确
- [x] 总览页实时消息终端升级为彩色标签（共用组件），「已丢弃 N 条」提示随快照更新
- [x] 既有用例（192）回归，消息行字段向后兼容

## Comments

- 2026-08-12：演进 grilling 定案（Q6 A 扩展消息行通道：direction 三态/时间戳/截断 64B hex，SYS 承载解析失败/CRC 错误行；Q10-4 彩色标签终端做，总览与监控页共用组件）。完整报文分层到报文记录缓冲（22），展示与记录分离。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 20 消息行扩展部分 + 原 ticket 22 数据通道部分合并；导出与报文记录移至 22）。
- 2026-08-12：已实施（/implement）。验收 4 项全部通过：ninja Debug/Release 双配置构建（本工程代码 /W4 零警告）+ ctest 双配置全绿（192 用例全量回归，StatsEngineApiIntegrationTest 新增 2 用例：消息行新字段 + SYS 事件行）+ Windows UI Automation 驱动真实 GUI 进程 38 项断言全过（详见「验收方式」）。
- **交付内容**：引擎侧——`MessageLineEvent` 扩展（`MessageDirection` 三态枚举 RX/TX/SYS + timestampMs + payloadLen + payloadHex 截断 hex（前 64B 大写 + "..."，`HexFormat.h` truncatePayloadHex 单一来源））；Router 行填充新字段（方向恒 RX）；会话层 SYS 事件行接线（`reportSysLine`：handleParseFailure 三类 + handleProtocolException，sourceClientId 取会话注册身份，hex 为空——TCP 组帧失败字节已消费不造假数据；与业务行共享限速窗口）。GUI 侧——`MessageTerminal` 彩色标签终端组件（RX 绿/TX 蓝/SYS 黄标签 + 时间戳富文本，总览页与监控页共用，ticket 18 先例 accessibleName「消息终端」）；`MonitorPage` 消息监控页（hex 流式终端 + 消息 ID/客户端 ID 子串过滤 + 方向下拉 + 暂停滚动 + 清空 + 「已丢弃 N 条」随快照）；总览页实时消息终端换共用组件；`Format.h` 新增 formatMessageTime/formatMessageLineBody/formatMessageName（从 OverviewPage 上移共用）；MainWindow 占位页替换 + 信号接线（messageLine/statsSnapshot/serverStopped）。
- **验收方式**（Windows UI Automation 驱动真实 GUI 进程，ticket 17/18 同先例；tx_cli 驱动真实流量：DISPLAY-A 保持心跳 + MON-SRC 动作链（小载荷命中规则/大载荷 drop/魔数坏帧/CRC 坏帧）+ 150 条 burst 触发限速）：
  1. **监控页实时 hex 流**：切页后终端含 [RX] 标签、0x1001 PositionUpdate 名称、seq/len/src 字段（len=6 src=MON-SRC）、小载荷完整 hex 010203040506、命中规则结果（→ 1 targets）、大载荷行 len=100 + 截断 hex（41×64 + "..."）、drop 行、[SYS] 行（魔数错 + CRC 失败）、BURST 行、时间戳 HH:mm:ss.zzz 格式。
  2. **过滤**：消息 ID 9999 → 空 / 1001 → PositionUpdate 行恢复且排除 0x1002 行；客户端 ID NOMATCH → 空 / MON-SRC → 恢复；方向 SYS → 仅 [SYS] 行 / 全部 → [RX] 恢复（鼠标点击驱动 Qt combo popup，ticket 18 同先例）。
  3. **暂停滚动**：checkbox ToggleState On（滚动位置保持留用户目检，ticket 18 同挂账）；**清空**：终端文本为空。
  4. **已丢弃 N 条**：burst 150 条超限 → 监控页与总览页提示可见（快照 messageLinesDropped>0 驱动）。
  5. **总览页共用终端**：彩色标签行（[RX] + hex + 结果）、SYS 行、已丢弃提示——与监控页同组件同数据。
- **裁定记录（最小必要实现决策）**：①**TX 方向无生产者**：消息行定义 = 业务消息摘要一行（spec：每条进入路由器的业务消息产生一行），投递不产生行；枚举与过滤下拉保持完整，界面无 TX 数据时诚实显示空，后续切片接线即生效。②**SYS 行 hex 为空**：TCP 组帧失败字节已消费（FrameAssembler 重同步丢弃，无字节快照），UDP 也保持一致为空——失败帧无可信字段可报（msgId/seq/Len 恒 0），展示层省略；完整报文诊断走报文记录（22）。③**payloadLen 字段**：spec 消息行字段表未列 Len，但监控页 Len 列从截断 hex 不可还原长度（截断 64B），事件须携带原始长度。④**SYS 行与业务行共享限速窗口**：坏客户端刷坏帧同样受 100 条/s 有损约束（防坏帧挤爆展示）。⑤**ProtocolException 也上报 SYS 行**：载荷结构非法（错误码 5）与三类解析失败同级（ticket 12 裁定同权），诊断行一致性。
- **调试记录（关键根因，防回归）**：①**QListWidget 的 SelectionItemPattern.Select 静默不生效**（ticket 18 只记录了 QComboBox；实测 QListWidget 同族问题——Select 不抛异常但页面不切换）：导航切换一律鼠标点击（SetCursorPos + mouse_event）。②**组帧器重同步吞坏帧**：CRC 坏帧触发 resync 后，紧随的 JUNK 坏帧被静默丢弃（resync 期 findMagic 不报错）——UIA 场景中魔数 SYS 行缺失；坏帧发送顺序须为魔数错在前、CRC 错在后（JUNK 逐字节 4 次魔数错 + CRC 1 次）。③**已丢弃提示 UIA 条件**：PropertyCondition 不支持通配符（Name="已丢弃*" 精确匹配永假），PS 5.1 枚举参数构造器绑定也失败——遍历 Text 元素 + -like 匹配。④**UIA 树只含可见页控件**：QStackedWidget 隐藏页控件不在树中，「消息终端」在总览/监控页各一（同名）——切页后按 accessibleName 定位唯一可见实例。⑤**PowerShell 5.1 脚本编码**：UTF-8 无 BOM 按 GBK 解析中文注释崩溃——转带 BOM UTF-8 保存执行。
- **挂账**：①「暂停滚动」滚动位置保持留用户目检（UIA 读不到 QPlainTextEdit 滚动条，ticket 18 同挂账）；②SYS 行数量统计（如「连续 N 次失败」计数的展示）未做——detail 保持失败描述简洁，计数已在系统日志 WARN 行呈现。
