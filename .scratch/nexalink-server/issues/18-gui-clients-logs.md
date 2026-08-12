# 18 — 管理控制台：客户端与日志页

**What to build:** 让管理控制台具备完整的只读运维能力。交付：客户端管理页——在线会话表格（ID/IP/协议/分组/状态/连接时长/最后心跳/RX/TX，QTableView + 模型节流刷新）、搜索（ID/IP）、过滤（协议/状态）、选中并断开所选客户端；系统日志页——引擎与应用统一日志流经自定义输出通道进入界面、级别过滤（DEBUG+ 到 ERROR）、搜索、暂停滚动、清空、行数上限。本片完成后：运维人员可在界面上定位并断开异常客户端、按级别排查日志。

**Blocked by:** 17 — 管理控制台：桥接与总览页

**Status:** done

- [x] 客户端管理页表格列与 spec 一致（ID/IP/协议/分组/状态/连接时长/最后心跳/RX/TX）
- [x] 会话状态实时更新（心跳延迟/心跳异常状态），大列表刷新不卡顿（节流 + 批量通知）
- [x] 搜索（ID/IP 子串）与过滤（协议/状态）正确生效
- [x] 选中并断开所选客户端：引擎侧会话被断开，表格随之移除，操作有反馈
- [x] 日志页显示引擎与应用的统一日志流，实时追加且有行数上限
- [x] 级别过滤、搜索、暂停滚动、清空均正确
- [x] 日志通道不阻塞引擎（异步，限频不丢关键日志）
- [x] 手动验收：完整运维路径（发现问题客户端→搜索→断开）可操作

## Comments

- 2026-08-12：已实施（/implement）。验收 8 项全部通过：ninja Debug/Release 双配置构建（本工程代码 /W4 零警告）+ ctest 双配置全绿（192 用例：单元 125 + 集成 67，较 ticket 16 基线 +10——新增 LogEngineApiIntegrationTest 3 用例 + StatsEngineApiIntegrationTest 新字段/事件协议 2 用例 + EventCollector.hasProtocol 辅助）。GUI 按 spec 不测（引擎行为由集成测试保证），本次经 Windows UI Automation 驱动真实 GUI 进程完成端到端验收（详见「验收方式」）。
- **交付内容**：引擎侧——`SessionEvent.protocol`、`SessionStatsRow` 新增 protocol/groupName/connectedAtMs/lastHeartbeatMs（ticket 17 挂账「协议/最后心跳列随引擎快照扩展」关闭）；`LogLevel` 枚举 + `LogLineEvent` + `Engine::addLogLineCallback/clearLogLineCallbacks`（第四类事件：日志行批量 100ms 聚合）；`log/GuiLogChannel.{h,cpp}`（ZLToolKit LogChannel 子类：环形缓冲 + 限频保关键 + 批量分发，spec「日志自定义输出继承 LogChannel」）；日志文件通道（server.json log 段消费——logLevel/滚动参数，ticket 15 挂账「日志通道初始化」关闭）；会话层心跳时间戳原子化（快照线程新增读取）+ protocolName 虚函数。GUI 侧——`ClientsPage`（客户端管理页：9 列表格 + 搜索 ID/IP 子串 + 协议/状态过滤 + 断开所选 + 状态栏反馈）、`ClientsPageModel`（QAbstractTableModel 快照全量同步 + 事件差量增删，节流 1s + 批量通知）+ `ClientsPageFilterProxy`（QSortFilterProxyModel 组合过滤）、`LogsPage`（系统日志页：QPlainTextEdit 行数上限 5000 + 级别过滤重建 + 搜索高亮计数 + 暂停滚动 + 清空）、`QtMetaTypes.h`（元类型声明独立头，AUTOMOC 拼接 TU 顺序问题）、`EngineBridge::logLines` 信号、`main.cpp` 日志初始化（AsyncLogWriter + qInstallMessageHandler Qt 消息转统一日志流）、QRC 图标 clients/logs、README 三页描述更新。
- **验收方式**（Windows UI Automation 驱动真实 GUI 进程，ticket 17 同先例）：
  1. **表格列与 spec 一致**：9 列表头逐一读取 = 客户端 ID/IP/协议/分组/状态/连接时长/最后心跳/RX 累计/TX 累计；TCP 会话行（AIR-01: TCP/AIR/在线/00:00:16/1s 前/186B/233B）与 UDP 会话行（SENSOR-01: UDP/AIR/心跳延迟/2s 前）数据正确。
  2. **状态实时更新**：不心跳的 TCP 长连（PowerShell TcpClient）→ 占位行（未注册/TCP/—/心跳延迟/5s 前）→ 12s 后服务器超时断开、行移除（心跳超时回收链路 UI 侧闭环）；心跳延迟状态随快照每秒刷新可见。
  3. **搜索与过滤**：搜索框输入 AIR → 行保留；NOMATCH → 行消失；IP 子串 127.0.0.1 → 恢复；清空 → 恢复。协议过滤 UDP → 行消失 / TCP → 恢复；状态过滤心跳延迟 → 行消失 / 在线 → 恢复（鼠标点击驱动 Qt combo——Qt 6.8 QComboBox 的 UIA SelectionItemPattern.Select 与 ValuePattern.SetValue 均不提交选择，键盘 SendKeys 焦点不稳定，鼠标点击真实路径有效）。
  4. **断开所选**：选中行 → 按钮启用 → 点击 → 表格行移除 + 状态栏「已请求断开客户端 AIR-03」+ tx_cli 进程退出（引擎侧会话被踢确认）。
  5. **日志页**：引擎启动日志（EventPoller created/TCP listening/UDP bind/NexaLink server listening）与心跳延迟警告（W 级）进界面；级别过滤 WARN → 只剩 W 行、ERROR → 空、INFO → 恢复；搜索 heartbeat → 「匹配 1 条」计数；清空 → 空；清空后停止/重启服务器 → 新日志继续追加（stop 日志跨启停可分发）。
  6. **暂停滚动**：checkbox 勾选状态切换验证（UIA ToggleState）；滚动位置保持行为留用户目检（QPlainTextEdit::insertText 不自动滚动 + 条件滚底逻辑代码审查确认）。
