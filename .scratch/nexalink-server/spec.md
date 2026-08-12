# Spec: NexaLink 通信服务器（MVP）

Status: ready-for-agent

## Problem Statement

需要一套可在 Windows 上运行、后续扩展到 Linux 的通用通信服务器程序：以 ZLToolKit 为网络内核（TCP/UDP 双协议），配 Qt Widgets 图形管理控制台。当前仅有确认了 UI 方向的静态原型（`docs/ZLMediaKit_server_prototype.html`）与 8 项已定案的设计决策（`.scratch/nexalink-server/`），**尚无任何正式工程**——没有 CMake 工程、没有源码、没有可运行产物。运维人员无法监控连接与消息，仿真类客户端（仿真节点/传感器/显示终端）没有可接入的服务器。

## Solution

一个**单进程**桌面程序（引擎 + 管理控制台），开箱即可运行：

- **服务器内核**（引擎）：ZLToolKit 之上实现自定义二进制协议——TCP/UDP 双协议监听、客户端注册（仅 ID 无凭据）、应用层心跳与断线检测、按优先级规则表的消息路由（单播/组播/广播/本地处理预留）、会话级统计与监控数据三轨推送
- **管理控制台**（Qt Widgets）：只读三页——总览（实时统计与流量图）、客户端管理（列表/搜索/断开）、系统日志（级别过滤）；启动/停止服务器
- **三份 JSON 配置**：server.json / clients.json / routes.json，启动加载、重启生效、配置错误 fail-fast
- **模拟客户端工具** `tx_cli`：命令行发任意帧/注册/心跳/模拟断线，兼作测试与现场调试
- **测试**：单元（协议/路由/状态机）+ 集成（真 TCP/UDP 全流程）+ ctest 一键运行

## User Stories

1. 作为服务器管理员，我想启动和停止服务器（监听 TCP/UDP 端口），以便控制服务生命周期
2. 作为服务器管理员，我想在总览页看到在线客户端数、当前连接数（TCP/UDP 分列）、接收/发送速率，以便了解运行状态
3. 作为服务器管理员，我想在总览页看到连续运行时间、平均/最大消息处理延迟、解析失败率、消息吞吐，以便评估性能
4. 作为服务器管理员，我想在总览页看到最近客户端的会话摘要（ID/IP/协议/状态/心跳/RX/TX），以便快速发现异常
5. 作为服务器管理员，我想在总览页看到实时 RX/TX 流量曲线（最近 60 秒），以便直观观察负载变化
6. 作为服务器管理员，我想在客户端管理页看到全部在线会话（ID/IP/协议/分组/状态/连接时长/最后心跳/RX/TX），以便监控连接
7. 作为服务器管理员，我想按 ID/IP/协议搜索和过滤客户端列表，以便快速定位目标会话
8. 作为服务器管理员，我想选中并断开异常客户端，以便清理问题连接
9. 作为服务器管理员，我想在系统日志页看到引擎与应用混合的日志流并按级别过滤、搜索，以便排查问题
10. 作为服务器管理员，我想在 GUI 上看到运行状态指示（运行中/已停止）并一键切换，以便直观控制服务器
11. 作为服务器管理员，我想配置监听地址、TCP/UDP 端口、工作线程数、最大连接数，以便按部署环境调整
12. 作为服务器管理员，我想配置心跳周期、断线阈值、最大包长、协议版本、CRC 断开开关、解析失败阈值，以便适配网络条件
13. 作为服务器管理员，我想配置错误时（配置文件非法/端口被占/初始化失败）收到明确错误对话框，以便快速修复
14. 作为仿真节点客户端，我想用自报客户端 ID + 分组名 + 类型注册，以便进入系统并获得服务资格
15. 作为客户端，我想收到注册应答（成功或失败原因——版本不匹配/ID 非法/分组不存在/服务器已满），以便确认接入状态
16. 作为客户端，我想同一 ID 重复注册时新连接顶替旧连接，以便断线重连后身份唯一
17. 作为客户端，我想周期发送心跳并收到心跳应答（含时间戳回显），以便确认存活并测量网络往返
18. 作为客户端，我想发送业务消息并被路由到目标客户端 / 目标分组 / 全部在线客户端，以便消息互通
19. 作为服务器，我想把未注册会话的业务消息丢弃并回错误报告（错误码 6），以便维护身份模型
20. 作为服务器，我想心跳超时先记录警告（如「heartbeat delay 1820ms」）、达阈值后断开会话并广播会话事件，以便清理失联连接
21. 作为服务器，我想 UDP 会话同样受心跳超时约束、超时后主动回收会话，以便清理僵尸 UDP 通道
22. 作为服务器，我想按路由规则匹配消息（优先级升序首条命中、消息 ID 通配、来源为客户端 ID/分组/任意），以便灵活路由
23. 作为服务器，我想把同一消息的目标展开为会话集合去重后投递（组与成员混写也只投一份），以便避免重复投递
24. 作为服务器，我想路由规则中出现控制区消息 ID 时启动即报配置错误，以便配置错误早暴露
25. 作为服务器，我想帧解析失败（魔数/CRC/长度）丢弃并计数、连续 N 次后断开该会话，以便防坏客户端占坑
26. 作为服务器，我想未匹配任何规则的消息按 defaultAction（丢弃/广播/只记日志）处理，以便路由行为可配置
27. 作为客户端，我想发送帧头版本不符的注册请求时收到版本不匹配错误应答而非被直接断开，以便升级协议后重试
28. 作为管理员，我想看到统计快照每秒刷新一次（在线数/速率/吞吐/延迟），以便监控实时性
29. 作为管理员，我想消息行推送超限时界面显示「已丢弃 N 条」，以便知道监控展示有损
30. 作为管理员，我想通过命令行 `--config-dir` 指定配置目录，以便多部署共存
31. 作为测试人员，我想用 `tx_cli` 模拟客户端（注册/心跳/发任意消息/断开/解析失败帧），以便测试与现场调试
32. 作为开发者，我想运行 ctest 一键执行单元与集成测试，以便回归验证
33. 作为管理员，我想开关「记录完整消息报文」并导出 CSV / hex（MVP 后），以便深度诊断
34. 作为管理员，我想客户端分组归属可校验（组名必须存在于配置的组列表），以便路由目标可靠

