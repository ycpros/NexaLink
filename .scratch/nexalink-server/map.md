# Wayfinder Map: NexaLink 通信服务器

Status: complete — 全部 8 个 tickets 已解决，可交给 /to-spec

## Destination

一份足以直接交给 /to-spec 的完整设计：以 ZLToolKit 为网络内核、Qt Widgets 为管理界面的**单进程通用通信服务器**（内置仿真示例场景），覆盖协议（TCP 定长帧头 + CRC32 / UDP 同帧头）、身份注册、心跳断线、消息路由、监控统计、日志、配置、异常、测试、CMake 结构与 Linux 扩展路径——所有关键决策在 map 走完后全部定案。

## Notes

- **领域**：通信服务器 / 二进制协议设计 / 管理控制台
- **UI 需求来源**：`docs/ZLMediaKit_server_prototype.html`（已确认方向的 6 页管理控制台原型：总览 / 客户端管理 / 消息监控 / 消息路由 / 系统日志 / 服务器配置）
- **第三方只读依赖**：`D:\Workspace\OpenSource\ZLToolKit`（MIT 协议，勿修改；epoll/wepoll + 线程池 + 异步 IO，Session 模板模式）
- **环境**：Windows 优先（MVP 仅 Windows 验证），MSVC + CMake + Qt6；后续扩展到 Linux（本 map 覆盖其路径）
- **非 git 仓库**：研究产出写入 `.scratch/nexalink-server/research/`，ticket 中记上下文指针
- **技能**：grilling（已有 16 项定案，见下）、domain-modeling（术语进 CONTEXT.md 留待 spec 阶段）、research（charting 时已触发 3 个子代理）
- 已定案决策在本文件 Decisions so far 完整记录（grilling 决议的唯一载体）

## Decisions so far

