# 16 — 端到端演示路径：模拟客户端工具

**What to build:** 让任何人都能用命令行模拟客户端完成与服务器的完整交互。交付：模拟客户端工具全功能——连接（TCP/UDP）、注册（ID+分组+类型）、心跳、发送任意帧（十六进制或按消息 ID）、模拟断开、发送解析失败帧（坏帧）；工具与引擎的端到端链路（工具 → 真实服务器 → 路由 → 工具收到目标消息）。本片完成后：不打开任何界面即可演示「两个模拟客户端经服务器路由互通消息」的完整场景。

**Blocked by:** 14 — 统计与引擎公共 API、15 — 配置收尾

**Status:** done

- [x] 工具可连接 TCP/UDP 服务器并注册（自定义 ID/分组/类型），收到注册应答
- [x] 工具可周期发送心跳并显示心跳应答
- [x] 工具可发送指定消息 ID 的业务消息（含目标语义验证——经路由后其他工具实例可收到）
- [x] 工具可发送十六进制原始帧（覆盖任意字节场景）
- [x] 工具可模拟断线与发送坏帧（解析失败帧），服务器按 spec 行为处理
- [x] 端到端演示场景可用（两个工具实例互通消息），操作说明在工具帮助输出中
- [x] 工具不依赖 GUI/控制台特定编码（跨平台纪律）
- [x] 集成测试套件（09–15 累积）全部通过

## Comments

- 2026-08-12：已实施（/implement）。验收 8 项全部通过：Debug 全量 182 用例 0 失败（单元 125 回归 + 集成 57，其中新增 TxCliIntegrationTest 7 项——TCP/UDP 注册心跳、双向路由、双工具实例互通、原始帧、坏帧计数、用法错误退出码）+ Release ctest 通过；本工程代码 /W4 零警告。交付：`tools/tx_cli/TxCliClient.{h,cpp}`（客户端外观：ZLToolKit TcpClient/UdpClient + 引擎协议编解码复用——FrameCodec/ControlMessages/MessageRegistry 单一来源不漂移；TCP 组帧复用 FrameAssembler，UDP 单 datagram 即一帧；控制消息解码显示：注册应答结果码/心跳应答 RTT/错误报告）；`tools/tx_cli/main.cpp`（命令行解析与动作序列编排：--tcp/--udp/--register/--heartbeat [N]/--send/--send-raw/--bad-frame/--disconnect/--timeout；帮助输出含端到端演示操作说明；退出码 0 成功/1 运行错误/2 用法错误）；`tests/integration/TxCliIntegrationTest.{h,cpp}`（QProcess 拉真实工具进程端到端）。
- **裁定记录（对 spec/ticket 的最小必要实现决策，均记录不漂移）**：
  1. **工具链接 nexalink_engine 静态库**：复用协议编解码（协议单一来源），网络层用 ZLToolKit 客户端（引擎 PUBLIC 链接传播）；输出全英文 ASCII（跨平台纪律：不依赖控制台特定编码——Windows GBK 代码页下中文乱码，服务器返回的描述为 UTF-8 原样透传，帮助提示 chcp 65001）。
  2. **心跳周期固定 3s**：工具是通用客户端不解析服务器配置，取 spec 默认心跳周期值；服务器可配周期时（如集成测试 1s/4s 加速）工具周期不变，应答缺失由提示行暴露（warn: N of N heartbeat acks missing），不改变退出码。
  3. **--heartbeat 缺省无限**：N 缺省 = 无限循环（直到断开/--timeout/Ctrl+C，均为预期退出非错误）；N 指定 = 发满 N 次即止。
  4. **消息 ID 支持内置名称**（PositionUpdate 等，大小写不敏感）：工具内建名称→ID 反向表，与 MessageRegistry 的 ID→名称表同步维护（11 项小表；注释声明同步义务）。
  5. **测试进程定位 tx_cli**：不注入编译宏（Windows 下 $<TARGET_FILE> 反斜杠路径进 C++ 字符串字面量被转义破坏），运行时探测 build 树相对路径 + 环境变量 NEXALINK_TX_CLI_EXE 覆盖。
- **调试记录（关键根因，防回归）**：
  1. **UDP 客户端网卡适配器**：ZLToolKit UdpClient 默认 `_net_adapter="::"`（IPv6 通配绑定），对 IPv4 目标发送 EAFNOSUPPORT——Socket::send 入队返回成功但 flushData 才报 "bad address" 丢弃数据（工具打印 sent 而服务器收不到）。修复：按对端地址家族选适配器（host 含 ':' → "::"，否则 "0.0.0.0"）。
  2. **ZLToolKit Logger 多线程安全**：无 writer 时同步写 channels 且无锁，多 poller 线程并发打日志竞争共享状态崩溃（exit 3）。工具须先 setWriter(AsyncLogWriter)（集成测试同先例）。
  3. **enable_shared_from_this 构造期限制**：构造函数内 shared_from_this() 抛 bad_weak_ptr（Debug CRT abort 弹窗挂起）——内部会话创建推迟到 start()。
  4. **测试断言格式**：工具打印行 "recv 0x0004 HeartbeatAck..."（帧 ID 与名称相邻）——断言子串须避开帧 ID 前缀；载荷以十六进制显示（hex=41414242）非原始字节。
- **挂账**：GUI 的 `--config-dir` 接线（Engine::start(configDir)）随 ticket 17；示例配置默认端口（9000/9001）的完整演示场景（起 GUI + 双工具实例）待 GUI 接线后手动验收，工具侧链路已由集成测试覆盖。