## Implementation Decisions

### 引擎（nexalink_engine，纯 C++17 静态库，不依赖 Qt）

**协议层**
- 帧格式（帧头 14B，大端；修订说明见 ticket 10 备注）：Magic `0xAA55`(2B) + Ver(1B，帧协议版本，当前 1) + Flags(1B，bit0 预留 QoS 位，接收方忽略未知位) + MsgId(2B) + Seq(4B) + Len(4B)；**CRC32 附包尾**（IEEE 802.3 CRC-32，zlib 兼容，反射多项式 0xEDB88320，校验向量 "123456789"→0xCBF43926；变体选择见 ticket 10 备注），覆盖头+载荷；最大包长可配（默认 8MB）
- TCP 粘包/半包组帧由引擎自建 `FrameAssembler`（定长头 + Len 字段拼接；ZLToolKit 无组帧组件，onRecv 一次回调 = 一次读，Buffer 数据区复用不可缓存——组帧必须拷贝数据）；UDP 单 datagram = 一帧，同一解析器
- 消息 ID 三段分区：`0x0000` 保留 / `0x0001–0x0FFF` 控制 / `0x1000–0xEFFF` 业务（内置示例区）/ `0xF000–0xFFFF` 用户自定义
- 内置 ID→名称注册表（const 表，控制消息 + 业务示例 ID），供监控显示与路由校验；路由规则以十六进制字符串引用 ID
- Seq 仅追踪用途（展示/日志/错误定位），不做重放去重；4 字节回绕展示层自然处理

