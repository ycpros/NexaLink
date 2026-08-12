# 12 — 会话层接入 ZLToolKit

**What to build:** 让服务器真正监听网络并运行身份与心跳协议。交付：基于 ZLToolKit 会话模板的会话子类（TCP/UDP 双协议）；服务器启动——监听地址/端口/工作线程数/最大连接数限制（超限即断开，错误码 4）；server.json 加载与校验（监听参数/心跳周期 3s/断线阈值 10s/最大包长/CRC 断开开关/解析失败升级阈值）；心跳检测——超时先 WARN 再达阈值断开并产生会话事件，UDP 会话超时由服务器主动回收；发送纪律——所有发送在 poller 线程执行，引擎外命令经事件循环投递；异常纪律——onRecv 统一捕获边界（解析/路由异常丢弃+计数+WARN 不向上抛）、解析失败连续 N 次升级断开。本片完成后：真实 TCP/UDP 客户端可注册、心跳、收到应答，超时与拒绝行为由集成测试覆盖。

**Blocked by:** 11 — 控制消息与注册状态机

**Status:** done

- [x] 集成测试：真实 TCP 客户端连接→注册成功→收到注册应答
- [x] 集成测试：真实 UDP 客户端注册与收发成功
- [x] 心跳：3s 周期内心跳正常存活；超时先 WARN 再达 10s 阈值断开，会话事件序列正确
- [x] UDP 会话心跳超时被服务器主动回收
- [x] 未注册会话发业务消息：被拒 + 错误码 6 + 计数，不断开
- [x] 同 ID 重复注册：新会话顶替旧会话（TCP 旧连接被断开）
- [x] 最大连接数：超限新连接被拒绝（错误码 4），存量会话不受影响
- [x] 连续 N 次解析失败（默认 10）升级断开会话；成功一帧清零
- [x] CRC 失败断开开关（默认关）行为正确
- [x] 跨线程命令（如断开会话）经事件循环投递后生效，无数据竞争
- [x] server.json 非法（缺字段/类型错/端口冲突）启动失败并给出结构化错误

## Comments

- 2026-08-12：已实施（/implement）。验收 12 项全部通过：ninja Debug/Release 双配置构建（/W4 本工程代码零警告）+ ctest 全绿（单元 88 用例回归 + 集成测试 15 用例，其中 12 项验收全覆盖）。交付：`config/ServerConfig.{h,cpp}`（server.json 加载校验：本片 10 字段必填 + 类型 + 范围，结构化 ConfigFieldError；routes.json 最小加载仅 groups——defaultAction/rules 归 ticket 13/15）、`session/ServerSession.{h,cpp}`（ServerTcpSession/UdpSession 继承 toolkit::Session；SessionContext 共享上下文；EventDispatcher 事件分发；心跳滚动检测 onManager 2s WARN 限频 + doDelayTask 精确窗口 + 兜底双路径；解析失败升级断开；CRC 开关；超限拒连错误码 4）、`engine.{h,cpp}` 扩展（Engine 公共 API：start/stop 幂等/事件订阅/按 ID 断开会话/结构化启动错误）、`tests/integration/SessionLayerIntegrationTest.{h,cpp}`（真实 TCP/UDP 客户端全流程）。已过 /code-review：标准轴 3 处硬性违规（测试类成员注释、Engine 构造/析构注释、backlog 魔数）已修；规格轴 2 个真实缺陷已修（onManager 先 WARN 后断开保证可观测顺序——原先断后告在扫描相位落后时 WARN 被跳过实测余量仅 13ms；TCP onRecv 改帧级异常边界——原整窗 try/catch 吞掉异常后的剩余帧且不计数）+ 1 个范围膨胀已移除（Registered 会话事件——spec 仅连接/断开/心跳超时三态，注册成功由注册应答体现）。
- **裁定记录（对 ticket 11 与 spec 的最小必要调整）**：
  1. **SessionRegistry 加互斥锁**（ticket 11 曾写「非线程安全」）：spec 会话层要求 workerThreads 可配 → 多 poller 线程并发注册/断开/查询；ZLToolKit 自身 SessionMap 同样加锁（research 5 节）。clientIdOf 改返回拷贝避免锁外悬垂视图。
  2. **Debug 构建 /MDd**（spec 写 /MD）：Qt 官方 Debug DLL 用 /MDd（Debug CRT），跨 DLL 边界传递 std::string（QString::toStdString 等）时 CRT/STL 必须匹配——/MD + Qt Debug DLL 混合导致 Debug 下 toStdString 返回空并随机崩溃（集成测试定位，Release 正常）。经 generator expression 按配置选运行时，Release 仍 /MD。
  3. **最大连接数计数实例化**：ObjectStatistic 仅有特化定义（StatisticImp）而无对象成员时 count() 恒 0——ServerTcpSession/UdpSession 各持有计数成员（ZLToolKit 惯例，research 6 节）。
  4. **超限拒连延迟断开**：attachContext 在 TcpServer/UdpServer 的 setOnErr 挂接之前执行，立即 safeShutdown 时 emitErr 的 async（may_sync 默认 true）同步触发 onErr（_on_err 仍是默认回调）→ onError 不触发、socket 半关闭挂起——延迟到 poller 下一轮（doDelayTask 1ms）断开。
  5. **UDP 会话回收后 3s 抗抖窗口**：onError 后 enable=false 暂停投递 + kUdpDelayCloseMS(3s) 延迟删除（research 9 节），窗口内数据被丢弃——集成测试「回收后重建会话」须等窗口过完（qWait 3200）再发。
  6. **ProtocolException 计入升级断开计数**（规格轴判范围膨胀，保留并记录）：spec 升级计数仅列魔数/CRC/长度三类，但载荷格式错持续发送同为坏客户端占坑（user story 25 意图一致），与三类同级计数；CRC 开关关时 CRC 失败不参与升级（无线干扰容错）。
  7. **错误码 7 不接线回包**（规格轴 a1 项，驳回）：bad_alloc 下回错误报告需再分配内存大概率二次失败；实现按「丢弃 + 计数 + WARN 不断开」处理并注释说明。
  8. **server.json 字段全必填**（默认值成死代码，规格轴 a2 项，保留）：验收 11 明确「缺字段启动失败」；测试用加速版心跳参数（1s/4s）参数化验收的 3s/10s 语义，默认参数行为一致。
  9. **组列表最小加载**：routes.json 仅顶层 groups（注册校验硬依赖）；defaultAction/rules 的 schema 校验随 ticket 13/15。
- **挂账（ticket 13/14/15）**：业务消息路由（ticket 13，当前已注册业务消息占位丢弃）；统计层三轨推送中的统计快照/消息行（ticket 14，会话级计数已就位待导出）；消息行限速/recordMessagePayload/log 段校验（ticket 15）；server.json 其余字段默认值语义校验。
