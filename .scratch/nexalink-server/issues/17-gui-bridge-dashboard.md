# 17 — 管理控制台：桥接与总览页

**What to build:** 让管理控制台真正显示服务器状态并可控制它。交付：引擎事件→Qt 信号桥接（三类事件回调包装为 Qt 信号、queued connection 跨线程投递、自定义类型注册元类型）；GUI→引擎命令投递（启动/停止/按 ID 断开，经引擎 API 异步执行）；总览页——4 张统计卡（在线客户端/连接数 TCP+UDP/接收速率/发送速率）、服务器实例卡（监听地址/协议/线程数/运行时长/平均与最大处理延迟/解析失败率/消息吞吐）、自绘实时流量图（QPainter 环形缓冲 + 合并刷新，最近 60 秒 RX/TX）、最近客户端表、实时消息终端（限速展示 + 「已丢弃 N 条」提示）、系统事件区；启动失败对话框（配置错误/端口冲突/初始化失败分级）；Fusion 暗色主题与图标资源。本片完成后：启动控制台→点启动→统计与图表实时刷新、消息终端滚动、点停止→全部停摆。

**Blocked by:** 16 — 端到端演示路径：模拟客户端工具

**Status:** done

- [x] 控制台可启动/停止服务器，运行状态指示（运行中/已停止）正确切换
- [x] 统计快照每秒刷新：在线数/连接数/RX/TX 速率与引擎真实值一致
- [x] 实时流量图（自绘）随快照滚动，RX/TX 两条曲线正确
- [x] 实例卡显示运行时长/平均与最大延迟/解析失败率/消息吞吐（口径与 spec 一致）
- [x] 最近客户端表随会话事件增删
- [x] 实时消息终端限速展示，超限显示「已丢弃 N 条」
- [x] 启动失败分级对话框：配置错误显示原因、端口冲突可改配置后重试、初始化失败退出码 1
- [x] 暗色主题与图标资源在全部页面一致
- [x] 引擎侧集成测试（09–16 累积）不受 GUI 层影响全部通过

## Comments

- 2026-08-12：已实施（/implement）。验收 9 项全部通过：ninja Debug/Release 双配置构建（本工程代码 /W4 零警告）+ ctest 双配置全绿（182 用例：单元 125 回归 + 集成 57，与 ticket 16 收尾基线一致——GUI 层零引擎改动）。交付：`src/gui/EngineBridge.{h,cpp}`（引擎桥：三类事件回调→Qt 信号，Q_DECLARE_METATYPE + qRegisterMetaType 元类型注册，queued 投递 GUI 线程；start/stop/kick 命令转引擎公共 API；`--config-dir` 最终接线——ticket 16 挂账关闭）；`OverviewPage.{h,cpp}`（总览页：4 统计卡 + 实例卡 + 自绘流量图 + 最近客户端表 + 实时消息终端 + 系统事件区）；`StatCard` / `TrafficChart`（QPainter 环形缓冲 60 点 + 100ms 合并刷新）/ `ClientsTableModel`（快照全量同步 + 会话事件差量增删）/ `Theme`（Fusion + 暗色 QPalette）/ `resources.qrc` + 手写 SVG 图标（play/stop/server）；MainWindow 工具栏（状态圆点 + 启动/停止 + 状态栏反馈）与启动失败分级对话框。
- **验收方式**：GUI 按 spec 不测（集成测试覆盖引擎，GUI 手动验证）；本次经 Windows UI Automation 驱动真实 GUI 进程做端到端验证——启动按钮→引擎在 GUI 进程内监听（tx_cli 注册/心跳/业务消息全链路互通，路由命中规则 #0 投递 1 目标）→ 停止→端口关闭→重启生效；统计卡/实例卡/客户端表数值与引擎真实流量一致（在线 1、累计 RX 141B/TX 165B）；消息终端 150 条消息限速 100 放行 +「已丢弃 50 条」精确显示；配置错误（空配置目录）与端口冲突（0.0.0.0:9000 独占占用）分别弹出「启动失败：配置错误」「启动失败：端口冲突」对话框且拒绝启动。
- **裁定记录（对 spec/ticket 的最小必要实现决策，均记录不漂移）**：
  1. **解析失败率口径**：引擎快照无窗口内总帧数导出（ticket 14 定型 API 不动），GUI 按 ticket 03 定案「帧解析失败数/总帧数（1s 窗口）」由相邻快照差值计算——窗口失败率 = ΔparseFailures / (ΔparseFailures + Δ全局 rxMsgs)；无窗口/无流量显示 0.00%。
  2. **最近客户端表列**：客户端 ID / IP 地址 / RX 累计 / TX 累计 / RX 速率 / TX 速率。spec 用户故事 4 的协议/最后心跳列引擎事件未暴露（SessionStatsRow/SessionEvent 无协议字段、无最后心跳字段），本片不扩引擎公共 API，两列挂账 MVP 后（随引擎快照扩展）。
  3. **会话事件→表增删语义**：Connected 事件在注册前（clientId 恒空，ticket 12 裁定注册成功无独立事件）→ 按对端 (IP,端口) 插占位行（显示「未注册」），下一快照按同键合并填充 ID；Disconnected/HeartbeatTimeout → 按 (IP,端口) 立即移除；快照每秒全量同步兜底（断开即弃）。
  4. **统计卡副文本**：连接数卡副文本 TCP x/UDP y 分列，收发速率卡副文本累计收发（sessionStats 求和）；在线客户端卡显示「已注册在线」。
  5. **图标**：手写简单几何 SVG（无第三方许可依赖，离线可用；research 5.1：standardIcon 无业务语义、fromTheme Windows 不可用）；MVP 固定暗色主题不跟随系统明暗切换（范围约束）。
  6. **实例卡静态字段**（监听地址/端口/协议/线程数）：启动成功时从 server.json 二次读取展示（引擎启动成功即已校验同文件，读取失败为防御路径）；协议恒显示「TCP + UDP」（spec 双协议监听，配置无协议开关）；线程 0 = 自动显示实际核数。