**控制消息（5 条，与业务消息同一帧格式）**
| ID | 消息 | 方向 | 载荷 |
|---|---|---|---|
| 0x0001 | 注册请求 | 客户端→服务器 | ClientId(1B len + UTF-8 ≤32B) + 分组名(同格式 ≤32B) + 客户端类型(1B 枚举：仿真节点/显示终端/传感器/通用) |
| 0x0002 | 注册应答 | 服务器→客户端 | 结果码(1B) + 服务器帧协议版本(1B) + 服务器时间戳(8B) + 可选错误描述(1B len + ≤64B) |
| 0x0003 | 心跳 | 客户端→服务器 | 客户端时间戳(8B) |
| 0x0004 | 心跳应答 | 服务器→客户端 | 回显客户端时间戳(8B) + 服务器时间戳(8B) |
| 0x0005 | 错误报告 | 服务器→客户端 | 错误码(1B) + 可选描述(1B len + ≤64B) |

- 错误码（注册应答与错误报告共用）：0 成功 / 1 版本不匹配 / 2 客户端ID格式非法 / 3 分组不存在 / 4 服务器已满 / 5 消息格式错误 / 6 未注册拒绝 / 7 内部错误
- 客户端 ID 与分组名校验：字符集 `[A-Za-z0-9_-]`，长度 1–32

**会话层（直接继承 ZLToolKit Session/TcpServer/UdpServer 模板 + 薄胶水层）**
- 注册状态机：未注册（仅收发控制消息）→ 注册（校验 ID 格式/组名存在性）→ 服务中（业务消息路由）→ 断开；未注册会话的业务消息丢弃 + 计数 + 回错误码 6
- 单 ID 单会话：同 ID 重复注册踢旧会话（UDP 同 ID 换地址视为重连）；踢会话用 `shutdown()`（`SessionHelper::enable` 仅 UDP 生效，TCP 无效）
- 心跳：客户端主动心跳（周期默认 3s），服务器滚动检测（onManager 2s 扫描 + doDelayTask 窗口），超时先 WARN（限频打印）再达阈值（默认 10s）断开并广播会话事件；UDP 会话超时由服务器主动回收
- 版本：注册帧 Ver 不符 → 注册应答错误码 1 不硬断；已注册会话业务帧 Ver 不符 → 丢弃 + 计数 + WARN
- 发送纪律：**发送一律在 poller 线程内执行**（ZLToolKit 默认 `enable_mutex=false`，跨线程 send 不安全）；引擎对外的命令一律经 EventPoller::async 投递
- 最大连接数：onAcceptConnection 处用会话计数检查，超限即 shutdown（错误码 4）

**路由层**
- 规则表首条匹配：优先级升序，一条消息一个确定结果；无匹配走 `defaultAction`（drop 默认 / broadcast / log）
- 来源三态：客户端 ID（精确）/ 组名（组全部成员）/ 空或 `"*"`（ANY），先 ID 后组；匹配发送者身份
- 目标：数组（客户端 ID / 组名 / `"ALL"` 混写），展开为会话集合**去重后**投递（固定行为）；投递不含来源会话
- 通配符：msgId 支持具体十六进制或 `"*"`（全通配业务区）；控制区 ID 出现在规则 = 启动配置校验报错（fail-fast）
- 组列表在 routes.json，注册校验与路由共用；客户端单组（MVP）

**统计层**
- 自研计数器（不用 ZLToolKit SpeedStatistic）：每会话 rx/tx 字节与消息数累计 + 1s 窗口速率；全局聚合 + 心跳超时/解析失败/路由丢弃计数
- 引擎处理延迟：解析→路由完成处单调时钟计时，1s 窗口平均/最大（与心跳 RTT 独立——RTT 由客户端经时间戳回显测得）
- 三轨推送：①统计快照 1s 一次；②会话事件（连接/断开/心跳超时）即推；③消息行限速（默认 100 条/s，超限丢弃 + 计数，阈值可配）
- 统计生命周期：仅在线会话，断开即弃（无历史统计）

**配置层（nlohmann/json 单头，MIT）**
- server.json：监听地址、TCP 端口、UDP 端口、工作线程数、最大连接数（默认 2048）、心跳周期（3s）、断线阈值（10s）、最大包长（8MB）、CRC 失败断开开关（默认关）、解析失败升级阈值（默认 10 次）、消息行限速（100 条/s）、`recordMessagePayload`（默认关，MVP 后生效）、日志级别/滚动参数
- clients.json：预置客户端元数据（可选，MVP 允许空）
- routes.json：`groups` 组列表 + `defaultAction` + `rules[{priority, msgId, src?, targets[]}]`（完整 schema 见 ticket「路由规则 schema 与匹配语义」Answer）
- 启动时加载校验，任何错误 fail-fast（见异常纪律）；`--config-dir` 覆盖默认配置目录