- **产品定位** — 通用内核 + 仿真示例场景：内核支持任意客户端 ID、任意消息类型、可配置路由；原型仿真场景（SIM 仿真节点 / RADAR 传感器 / DISPLAY 显示终端）作为内置示例配置与演示客户端，UI 和协议有真实感但不锁死
- **MVP 边界** — 核心先行 + 只读 UI：完整内核（TCP+UDP、注册、心跳、单播/组播/广播路由、监控统计）+ 管理界面只读 3 页（总览 / 客户端 / 日志）；路由规则与服务器配置走配置文件；消息监控页与路由规则在线编辑放 MVP 后
- **进程模型** — 单进程：服务器核心引擎与 Qt 管理界面同进程，GUI 直接控制引擎生命周期；引擎做成独立库，为将来拆双进程留缝
- **UI 技术** — Qt Widgets：原型页面是表格/终端/图表密集型，QTableWidget/QPlainTextEdit/Qt Charts 直接映射；与原型页脚「Qt Widgets 可映射」标注一致
- **客户端身份** — 仅 ID 无凭据：任意合法 ID 注册（格式校验：长度/字符集），无密钥认证；仿真内网信任假设
- **会话策略** — 未注册受限 + 单 ID 单会话：未注册会话只能收发控制消息（注册/心跳），业务消息丢弃并计数；同一 ID 重复注册踢掉旧会话；UDP 同 ID 换地址视为重连
- **TCP 帧协议** — 定长 12B 头（Magic AA55 / Ver 1B / Flags 1B / MsgId 2B / Seq 4B / Len 4B，大端序）+ CRC32 附包尾覆盖头+载荷；最大包长可配（默认 8MB）；定长头利于流式解析与监控页 hex 展示
- **UDP 消息格式** — 复用同款帧头：单个 datagram = 一帧完整消息；协议统一、监控页同一解析器、应用层 CRC 弥补 UDP 16 位校验和之弱
- **路由模型** — 优先级规则表：{优先级, 消息 ID(可通配), 来源(可空), 目标列表(客户端 ID / 分组 / ALL)}，按优先级取第一条匹配；未匹配消息走配置的默认行为；Local Handler 为未来业务插件留接口（MVP 只落日志）
- **心跳与断线** — 客户端主动心跳：专用控制消息，周期 3s、超时阈值 10s（原型值）；超时 → WARN 日志（如「heartbeat delay 1820ms」）→ 达阈值断开并广播会话事件；TCP 断开经 onError 清理，UDP 由服务器超时回收
- **线程边界** — Qt 信号槽 queued connection + 引擎侧聚合限速：Session 回调（poller 线程）内 emit 信号自动投递 GUI 线程；高频流先在引擎侧聚合（统计 1s 一次、消息行限速）防 GUI 洪水；GUI→引擎用 EventPoller::async 投递回 poller 线程执行，引擎状态只在 poller 线程变更（无锁）
- **注册与分组** — 任意 ID + 分组自报校验：注册消息自报分组，组名须存在于配置的组列表否则拒绝注册；分组是路由规则「来源/目标」匹配的数据源
- **配置管理** — JSON 三文件：`server.json`（监听地址/端口/线程/心跳参数/日志）、`clients.json`（预置客户端元数据）、`routes.json`（路由规则表 + 组列表）；Qt QJsonDocument 解析；启动时加载、重启生效；服务器配置页/消息路由页在线编辑（保存经引擎 config 模块整体校验 + ConfigWriter 写回——ordered_json 键序保持 + .bak 备份 + 原子写，重启生效，ADR 0004 不做热生效）；引擎侧 validateServerConfig/validateRoutesConfig 拆出（启动与保存单一一处校验链）
- **日志架构** — ZLToolKit 异步 logger 三路输出：滚动文件（按大小/日期）、控制台、GUI 日志页（Channel → Qt 信号 queued 到 GUI 线程，日志页环形缓冲限行数 + 级别过滤 GUI 侧做）；ZLToolKit 库日志与应用日志统一进同一 logger
- **库隔离** — 直接继承 Session/TcpServer 模板 + 薄胶水层：业务逻辑集中在独立模块（Router / Registry / Stats），网络回调只做转发；ZLToolKit 类型只出现在 engine 库内部，不泄漏到 GUI；为测试边界和 CMake 结构提供依据
- **测试边界** — 单元（帧编解码/路由匹配/注册状态机纯逻辑测试）+ 集成（真 TCP/UDP 服务器 + 测试客户端跑注册/心跳/路由/断线全流程）+ 模拟客户端工具 `tx_cli`（命令行，可发任意帧/注册/心跳/模拟断线，同时服务测试和现场调试）；参考 ZLToolKit tests/ 风格
- **Linux 支持路径**（research，见 [06-linux-support](issues/06-linux-support.md)，产出 [research/linux-support.md](research/linux-support.md)）— ZLToolKit Linux 构建零硬依赖、epoll 头文件自动启用；跨平台纪律 8 条清单（路径/线程/socket/编码/大小写/Qt/编译隔离/测试）；验证时机 = MVP 验收后第一周；CI 矩阵 workflow MVP 期间写好先只跑 Windows
- **ZLToolKit 深度能力**（research，见 [05-zltoolkit-deep-dive](issues/05-zltoolkit-deep-dive.md)，产出 [research/zltoolkit-deep-dive.md](research/zltoolkit-deep-dive.md)）— 粘包组帧须业务自建（onRecv=一次读，无组帧组件）；发送默认跨线程不安全须走 poller 线程 async（印证 Q11）；enable 仅 UDP 有效、踢 TCP 用 shutdown；日志可继承 LogChannel 自定义输出；无内置连接数限制（ObjectStatistic::count() 可用）；库目标单一 ZLToolKit（BUILD_SHARED_LIBS 控制）
- **Qt 管理界面事实**（research，见 [07-qt-gui-facts](issues/07-qt-gui-facts.md)，产出 [research/qt-gui-facts.md](research/qt-gui-facts.md)）— Qt 6.8 LTS + MSVC 2022 为版本基线；**Qt Charts 是 GPL-3.0-only，闭源商用不可用，从依赖排除**——流量图自绘 QPainter（备选 Qwt LGPL 可用）；表格 QTableView+Model、日志 QPlainTextEdit+maxBlockCount；queued 需元类型注册；暗色 = Fusion + 暗色 QPalette
- **消息 ID 空间与协议版本协商**（grilling，见 [01-message-id-and-version](issues/01-message-id-and-version.md)）— 三段分区：控制 0x0001–0x0FFF / 业务 0x1000–0xEFFF / 用户 0xF000–0xFFFF；5 条控制消息（注册请求/注册应答/心跳/心跳应答/错误报告）走同一帧格式；Ver=帧协议版本单一版本号（注册拒绝 + 业务帧容错）；Seq 仅追踪不去重；Flags bit0 预留 + 忽略未知位；8 个错误码；ID 注册 = 代码内置表 + routes.json 十六进制引用；术语已录入根 CONTEXT.md
- **路由规则 schema 与匹配语义**（grilling，见 [02-route-rules-schema](issues/02-route-rules-schema.md)）— routes.json：groups 组列表 + defaultAction（drop 默认/broadcast/log）+ rules[{priority, msgId(十六进制或"*"), src(ID/组名/ANY 可空), targets(数组: ID/组名/ALL 混写)}]；首条匹配一个结果；目标集合去重固定行为；控制区 ID 硬性豁免 + 启动校验报错
- **消息监控与流量统计**（grilling，见 [03-monitoring-and-stats](issues/03-monitoring-and-stats.md)）— MVP 内：自研计数器（会话累计 + 1s 速率 + 全局聚合）、引擎处理延迟（平均+最大，与心跳 RTT 独立）、三轨推送（快照 1s / 会话事件即推 / 消息行限速 100 条/s 可配）、吞吐路由前计数含丢弃、统计仅在线断开即弃；MVP 后：报文记录环形缓冲（每会话 500 + 全局 10000）+ 全局开关 recordMessagePayload 默认关 + 预留按会话扩展，导出 CSV + hex
- **异常处理与稳定性策略**（grilling，见 [04-error-handling](issues/04-error-handling.md)）— onRecv 统一 catch 边界（丢弃+计数+WARN，ProtocolException 携错误码 5）；解析失败丢弃计数 + CRC 断开开关默认关 + 连续 10 次（可配）升级断开；Router/Stats 模块入口异常边界；GUI 保持 Qt 默认 + 命令失败反馈状态栏；启动失败分级（配置 fail-fast 对话框 / 端口冲突重试 / 初始化失败退出码 1）；不装全局兜底保留崩溃现场
- **CMake 工程结构**（grilling，见 [08-cmake-structure](issues/08-cmake-structure.md)）— 五目标：nexalink_engine 静态库（纯 C++17 不依赖 Qt，nlohmann/json 解析配置）/ nexalink_gui（Qt Widgets，无 Charts 自绘流量图）/ tx_cli / tests（ctest 单元+集成）；ZLToolKit 用 FetchContent 固定 tag + 本地路径覆盖；C++17；Presets（VS2022+Ninja）+ /MD + /W4；windeployqt 目录部署 + 配置 exe 同目录 --config-dir 覆盖

## Not yet specified

- **性能基准目标** — 原型暗示 4k msg/s 级吞吐、24ms 延迟，MVP 是否需要 benchmark 目标与压测工具（spec 阶段定）
- **最大连接数限制实施细节** — 在 TcpServer 的 onAcceptConnection 处用 ObjectStatistic::count() 检查超限即 shutdown（依据 research 05 已具备，归 spec 阶段实现细节）
- **消息监控页 MVP 后 UI 交互细节** — 滚动暂停、筛选控件形态（功能设计已在 ticket「消息监控与流量统计」定案）

## Out of scope

- **双进程 / 分布式部署** — Q3 已定单进程；拆双进程是未来独立 effort
- **正式客户端 SDK** — 只交付服务器 + 测试工具 `tx_cli`，客户端库是另一个产品
- **数据库 / 消息持久化** — MVP 无存储需求（ZLToolKit 自带 SqlPool 也不启用）
- **传输加密与增强认证** — TLS/KCP（ZLToolKit 现成模板）与密钥认证是未来独立 effort，Q5 已定无凭据