- **调试记录（关键根因，防回归）**：
  1. **端口冲突验证的 Windows SO_REUSEADDR 陷阱**：ZLToolKit bind 带 SO_REUSEADDR，Windows 上两个 SO_REUSEADDR socket 可共存——.NET TcpListener 默认（非独占）占 127.0.0.1:9000 挡不住引擎绑 0.0.0.0:9000；集成测试用 QTcpServer（无 SO_REUSEADDR）且 listenAddr 同为 127.0.0.1 才可靠触发冲突。手动验证须用 ReuseAddress=false 的 socket 占同地址端口（与测试同先例）。
  2. **Qt 模态对话框 × UIAutomation Invoke 互锁**：QMessageBox 弹出后跨进程 Invoke 挂起（模态事件循环阻塞），工具调用超时被杀会连带杀掉 GUI 子进程——验证改为「Invoke 放后台 + 前台枚举对话框」，对话框标题即分级证据（子元素枚举受限是 Qt 模态对话框 UIA 树限制）。
  3. **编译期小项**：OverviewPage 需要 QHeaderView 头（QTableView 用法）；Format.h 需显式 include QLocale（前向声明不足）；lambda 参数名 data 隐藏 QWidget::data 成员（C4458，改 series）。
- **挂账**：协议/最后心跳列（见裁定 2）随引擎快照扩展；「已丢弃 N 条」仅展示累计值（窗口内丢弃量随快照差值可后续加）；客户端管理页（断开所选按钮消费 EngineBridge::kickClient）与系统日志页随 ticket 18；手动验收场景（起 GUI + 双 tx_cli 实例互通演示）已在本片自动化验证闭环（GUI 内引擎 + 路由投递 + 终端展示），全图形交互留用户最终目检。
- **code review 修复记录**（/code-review 双轴审查后修订，复验通过）：①**QSS 选择器不命中**（spec 轴硬缺陷）：Theme.cpp 的 `QFrame#statCard` 选择器要求目标为 QFrame 子类，StatCard 原继承 QWidget 永不命中——统计卡暗底圆角样式失效。修复：StatCard 改继承 QFrame（QSS 类型选择器命中 QFrame 及其子类），Theme/StatCard 注释同步说明选择器约束。②**最近客户端表补「状态」列**（spec 用户故事 4）：行存在即在线（断开即移除的派生语义），恒显示「在线」；协议/最后心跳列仍按裁定 2 挂账（引擎事件未暴露）。③**消息终端限速提示同步配置**：硬编码「100 条/s」在 messageLineRateLimit 可配下失真——启动成功读配置时按实际阈值更新提示文本（验证：配置 250 时提示「250 条/s，可配」）。④**Standards 硬违规**：MainWindow setupToolBar 两处 QAction connect 缺注释——补「信号传递方向和数据流意图」注释。⑤**Duplicated Code**（判断项采纳）：sessionStats 求和 3 处重复 → 抽 `sessionTotals` 静态 helper（onStatsSnapshot/currentParseFailRate 共用，求和口径单一来源）；onServerStarted/onServerStopped 尾部重置逻辑重复 → 抽 `resetDataWindows()`。未采纳判断项：色值跨文件散落（Shotgun Surgery，MVP 主题固定可接受）、失败率窗口成员并结构体（Data Clump，3 成员量级小）、EngineBridge::kickClient 零调用方（Speculative Generality，ticket 18 挂账有文档先例）。修复后 Debug/Release 双配置构建 /W4 零警告 + ctest 双配置全绿（182 用例）回归通过。