**异常纪律**
- onRecv 入口统一 try/catch 边界：解析/路由/统计异常一律「丢弃该帧 + 计数 + WARN」，不向上抛；解析器抛 `ProtocolException`（携错误码 5）由边界处理；Router/Stats 模块入口即异常边界
- 解析失败（魔数/CRC/长度）：丢弃 + 计数 + WARN 限频；同会话连续 N 次（默认 10，可配）→ 断开，成功一帧清零
- 致命错误：不装全局 terminate handler（保留崩溃现场）；bad_alloc 按协议错误（错误码 7）处理；minidump 留后续版本

**引擎公共 API（测试 seam）**
- 生命周期：启动（配置路径）/ 停止（幂等、可重复）
- 事件订阅：统计快照 / 会话事件 / 消息行三类回调（实现为注册回调集合，GUI 层包装为 Qt 信号）
- 会话操作：按 ID 断开会话
- 启动错误：结构化返回（配置错误详情 / 端口冲突 / 初始化失败），供 GUI 对话框展示

### 管理控制台（nexalink_gui，Qt Widgets）

- 只读三页：总览（4 统计卡 + 服务器实例卡 + 自绘流量图 + 最近客户端表 + 实时消息终端）、客户端管理（表格：搜索/过滤/断开所选）、系统日志（级别过滤/搜索/暂停/清空）
- 技术：QTableView + QAbstractTableModel（批量通知 + 节流）；QPlainTextEdit + 最大行数上限（日志终端）；实时流量图**自绘 QPainter**（环形缓冲 + 10–20Hz QTimer 合并刷新——Qt Charts 因 GPL-3.0-only 许可排除）；Fusion 风格 + 暗色 QPalette；QRC 打包开源 SVG 图标集
- 引擎→GUI：引擎事件回调包装为 Qt 信号（queued connection，自定义类型注册元类型）；GUI→引擎：命令经引擎 API 异步投递 poller 线程
- 启动失败：按分级弹错误对话框（配置错误 fail-fast / 端口冲突可重试 / 初始化失败退出码 1）；命令失败反馈状态栏不静默吞错
- 配置页 MVP 不做（配置只读展示可选延后），配置经文件编辑 + 重启生效

### 模拟客户端（tx_cli，可执行）

- 命令行工具：连接（TCP/UDP）/ 注册（ID+分组+类型）/ 心跳 / 发送任意帧（十六进制或按消息 ID）/ 模拟断开 / 发送解析失败帧；兼作集成测试对端与现场调试工具

### 构建与部署

- CMake 五目标：nexalink_engine（STATIC 纯 C++17）/ nexalink_gui（EXE）/ tx_cli（EXE）/ nexalink_tests（ctest）/ ZLToolKit（第三方）
- ZLToolKit 集成：FetchContent 固定 tag，本地已有克隆经 `CMAKE_FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT` 覆盖（D:\Workspace\OpenSource\ZLToolKit）；OpenSSL 非硬依赖不启用
- C++17；CMake Presets（VS 2022 + Ninja，Debug/Release）；MSVC /MD 动态运行时；/W4 不开 /WX；AUTOMOC/AUTORCC
- Qt 6.8 LTS，组件 Core/Gui/Widgets/Test（无 Charts）；nlohmann/json vendored 或 FetchContent
- 部署：windeployqt 到 exe 旁目录（exe + Qt DLLs + platforms/）；三份 JSON 默认 exe 同目录 + `--config-dir` 覆盖
- 跨平台纪律（8 条清单见 `research/linux-support.md`）：从第一天遵守——路径平台无关 API、业务不 new std::thread、SockUtil 抽象、UTF-8 无 BOM、大小写敏感、业务零 `#ifdef _WIN32`

