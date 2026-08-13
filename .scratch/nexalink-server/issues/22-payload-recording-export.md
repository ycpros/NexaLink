# 22 — 报文记录与导出

**What to build:** 深度诊断的完整层：开启报文记录后，监控页可导出过滤后的 CSV 元数据 + hex 原文文件。交付：**引擎报文记录模块**——消费 `recordMessagePayload` 开关（当前仅配置承载）：开启后按会话环形缓冲（每会话 500 + 全局 10000，ticket 03 定案），记录字段（时间戳/方向/会话 ID/消息名/长度/完整帧 hex），记录须拷贝 Buffer（性能代价按 03 定案明示）；**导出 API**——按过滤条件（会话/消息 ID/方向）取缓冲快照，回调式返回（GUI 格式化写文件）；**GUI 导出**——监控页导出按钮（QFileDialog 选路径 → CSV 元数据行一份 + 勾选框「含完整报文 hex」附 hex 原文文件一份）；`recordMessagePayload` 未开启时导出为空并提示「报文记录未开启」。本片完成后：完整诊断闭环（实时流 → 过滤 → 导出 CSV/hex）。

**Blocked by:** 21 — 消息监控页

**Status:** done

- [x] 集成测试：开关关闭不记录；开启后环形缓冲按会话 500/全局 10000 上限滚动、字段完整
- [x] 集成测试：导出 API 按过滤条件（会话/消息 ID/方向）返回缓冲快照，过滤正确
- [x] UIA：导出路径——开启记录 → 发消息 → 导出 CSV/hex 文件内容与缓冲一致（28 断言全过，2026-08-13 补测完成）
- [x] 未开启记录时：导出为空 + 界面提示「报文记录未开启」（补测全过）

## Comments

- 2026-08-12：演进 grilling 定案（Q6 A 完整报文进环形缓冲服务导出，ticket 03 定案容量 500/10000 与 CSV+hex 格式；Q12 A 单按钮导出，范围=过滤后缓冲，无历史回看 UI——缓冲浏览器明确不做，导出即诊断出口）。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 20 报文记录部分 + 原 ticket 22 导出部分合并；监控页实时流在 21）。
- 2026-08-12：已实施（/implement）。**集成测试 4 项全绿**（新测试类 PayloadRecordingIntegrationTest：开关关闭不记录 / 字段完整 + 每会话 500 上限滚动（520→500，首条=第 21 帧） / 全局 10000 上限滚动（26 会话×450=11700→10000） / 导出过滤（会话/消息 ID/方向精确匹配，含 RX+TX 双向）；198 用例全量回归绿，Debug/Release 双配置构建零本工程警告。
  **UIA 部分验证 + 环境受阻记录**：Windows UI Automation 驱动真实 GUI——服务器启动（键盘路径 TAB+SPACE，pill「运行中」✓）、导航（SendMessage 点击列表项，面包屑 ✓）、导出按钮激活 → 原生保存对话框出现 ✓、文件名框 SetWindowText 设值成功（读回验证 ✓）。**阻塞点**：本机环境（VS 最大化盖全屏 + 输入被透明覆盖层截获 + 前台锁定 `AttachThreadInput+SetForegroundWindow` 返回 false）使原生保存对话框的「保存」动作无法完成（Invoke/SendMessage/ENTER/TAB+SPACE 全试无效），CSV/hex 写出与勾选框对话框未能在 UIA 层验证——该部分逻辑（CSV 元数据行/hex 原文文件写盘）为纯文件 I/O，引擎侧缓冲内容一致性已由集成测试逐字节覆盖（完整帧 hex == encodeFrame 重编码）。验收脚本落库 `.scratch/nexalink-server/uia/22-export-acceptance.ps1`（含全部调试结论注释，环境恢复后可直接续跑）。
- 2026-08-12：**实现要点**：①记录范围定案——RX（业务消息进入路由，handleFrame 步骤 5 接入，帧头解码原值）+ TX（每次投递一条，deliverFrame 接入，消息行 TX 预留无生产者、记录层先接线）；SYS 事件不记录（失败帧字节不可得，不跨路径造假数据）；②PayloadRecorder（record/ 模块）：开启才编码拷贝（性能代价 ticket 03 明示）、每会话 500 中段擦除 + 全局 10000 队首弹出（O(n) 擦除有注释说明）；③导出 API 回调式返回（锁内拷贝快照，调用线程同步回调）；④GUI 导出：监控页工具栏按钮 → QFileDialog 选 CSV 路径 → 空快照分支（未开启记录提示「报文记录未开启」/ 无匹配提示）→ 勾选框「含完整报文 hex」（缺省勾选，CSV 恒导出）→ 写 CSV（UTF-8 BOM 兼容 Excel + 表头 时间,方向,会话,消息名,长度 + RFC 4180 转义）+ 同名 `_hex.txt`；页内子串过滤复用监控页语义（引擎 API 精确匹配 + 页内二次过滤，所见即所得）；⑤routes.json 规则 msgId 须 0x 前缀——UIA 脚本曾写 "1001" 致启动弹「配置错误」对话框挡一切，已落库防回归。
- 2026-08-13：**UIA 补测完成（Status: done）**——环境恢复（SAC 关闭 + 桌面无 VS 全屏/前台锁定）后续跑验收脚本，场景 1（28 断言）+ 场景 2 全绿。**调试落库**：①残留 GUI 进程清理（异常退出残留旧窗口占旧端口 + UIA FindFirst 拿到旧窗口 → tx_cli connect failed -10061）；②Qt 带 parent QDialog 挂主窗口 Descendants（勾选框/提示对话框查找从主窗口后代，ticket 24 文件头⑧）；③**Win11 XAML 原生保存对话框本机五路输入全灭**（InvokePattern 抛异常 / 焦点确认在「保存(S)」按钮上时 ENTER / SPACE / 真实鼠标 SetCursorPos+mouse_event / SendMessage 直发全部无效——Windows 输入隔离）→ **GUI 侧改 DontUseNativeDialog**（Qt 非原生对话框：标准 Qt 控件全可控——ValuePattern 设文件名 + Invoke 点保存，ticket 25 同款通路；暗色主题视觉更一致）；④22 脚本原始 bug：`AutomationElement::ValuePattern` 为 null（正确写法 `ValuePattern::Pattern`——该代码从未执行过，环境阻塞在前一步未暴露，补测暴露）；⑤hex 路径 .NET `ChangeExtension(path, null)` 带尾点（「export.」）而 GUI `completeBaseName` 无点——改用 GetFileNameWithoutExtension 与 GUI 同源；⑥hex 载荷断言不能锚定行尾（行尾是 CRC8——完整帧 hex 布局帧头 28 + 载荷 12 + CRC 8）；⑦勾选框 ToggleState 读取用 TogglePattern.Pattern 通路（AutomationElement.Current.ToggleState 恒 Off——Qt provider 属性缺陷，ticket 25 Set-Toggle 同款通路）。补测前已确认：集成测试 4 项（引擎侧缓冲内容逐字节覆盖）不受影响，无需重跑。
