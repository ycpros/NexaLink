# 05 - ZLToolKit 深度能力研究

Type: research
Status: resolved
Blocked by: (none)

## Answer

研究产出：`research/zltoolkit-deep-dive.md`（2026-08-11）。对设计有直接影响的结论：

1. **粘包组帧必须业务自建**：onRecv 一次回调 = 一次 recvfrom（TCP 读缓存上限 128KB），ZLToolKit 全仓库无组帧组件；定长 12B 头 + Len 字段的 FrameAssembler 是业务层必备模块。Buffer 数据区复用，**不可缓存 Buffer 指针**，组帧器须拷贝数据。
2. **发送线程安全（重要修正）**：TcpServer/UdpServer 默认 peer Socket 为 `enable_mutex=false`（TcpServer.cpp:90）——默认配置下跨线程直接 send 不安全。Q11 已定的「GUI→引擎走 EventPoller::async 投递到 poller 线程」因此是**正确且必要**的；发送一律在 poller 线程内执行。背压：两级无上限队列 + isSocketBusy + 10s 发送超时 emitErr + 逐包 SendResult 回调。
3. **踢会话**：`SessionHelper::enable` **仅 UDP 路径检查（UdpServer.cpp:159），TCP 无效**——踢 TCP 会话须用 shutdown()；UDP 会话不自动超时断开，onManager 每 2s 由业务自行踢人（与 Q10「UDP 服务器超时回收」一致）。UDP onError 仅显式 shutdown/发送超时触发，读错误静默。
4. **日志扩展点**：自定义输出继承 `LogChannel` 重写 `write()`（logger.h:279）；内置滚动文件（默认 128MB/30 天/30 切片）、console；多 logger 实例、级别按 channel 过滤——Q14 的「GUI 通道」完全可行。
5. **定时器**：Timer/doDelayTask 毫秒精度；取消 = `DelayTask::cancel()`（TaskExecutor.h:114）；TcpServer 用 `Timer(2.0f)` 驱动 onManagerSession——心跳 3s/10s 检测可直接挂在 onManager 或自建 doDelayTask 滚动窗口。
6. **连接限制**：无内置最大连接数；`ObjectStatistic<TcpSession>::count()` 现成可用（Session.cpp:18-22）——fog 中「最大连接数限制实施」据此可定：onAcceptConnection 处检查计数超限即 shutdown。
7. **Windows 构建**：OpenSSL 非硬依赖（ENABLE_OPENSSL find_package 失败静默跳过）；库目标为**单个 `ZLToolKit`**（BUILD_SHARED_LIBS 控制），README 的 static/shared 双目标说法已过时；CMake 最低 3.1.3。
8. **NoticeCenter**：emit 在调用线程同步执行回调、异常穿透——不宜承载跨线程事件通道，Qt 信号槽仍是 GUI 通道首选（Q11 不变）。

## Question

确认 ZLToolKit 中与本次设计直接相关的实现能力（读源码，事实问题）：

1. **数据到达与粘包**：`Session::onRecv(Buffer::Ptr)` 的一次回调是「一次 socket 读」还是可配置包长？ZLToolKit 是否提供 TCP 粘包/半包处理（FrameAssembler 类？`SocketRecvBuffer`？），还是业务层必须自建组帧器（按定长 12B 头 + Len 字段自行拼帧）？`Socket` 的读缓存与最大读入量配置项。
2. **定时器与超时**：`Timer` 与 `EventPoller::doDelayTask` 的精度、取消语义（返回的 DelayTask 如何 cancel）、onManager 每 2s 调用与心跳 3s/10s 检测的配合方式。
3. **日志扩展点**：`logger.h` 的 Channel 机制——能否自定义输出目标（如转发到 Qt 信号）？滚动文件日志（按大小/日期）现成能力？日志级别过滤与多 logger 实例。
4. **NoticeCenter 线程模型**：广播的线程语义（发送线程执行监听回调？）、回调异常的影响、与 Qt 信号槽的取舍。
5. **SessionMap**：`get/for_each_session` 的线程安全性；Session 注册与注销的时机（SessionHelper 构造/析构）；enable 标志的用途（能否用于踢会话/暂停投递）。
6. **服务端连接限制**：TcpServer/UdpServer 是否有内置最大连接数限制？`ObjectStatistic` 是否可用于连接计数？超限拒绝的实现位置（onAcceptConnection？）。
7. **Windows 构建**：CMakeLists.txt 的编译选项与依赖（OpenSSL 是否为必需？ENABLE 开关列表）、wepoll 集成方式、静态/动态库目标名（ZLToolKit_static / ZLToolKit_shared）、最小 CMake 版本要求。
8. **发送语义**：`send(Buffer::Ptr)` 的线程安全性（任意线程调用 vs 仅 poller 线程）、背压/发送队列上限（BufferSock）、发送失败的通知路径。
9. **UDP 会话的 onError**：UDP 会话无连接语义下 onError 何时触发；Session 的 identifier 默认值（未注册时 SessionMap 中的键）。

产出：`research/zltoolkit-deep-dive.md`，按以上 9 点给出带源码行号引用的结论。阻塞「CMake 工程结构」ticket。