## Testing Decisions

- **好测试的定义**：只测外部行为——经引擎公共 API 驱动（启动/停止/配置注入），用**真实 TCP/UDP socket** 连接引擎，断言引擎事件输出（会话事件/统计快照/消息行）与网络行为；不测内部实现、不测 GUI
- **主 seam**：引擎公共 API（事件订阅 + 生命周期 + 会话操作）；**单元 seam**：同一引擎库内的纯逻辑模块接口（FrameCodec、RuleMatcher、SessionRegistry）——全库 seam 数 = 1
- **单元测试**（纯 engine，不碰网络）：帧编解码（合法帧/半包重组/魔数错/CRC 错/长度超限/包长上限）、路由匹配（优先级/通配/来源三态/目标集合去重/控制区豁免/配置校验报错）、注册状态机（未注册拒绝/注册成功/同 ID 踢旧/版本不符/连续失败断开阈值）
- **集成测试**（test 进程内起真 TCP/UDP 服务器 + 测试客户端）：注册→心跳→路由全流程；心跳超时警告→断开→会话事件；UDP 会话超时回收；多客户端并发路由；未匹配消息 defaultAction；配置错误启动失败路径；发送纪律（跨线程命令投递）
- **先例**：参考 ZLToolKit 自带 tests（tests/test_tcpEchoServer.cpp 等，其 ctest 集成方式）
- **不测**：GUI（MVP 手动验证，由集成测试覆盖引擎全部行为保证 GUI 下层稳定）

## Out of Scope

- 消息监控页、路由规则在线编辑、服务器配置页（MVP 后；报文记录机制已设计：环形缓冲每会话 500 + 全局 10000、全局开关 `recordMessagePayload`、导出 CSV + hex）
- 正式客户端 SDK（仅服务器 + tx_cli 工具）
- 数据库 / 消息持久化 / 历史会话统计
- 传输加密（TLS/KCP）与增强认证（QoS 标志位已在帧中预留）
- 双进程 / 分布式部署
- Linux 构建验证（代码按跨平台纪律书写，验证放 MVP 验收后第一周；CI matrix workflow MVP 期间写好先只跑 Windows job）
- 安装器（NSIS/MSI）、Windows 服务化、无头模式
- 性能基准与压测工具（spec 阶段确认目标后另立）

## Further Notes

- **术语表**：根 `CONTEXT.md`（客户端/会话/帧/消息/控制消息/业务消息/注册/心跳/错误码/路由规则/引擎/管理控制台），后续文档与代码必须沿用
- **决策出处**：8 个已解决 tickets（`.scratch/nexalink-server/issues/01`–`08`，含完整 Answer 与 schema）与 3 份研究（`research/zltoolkit-deep-dive.md` 源码行号引用、`research/linux-support.md` 跨平台清单、`research/qt-gui-facts.md` 许可结论）
- **关键源码事实**（实施时勿违背）：ZLToolKit 无组帧组件（组帧自建、Buffer 不可缓存）；默认跨线程 send 不安全（发送限定 poller 线程）；`SessionHelper::enable` 仅 UDP 有效（踢 TCP 用 shutdown）；UDP 会话不自动超时（onManager 2s 自行回收）；日志自定义输出继承 LogChannel
- **ADRs**：正式工程建立时，将「控制消息同帧格式」「引擎纯 C++ 不依赖 Qt（nlohmann/json）」「单进程架构」沉淀为 docs/adr/（难逆转且含真实取舍）
- 内置业务示例 ID 表（完整 6 项，随 ticket 15 填充——ticket 01 遗留的 FormationState/WeaponEvent/ControlCommand 数值分配落库）：PositionUpdate 0x1001、ControlCommand 0x1002、WeaponEvent 0x1101、FormationState 0x1201、EntityState 0x1203、TrackBatch 0x2201；routes.json 示例（3 条示例规则：PositionUpdate(0x1001) AIR→DISPLAY / TrackBatch(0x2201) SENSOR→AIR / ControlCommand(0x1002) CONTROL-01→ALL，取自原型规则表）随实现落库