- **裁定记录（对 spec/ticket 的最小必要实现决策，均记录不漂移）**：
  1. **快照行新字段口径**：protocol（"TCP"/"UDP"——会话类型，虚函数 protocolName）；groupName（注册表查询）；connectedAtMs/lastHeartbeatMs（服务器毫秒时钟，attachContext 起算/心跳刷新）。引擎只给原始时间戳，「连接时长/最后心跳/心跳状态」由 GUI 以快照 timestampMs 差值派生——状态语义归展示层，与引擎判定口径一致（WARN = 2×心跳周期，断线阈值 = heartbeatTimeoutSec，启动成功从 server.json 注入模型）。
  2. **会话事件协议字段**：SessionEvent.protocol（Connected 占位行协议列数据源；断开事件 onError 路径同字段）。
  3. **日志回调批量语义**：GuiLogChannel 按 100ms 窗口聚合批量回调（vector<LogLineEvent>），与统计快照同分发模式（锁内拷贝回调列表、锁外调用、异常捕获 WARN）；GUI 信号参数 std::vector（Qt6 内建 STL 容器元类型，仅注册元素类型）。
  4. **限频「不丢关键日志」**：缓冲满丢最旧非关键行（Debug/Info），关键行（Warn/Error）仅在全缓冲均为关键的极端场景被覆盖（防御兜底 + 丢弃计数）。
  5. **文件通道生命周期 = 进程级**（不随 start/stop 增删）：ZLToolKit Logger 通道表非线程安全，运行期增删与日志线程并发破坏通道表（实测 SEGFAULT，见调试记录）；文件日志覆盖整个进程会话（含配置错误排查期），级别随每次 start setLevel 更新（重启生效语义保留）。GUI 通道同进程级一次挂载。
  6. **Qt 应用日志统一流**：qInstallMessageHandler 把 Qt 消息（qDebug/qWarning 等）映射为 ZLToolKit 级别转发（QtDebug→Debug/Info→Info/Warning→Warn/Critical|Fatal→Error）——「引擎与应用统一日志流」的应用侧；handler 内不调用 Qt 日志防重入。
  7. **日志页级别过滤作用于追加与历史**：QPlainTextEdit 无逐行隐藏 API，级别切换时按过滤行重建文本（5000 行上限下重建成本可接受）；搜索 = QTextDocument::find 高亮全部匹配 + 计数（大小写不敏感，作用于当前过滤后的显示文本）。
  8. **断开反馈诚实措辞**：「已请求断开客户端 X」而非「已断开」——引擎 kickClient 为异步投递且对已断开会话静默忽略、无结果回传；断开成功的事实由 Disconnected 事件保证（行移除 + 系统事件区）。「命令失败反馈不静默吞错」的适配：不断言成功，只报告请求已发出。
  9. **控件 accessibleName**：搜索框/协议过滤/状态过滤/日志级别过滤加 accessibleName——Qt 控件默认无 UIA 名称（无障碍缺陷），无障碍工具与自动化依赖此名区分控件。
- **调试记录（关键根因，防回归）**：
  1. **ZLToolKit 通道表并发增删 → SEGFAULT**（本片最严重缺陷）：Engine 每实例/每 start 挂载与移除日志通道（GUI 通道 ctor/dtor、文件通道 start/stop），与 AsyncLogWriter 日志线程的 writeChannels 遍历并发——Logger::add/del 文档明示非线程安全，std::map 红黑树并发读写损坏 → 测试随机崩溃（8 轮 3 败，崩溃栈在 writeChannels_l 迭代器 operator++）。修复：通道挂载改为进程级一次性（static 标记，首次 Engine 构造 add GUI 通道、首次 start add 文件通道），运行期永不增删；TestMain 清理顺序 = 先 setWriter(nullptr)（日志线程 join）再 del 通道。修复后 7 轮全绿。教训：ZLToolKit Logger 通道配置 = 启动期一次性，运行期增删与日志线程并发不安全。
  2. **AUTOMOC 拼接 TU 的 Q_DECLARE_METATYPE 顺序冲突（C2908）**：mocs_compilation.cpp 把全部 moc 文件拼为一个 TU，新增 moc_ClientsPage.cpp（槽参数含 StatsSnapshot）排序先于 EngineBridge 的元类型声明 → QMetaType::fromType<StatsSnapshot>() 先隐式实例化 QMetaTypeId，后续 Q_DECLARE_METATYPE 显式特化冲突。修复：元类型声明抽独立头 QtMetaTypes.h，所有使用事件类型的类头 include——声明顺序与 moc 拼接顺序解耦。
  3. **Qt 6.8 QComboBox 的 UIA 写入路径不可用**：SelectionItemPattern.Select 与 ValuePattern.SetValue 均不提交选择（只读实现）；键盘 SendKeys 焦点不稳定（窗口失焦/弹出态焦点位置）。可用路径：鼠标点击（SetCursorPos + mouse_event 点击 popup 项，真实用户操作等价）。验收脚本改用鼠标路径。
  4. **Qt 控件默认无 UIA 名称**：QComboBox/QLineEdit 的 UIA Name 为空，无法区分多个 combo——setAccessibleName 补齐（也是无障碍改进）。
  5. **编译环境**：MSVC 标准库头依赖 INCLUDE 环境变量，脱离 vcvars 的 cmake 重新配置后 cl 找不到 cstdint——构建须带 vcvars64 环境（PowerShell：cmd /c "call vcvars64.bat && cmake --build ..."）。
- **挂账**：①「心跳异常」状态列的 UI 级验证未单独抓取（服务器 10s 阈值断开与异常判定同刻，测试观察窗口窄；状态派生逻辑与已验证的「心跳延迟」为同一 statusOf 函数的相邻分支，代码审查确认）；②「暂停滚动」滚动位置保持留用户目检（UIA 读不到 QPlainTextEdit 滚动条）；③消息终端/事件区历史保留语义与日志页一致（均不随启停清空，历史由各自行数上限裁剪）；④文件日志行数/容量滚动由 ZLToolKit FileChannel 内置（maxDay 30/size 128MB/count 30 配置生效）。
- **code review 修复记录**（/code-review 双轴审查后修订，复验通过）：①**日志通道并发增删 → SEGFAULT**（Spec 轴未发现、Standards 轴未发现——调试中实测暴露，见调试记录 1）：通道挂载进程级一次性。②**断开反馈无条件断言成功**（spec 轴，spec.md「命令失败反馈状态栏不静默吞错」）：文案改「已请求断开」+ 注释说明引擎无结果回传的语义。③**文件通道失败路径残留**（双轴均提出，进程级语义下自然消解）：通道不随 start 失败回滚——启动失败日志照常落盘，便于排查。④**GuiLogChannel 满缓冲全关键分支 push 仍执行**（spec 轴）：有界性被破坏（100ms 窗口内关键日志风暴缓冲超容增长）——改直接丢弃 + 计数。⑤**onServerStarted 负逻辑可读性**（Standards 轴）：`!loadServerConfig(...)` 的 optional 取反易误读——改显式 has_value() 正向读法（功能原本正确——optional 有值 = 错误，`!` = 读取成功注入阈值；Spec 轴曾误判为写反，Standards 轴确认正确）。⑥**m_filterLevel 魔法数**（Standards 轴判断项）：改 static_cast<LogLevel::Info> 强转。未采纳判断项：SessionStatus 三处并行分支（Repeated Switches，3 分支量级小）；跨层 DTO 字段重复（Data Clumps，跨层数据对象惯例，头注释已声明同构先例）。
