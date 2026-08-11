# ZLToolKit 深度能力研究报告

> 研究日期：2026-08-11
> 研究对象：`D:\Workspace\OpenSource\ZLToolKit`（当前 master，只读）
> 目的：为 NexaLink 通用通信服务器（TCP+UDP、定长帧协议、心跳断线检测、消息路由）的设计决策提供源码级依据。
> 约定：文中所有 `文件:行号` 均指 `D:\Workspace\OpenSource\ZLToolKit\` 下的相对路径；结论均基于实际源码，非猜测。

---

## 0. 总体结论速览

| # | 问题 | 一句话结论 |
|---|------|-----------|
| 1 | 数据到达与粘包 | `onRecv` 一次回调 = 一次 socket 读（recvfrom 最多 128KB），**不保证消息边界**；ZLToolKit **没有** 任何组帧/粘包组件（无 FrameAssembler），定长头+长度字段的组帧必须业务层自建 |
| 2 | 定时器与超时 | Timer/doDelayTask 均为**毫秒精度**（epoll_wait 驱动，任务运行在线程循环内）；DelayTask 通过 `cancel()`（置空强引用）取消；Timer 是 doDelayTask 的周期封装，回调返回 true 则续期 |
| 3 | 日志扩展 | 自定义输出 = 继承 `LogChannel` 重写 `write()`；内置控制台、**滚动文件（按大小/天数/个数切片）**、EventChannel（NoticeCenter 广播）、syslog；支持多 logger 实例，级别按 channel 过滤 |
| 4 | NoticeCenter | `emit` 在**调用线程同步**执行全部监听回调；非 Interrupt 异常会**穿透到 emit 调用方**并中断后续回调；与 Qt 信号槽"同线程直连"语义一致，但无跨线程队列 |
| 5 | SessionMap | 全局 map 内部加锁，get/for_each_session **线程安全**；SessionHelper 构造注册/析构注销；`enable` 标志**仅 UDP 路径检查**（暂停投递），TCP 无效 |
| 6 | 连接限制 | **无内置最大连接数限制**；可用 `ObjectStatistic<T>::count()`（原子计数器）做连接/对象计数 |
| 7 | Windows 构建 | OpenSSL **非硬依赖**（ENABLE_OPENSSL 默认 ON 但 find_package 失败则静默跳过）；wepoll 由 CMake 编译进库并定义 `HAS_EPOLL`（EPOLLET 被屏蔽为水平触发）；库目标为单个 `ZLToolKit`（BUILD_SHARED_LIBS 控制动静）；CMake 最低 3.1.3 |
| 8 | 发送语义 | `send()` 内部有互斥锁保护（发送队列），**接口本身线程安全**；但 TcpServer/UdpServer 默认创建的 peer Socket 是 `enable_mutex=false`（为性能关闭锁），**默认配置下跨线程直接 send 不安全**，必须经 `session->async()` 切线程 |
| 9 | UDP 会话 | UDP 会话的 onError 仅在**显式 shutdown/safeShutdown**或**发送超时**时触发（读错误、发错误均静默丢弃）；getIdentifier 默认 `"自增序号-fd"`；UDP 会话默认**不主动超时断开**，需自己在 `onManager()` 里做（每 2 秒回调一次） |

---

## 1. 数据到达与粘包

### 结论

- `Session::onRecv(const Buffer::Ptr&)` 一次回调对应**一次 socket 读**（一次 `recvfrom()`，最多读到该线程共享读缓存的上限），**不保证是完整消息**。TCP 下它只是"本次读到的字节流"。
- ZLToolKit **不提供任何 TCP 粘包/半包组帧组件**（全仓库搜索 `FrameAssembler`/`Assembler` 无任何命中，src 与 tests 均无）。定长头 + 长度字段的组帧必须由业务层在 `onRecv` 内自建（自行拼接半包缓冲）。
- 读缓存：`SocketRecvBuffer`（BufferSock.h），**每 poller 线程共享一份**，TCP 默认容量 128KB（32 包 × 4KB 的接收块），单次 `recvfrom` 最多读到该上限。
- `onRecv` 传入的 Buffer **数据区会被复用**（下次读覆盖），不能缓存持有，需要保留必须拷贝（Socket.h 注释明示"可以重复使用内存区，不可被缓存使用"）。

### 依据

- `onRecv` 为纯虚回调：`src/Network/Socket.h:1064` `virtual void onRecv(const Buffer::Ptr &buf) = 0;`（SocketHelper 中声明，Session 继承）
- TCP 服务器接线：`src/Network/TcpServer.cpp:152-166` —— `sock->setOnRead([weak_session](const Buffer::Ptr &buf, ...) { ... strong_session->onRecv(buf); })`，即 Socket 每次读事件回调直接转发给 onRecv。
- 读循环：`src/Network/Socket.cpp:315-362` `Socket::onRead` —— `while (_enable_recv) { nread = buffer->recvFromSocket(...); ...; _on_multi_read(&buf, &addr, count); }`，每轮循环一次 `recvFromSocket`（一次 recvfrom）→ 一次回调；`setOnRead` 包装 `setOnMultiRead` 对每个 buffer 调一次单包回调：`src/Network/Socket.cpp:83-93`。
- TCP 读缓存大小：`src/Network/BufferSock.cpp:611-644` —— `kPacketCount=32, kBufferCapacity=4KB`，TCP（非 Linux UDP）走 `SocketRecvFromBuffer(packet_count * buffer_capacity)`（=128KB，BufferSock.cpp:643）；单次读实现为 `recvfrom(fd, _buffer->data(), _buffer->getCapacity()-1, ...)`（BufferSock.cpp:583）。
- 共享读缓存：`src/Poller/EventPoller.cpp:343-355` `getSharedBuffer(is_udp)`，每个 poller 线程缓存一个；Socket 挂载事件时获取：`src/Network/Socket.cpp:279`。
- Buffer 复用语义：`src/Network/Socket.h:1058` —— "@param buf 数据，可以重复使用内存区,不可被缓存使用"；实现上 `SocketRecvFromBuffer` 内部 `_buffer` 只分配一次并复用（BufferSock.cpp:578-580, 599-603）。
- 组帧能力缺失：全仓库 `Grep "FrameAssembler|Assembler"` 在 `src/` 与 `tests/` 均无命中。（注：组帧逻辑存在于上层项目 ZLMediaKit 自己的业务代码中，不属于 ZLToolKit。）

---

## 2. 定时器与超时

### 结论

- `Timer` 是 `EventPoller::doDelayTask` 的周期封装：`Timer(second, cb, poller)` 首次 `doDelayTask(second*1000, ...)`，回调返回 `true` 续期 `second` 秒，返回 `false` 停止（Timer.cpp:20-34）。
- `doDelayTask(delay_ms, task)` 返回 `DelayTask::Ptr`（`TaskCancelableImp<uint64_t(void)>`）；**取消 = 调用 `cancel()`**，实现是置空内部强引用，到期执行时发现已取消则跳过并返回默认值 0（不续期）。
- 精度：**毫秒级**。时间线基于缓存毫秒时钟（util.cpp 的 stamp 线程），epoll_wait 超时用最近的 delay 毫秒数（EventPoller.cpp:385）。所有延时任务在 poller 线程循环内执行（`flushDelayTask` 在每次 epoll 循环空闲时执行到期任务）。
- 异常语义：doDelayTask 任务抛异常 → 捕获、记日志、**不续期**（EventPoller.cpp:557-559）；但 Timer 的包装 lambda 自己 catch 并返回 `1000*second`，所以 **Timer 回调抛异常 = 下次继续执行**。
- TcpServer 的 2 秒管理机制：`start_l` 里 `_timer = std::make_shared<Timer>(2.0f, []{ onManagerSession(); return true; }, _poller)`（TcpServer.cpp:223-230），cloneFrom 同样创建（TcpServer.cpp:119-126）；UdpServer 相同（UdpServer.cpp:84-90）。
- `onManagerSession` 遍历 `_session_map` 调用每个 Session 的 `onManager()`，每轮置 `_is_on_manager=true`（TcpServer.cpp:263-281）；Session 的 `onManager` 是纯虚函数（Socket.h:1092），**必须由业务实现**，通常在其中做心跳/超时检查。

### 依据

- `src/Poller/Timer.h:19-43` —— Timer 持有 `std::weak_ptr<EventPoller::DelayTask> _tag`，析构时取消。
- `src/Poller/Timer.cpp:15-42` —— 构造：`_tag = _poller->doDelayTask((uint64_t)(second * 1000), [cb, second]() { try { if (cb()) return (uint64_t)(1000 * second); return (uint64_t)0; } catch (...) { return (uint64_t)(1000 * second); } });`；析构：`_tag.lock()->cancel()`。
- `src/Poller/EventPoller.h:175` —— `DelayTask::Ptr doDelayTask(uint64_t delay_ms, std::function<uint64_t()> task);`；`src/Poller/EventPoller.h:56` `using DelayTask = TaskCancelableImp<uint64_t(void)>;`
- `src/Poller/EventPoller.cpp:594-603` —— doDelayTask 实现（时间线 = 当前毫秒 + delay_ms，异步插入 map 刷新休眠时间）。
- `src/Poller/EventPoller.cpp:543-574` —— flushDelayTask：到期任务逐一执行，返回非 0 则按 `next_delay + now` 重新排期；异常捕获不续期。
- 取消语义：`src/Thread/TaskExecutor.h:114-116` `void cancel() { _strongTask = nullptr; }`；执行时 `_weakTask.lock()` 失败返回默认值（TaskExecutor.h:126-132）。
- 时钟：`src/Util/util.cpp:477-483` `getCurrentMillisecond`（stamp 线程缓存，毫秒粒度，434-459 行）。
- TcpServer 2 秒 Timer：`src/Network/TcpServer.cpp:223-230`（start_l）、`:119-126`（cloneFrom）；`onManagerSession` 在 `src/Network/TcpServer.cpp:263-281`。

---

## 3. 日志扩展点

### 结论

- 架构：`Logger`（持有 `std::map<std::string, LogChannel::Ptr> _channels` + 一个 `LogWriter`）→ `LogChannel::write()` 输出；默认 writer 是 `AsyncLogWriter`（独立线程 + 队列异步落盘，logger.cpp）。
- **自定义输出目标**：继承 `LogChannel`（`virtual void write(const Logger &, const LogContextPtr &) = 0;`，logger.h:279），可选用受保护的 `format()`（logger.h:297）辅助排版，然后 `Logger::add(channel)`。这正是 EventChannel/ConsoleChannel 的做法。
- 内置 channel：`ConsoleChannel`（终端，Android 输出 logcat）、`FileChannel`/`FileChannelBase`（**滚动文件**：按大小切片 `setFileMaxSize`（默认 128MB）、按天数保留 `setMaxDay`（默认 30 天）、切片数 `setFileMaxCount`（默认 30 个），logger.h:377-467 / logger.cpp:453-459）、`EventChannel`（把日志通过 NoticeCenter 广播出去，广播名 `kBroadcastLogEvent`，logger.cpp:279-284）、`SysLogChannel`（Linux/macOS）。
- 多 logger：`Logger(name)` 可创建任意多个；`getLogger()/setLogger()` 切换全局默认（logger.h:38-39），`g_defaultLogger` 可改（logger.h:523）。级别过滤按 **channel 独立**：`LogChannel::setLevel`，write 时 `if (_level > ctx->_level) return;`（logger.cpp:293）。`Logger::setLevel` 则批量设置所有 channel（logger.cpp:124-128）。
- 附加能力：重复日志压缩（相同 file/line/内容 500ms 内合并打印计数，logger.cpp:147-161）、宏 `TraceL/DebugL/InfoL/WarnL/ErrorL`、printf 风格 `PrintX`、模板风格 `LogX`（logger.h:527-561）。

### 依据

- `src/Util/logger.h:47-155` —— Logger 类（add/del/get/setLevel/write/setWriter）。
- `src/Util/logger.h:274-302` —— LogChannel 抽象基类 + format 辅助。
- `src/Util/logger.h:310-340` —— EventChannel / ConsoleChannel。
- `src/Util/logger.h:348-467` —— FileChannelBase / FileChannel（滚动与清理参数）。
- `src/Util/logger.cpp:116-122` —— `Logger::write`：有 writer 走 writer（AsyncLogWriter 异步），否则同步写 channels。
- `src/Util/logger.cpp:130-161` —— writeChannels_l / 重复日志合并逻辑。

---

## 4. NoticeCenter 线程模型

### 结论

- **`emit` 在调用线程同步执行**所有监听回调：`emitEvent` 先把监听器 map 拷贝出锁，然后在锁外逐个同步调用（NoticeCenter.h:44-66）。
- 异常影响：只有 `InterruptException`（内部类，用于中断后续回调）被捕获（捕获后 `break`）；**其他异常会穿透 `emit` 向调用方传播**，并中断剩余监听器。`emitEventSafe` 的 `safe` 仅指 `Any::get<T>` 的类型安全检查（Any 为空/类型不符时抛 `std::invalid_argument`），**不是异常隔离**。
- 与 Qt 信号槽取舍：语义等同 Qt **同线程直接连接**（DirectConnection）——同步、有序、按注册顺序（unordered_multimap，实际顺序不保证注册序）；但 Qt 对监听器异常会捕获并打印（不会中断其他槽），ZLToolKit 会中断且向发射方抛。无跨线程队列投递，业务侧需要自己 `async()` 到目标线程；也因此**没有发射者线程与接收者线程的归属概念**，线程模型比 Qt 更轻。
- 典型用法：`NOTICE_EMIT(ArgTypes, event, args...)`（NoticeCenter.h:203）走 `emitEventSafe`；监听用 `NoticeCenter::Instance().addListener(tag, event, func)`。

### 依据

- `src/Util/NoticeCenter.h:44-66` —— EventDispatcher::emitEvent：拷贝 map、锁外执行、`catch (InterruptException &) { break; }`、其余异常上抛。
- `src/Util/NoticeCenter.h:94-102` —— emitEvent（safe=false）/ emitEventSafe（safe=true）都同步。
- `src/Util/NoticeCenter.h:145-153` —— emitEvent_l 直接同步调 dispatcher。
- `src/Util/util.h:467-476` —— `Any::get<T>(safe)`：safe 只影响类型检查。
- `src/Util/NoticeCenter.h:186-203` —— NoticeHelper 模板、NOTICE_EMIT 宏。

---

## 5. SessionMap 与 SessionHelper

### 结论

- **线程安全**：`SessionMap`（全局单例）内部 `std::mutex` 保护，`get`/`for_each_session` 均可跨线程调用；存储的是 `weak_ptr<Session>`，`for_each_session` 遍历时会顺手擦除已失效条目（Server.cpp:74-85）。
- 注册/注销时机：**SessionHelper 构造时**以 `session->getIdentifier()` 为键 `add` 进全局 SessionMap（Server.cpp:23-32）；**析构时** `del`，且若 server 已死会补发 `onError(Err_other, "Server shutdown")`（Server.cpp:34-43）。TCP 的 Session 生命周期由 TcpServer 的 `_session_map`（unordered_map<SessionHelper*, ...>，TcpServer.h:127）+ 全局 SessionMap 双份维护。
- **`enable` 标志（Server.h:58）只在 UDP 路径被检查**：`emitSessionRecv` 开头 `if (!helper->enable) return;`（UdpServer.cpp:159-163），UDP 会话 onErr 时置 false（UdpServer.cpp:343）。**TCP 路径不检查 enable，不能用于暂停 TCP 投递**。它的真实用途是 UDP"延时销毁窗口期"丢弃新数据（见 Q9）。
- 备注：全局 SessionMap 注册键 = `getIdentifier()`，而 TcpServer 内部 map 的键是 SessionHelper 指针（私有），外部统一走 `SessionMap::Instance().get(id)` / `for_each_session`。

### 依据

- `src/Network/Server.h:24-52` —— SessionMap 定义（`std::mutex _mtx_session; std::unordered_map<std::string, std::weak_ptr<Session>> _map_session;`）。
- `src/Network/Server.cpp:55-85` —— add/del/get/for_each_session 全部 `lock_guard` 保护。
- `src/Network/Server.cpp:23-43` —— SessionHelper 构造注册 / 析构注销。
- `src/Network/Server.h:56-74` —— SessionHelper（`bool enable = true;` 第 58 行）。
- `src/Network/UdpServer.cpp:158-171` —— emitSessionRecv 检查 enable。
- `src/Network/TcpServer.h:127` —— TCP 服务器自身会话表。

---

## 6. 服务端连接限制

### 结论

- **TcpServer/UdpServer 没有内置最大连接数限制**（Network 目录搜索 `max_conn/MAX_CONN/limit/最大连接` 无命中）。唯一的"上限"类参数是 TCP `backlog`（默认 1024，Socket.h:387 / TcpServer.h:60）和 accept 失败时对 EMFILE/ENFILE 的 100ms 退避重试（Socket.cpp:610-637）。连接数只受 OS fd 限制。**业务若要限流，需自行在 `onAcceptConnection`/Session 构造处计数（如用 ObjectStatistic）或利用 `setOnBeforeAccept` 拦截**。
- **`ObjectStatistic<T>`（util.h:192-216）**：构造 +1、析构 -1 的原子计数模板；用法：对类型 `T` 执行一次 `StatisticImp(T)`（或在 cpp 里展开宏），然后 `ObjectStatistic<T>::count()` 查询。ZLToolKit 已在 `TcpSession`/`UdpSession`（Session.cpp:18-22）、`Socket`（Socket.cpp:26）、`TcpServer`（TcpServer.cpp:20）、`UdpServer`（UdpServer.cpp:404）上实例化——即 **`ObjectStatistic<TcpSession>::count()` 可直接当作 TCP 连接数**。业务自定义类型同样可用。

### 依据

- `src/Util/util.h:192-216` —— ObjectStatistic 模板与 StatisticImp 宏（`static std::atomic<size_t>& getCounter();`）。
- `src/Network/Session.cpp:18-30` —— `StatisticImp(TcpSession)` / `StatisticImp(UdpSession)`；Session 构造按 sockType 创建对应统计器。
- `src/Network/Socket.cpp:26` `StatisticImp(Socket)`；`src/Network/TcpServer.cpp:20`、`src/Network/UdpServer.cpp:404`。
- `src/Network/Socket.cpp:590-638` —— accept 失败 EAGAIN/EMFILE 处理（100ms doDelayTask 重试，注释明言"可能打开的文件描述符太多了"）。
- 未发现任何 max 连接配置：`src/Network/*.{h,cpp}` 全量 grep 无结果。

---

## 7. Windows 构建

### 结论

- **OpenSSL 不是硬依赖**：`option(ENABLE_OPENSSL "enable openssl" ON)`（CMakeLists.txt:14），但只有在 `find_package(OpenSSL)` 成功时才链接并定义 `ENABLE_OPENSSL` 宏（CMakeLists.txt:103-110），找不到则静默跳过、库照常编译。`ENABLE_MYSQL` 同理（113-121 行）。只有使用 `SSLBox`/`SessionWithSSL` 时才需要 OpenSSL。
- **wepoll 集成**：`option(ENABLE_WEPOLL ON)`（CMakeLists.txt:16）；Windows 且开启时：定义 `HAS_EPOLL`、把 `src/win32/` 加入 include 路径、把 `src/win32/wepoll.c` 编进库（CMakeLists.txt:89-95，glob 收集 `src/*/*.c` 含 wepoll.c）。`src/win32/sys/epoll.h` 只是 `#include "../wepoll.h"` 且 `#define EPOLLET 0`（sys/epoll.h:14-17）——**Windows 上是水平触发**（EPOLLET 被屏蔽，`toEpoll` 里 `Event_LT ? 0 : EPOLLET` 恒为 0，EventPoller.cpp:37）；`EPOLLEXCLUSIVE` 也被屏蔽（EventPoller.cpp:22-24）。EventPoller.cpp 的 `#include <sys/epoll.h>`（:20）经 include 路径命中 wepoll 包装。
- **库目标名**：当前 master 只有一个 `add_library(ZLToolKit ...)` 目标（CMakeLists.txt:133），共享/静态由 `option(BUILD_SHARED_LIBS ... ON)`（:18）决定。README.md:110 提到的 `ZLToolKit_static`/`ZLToolKit_shared` 是旧版 CMake 布局，**当前仓库不存在这两个目标**（全仓库仅根与 tests 两个 CMakeLists.txt）。
- 最小 CMake 版本：`cmake_minimum_required(VERSION 3.1.3...3.26)`（CMakeLists.txt:1）；C++11（:5）。
- Windows 编译宏（CMake 自动注入）：`WIN32_LEAN_AND_MEAN`、`MP4V2_NO_STDINT_DEFS`、`_CRT_SECURE_NO_WARNINGS`、`_WINSOCK_DEPRECATED_NO_WARNINGS`（:82），`HAS_EPOLL`（wepoll 开启时，:93），`ENABLE_OPENSSL`/`ENABLE_MYSQL`（找到时），MSVC 加 `/utf-8`（:78）；链接 `WS2_32 Iphlpapi shlwapi`（:80）；`CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON`（:76）。
- 注意：`src/win32/tailor.h` 是 gzip 遗留头，**只被 `src/win32/getopt.c` 包含**，不是 ZLToolKit 的配置头；本项目不需要手工定义任何编译宏（`HAS_EPOLL` 等由 CMake 注入）。Windows 编译报错多与源码无 BOM 的 UTF-8 有关（README.md:129-131），CMake 的 `/utf-8` 已处理。

### 依据

- `CMakeLists.txt:1-18` —— 版本、选项。
- `CMakeLists.txt:75-95` —— Windows 分支与 wepoll 集成。
- `CMakeLists.txt:102-121` —— OpenSSL/MySQL 软依赖。
- `CMakeLists.txt:129-140` —— 库目标与属性。
- `src/win32/sys/epoll.h:14-17`、`src/Poller/EventPoller.cpp:19-49` —— wepoll 头与宏屏蔽。

---

## 8. 发送语义

### 结论

- **接口本身线程安全（有锁时）**：`Socket::send(Buffer::Ptr)` → `send_l`（加 `_mtx_send_buf_waiting` 锁入一级队列，Socket.cpp:422-440）→ `flushAll`（加 `_mtx_sock_fd` 锁尝试立即写，Socket.cpp:442-465）。`Socket::createSocket(poller, enable_mutex=true)` 默认开锁（Socket.h:350）。**但从服务器侧默认配置看，peer Socket 是 `enable_mutex=false` 创建的**：TcpServer 默认 `_on_create_socket` 为 `Socket::createSocket(poller, false)`（TcpServer.cpp:89-91，onAccept 默认同样 Socket.cpp:663-666），UdpServer 默认亦然（UdpServer.cpp:383-385）；MutexWrapper 锁在 `_enable=false` 时是空操作（Socket.h:260-284）。**因此默认配置下 Session 的 send 不能从非 poller 线程直接调用**，正确姿势是 `session->async([buf]{ send(buf); })`（SocketHelper::async 切换线程，Socket.cpp:1179-1185）或 `safeShutdown`。
- **背压机制**：两级发送队列 `_send_buf_waiting`（一级，跨线程入队）/ `_send_buf_sending`（二级，批量 flush，Socket.h:841-850）——**应用层队列无字节数上限**；`isSocketBusy()` 即 `!_sendable`（内核写缓存+应用队列未清空时 false，Socket.cpp:977-979）；写满后 poller 监听可写事件（`startWriteAbleEvent`，Socket.cpp:924-930），清空回调 `onFlush`（Session 可重写 `SocketHelper::onFlush` 实现流控，Socket.cpp:467-476）。
- **发送超时/失败通知路径**：发送超时默认 10 秒（`SEND_TIME_OUT_SEC`，Socket.h:56，`setSendTimeOutSecond` 可改，Socket.cpp:973-975）；`flushAll` 检测队列最老数据超时 → `emitErr(SockException(Err_other, "socket send timeout"))`（Socket.cpp:456-464）。TCP 发送错误 → `emitErr`（触发 onError，Socket.cpp:874-877）；UDP 发送错误 → **丢弃数据仅告警**（Socket.cpp:867-873）。另有逐包发送结果回调 `setOnSendResult`（`void(const Buffer::Ptr &, bool send_success)`，BufferSock.h:56，接线 Socket.cpp:799-811），可拿到每包成功/失败。
- `emitErr` 会把 onErr 回调**投递到 poller 线程异步执行**并做异常捕获（Socket.cpp:364-386）。

### 依据

- `src/Network/Socket.cpp:404-440` —— send 入口与 send_l 入队。
- `src/Network/Socket.cpp:442-465` —— flushAll（锁、超时判定）。
- `src/Network/Socket.cpp:778-898` —— flushData 两级队列消费、EAGAIN/错误分支。
- `src/Network/Socket.cpp:1179-1185` —— SocketHelper::async 切线程。
- `src/Network/Socket.h:841-850` —— 两级队列成员。
- `src/Network/BufferSock.cpp:99-119` —— 发送完成/失败逐包回调。
- `src/Network/TcpServer.cpp:89-91`、`src/Network/Socket.cpp:663-666`、`src/Network/UdpServer.cpp:383-385` —— 默认 enable_mutex=false。

---

## 9. UDP 会话

### 结论

- **UDP 会话的 onError 触发时机很有限**：
  - 读错误：UDP socket 收到 Event_Error 被忽略（Socket.cpp:299-304 只对 TCP emitErr）；`onRead` 返回 -1 只打 WarnL（Socket.cpp:329-340）。**不触发 onError**。
  - 发送错误：UDP 发送失败丢弃数据 + WarnL，**不触发 onError**（Socket.cpp:867-873）。
  - 因此 onError 实际只由三类来源触发：① 业务主动 `shutdown(ex)`（SocketHelper::shutdown → `_sock->emitErr`，Socket.cpp:1133-1137）；② `safeShutdown`（async_first 切到 poller 线程再 shutdown，Socket.cpp:1139-1146）；③ 发送超时（flushAll 超时 → emitErr，Socket.cpp:458-463）；④ UdpServer 析构时 SessionHelper 析构补发的 "Server shutdown"（Server.cpp:34-39）。
- **peer fd 与 server fd 的处理**：UDP 每个对端创建一个独立 Socket（peer fd）：绑定与 server 相同本地端口（`bindUdpSock`）+ `bindPeerAddr`（硬 connect，UdpServer.cpp:282-283）；peer fd 收到数据先校验 `id == new_id`，不匹配则转交 server 重新派发（UdpServer.cpp:291-309）。server fd 收到数据 → `onRead_l(true, id, ...)` → `getOrCreateSession`（UdpServer.cpp:153-156, 241-253）。会话在数据到达线程与归属 poller 不一致时先切线程再投递（UdpServer.cpp:178-197）。
- **Session 的 getIdentifier 默认值**：懒生成 `to_string(++静态自增序号) + '-' + to_string(rawFD())`（Session.cpp:32-38）——**未注册/未设置自定义标识时，全局 SessionMap 的键就是这个"序号-fd"字符串**。
- **UDP 会话超时管理（onManagerSession 默认行为）**：每 2 秒（Timer 2.0f，UdpServer.cpp:84-90）拷贝会话表 → 把 `session->onManager()` 派发到每个会话所属的 poller 线程执行（UdpServer.cpp:207-239）。**框架本身不做超时断开**，`Session::onManager()` 是纯虚函数必须由业务实现（典型做法：`_alive_ticker` 超时则 `safeShutdown(Err_timeout)`）。注意：UDP 会话 onErr 后不会立即删除——`helper->enable = false` 暂停投递（UdpServer.cpp:343），3 秒后（`kUdpDelayCloseMS = 3000`，UdpServer.cpp:22）才从会话表删除（UdpServer.cpp:326-334），以抗抖。

### 依据

- `src/Network/UdpServer.cpp:153-156` —— server fd 数据入口。
- `src/Network/UdpServer.cpp:241-253` —— getOrCreateSession（快速路径 + 创建）。
- `src/Network/UdpServer.cpp:255-377` —— createSession（peer socket 创建、onRead/onErr 接线、延迟删除）。
- `src/Network/UdpServer.cpp:207-239` —— onManagerSession（拷贝 map + 按归属 poller 派发）。
- `src/Network/Session.cpp:32-38` —— getIdentifier。
- `src/Network/Socket.cpp:299-304, 329-340, 867-873` —— UDP 错误静默路径。
- `src/Network/Server.cpp:34-39` —— SessionHelper 析构补发 onError。

---

## 对设计的影响

以下按 NexaLink 服务器设计点列出"被支持 / 受限"结论：

1. **定长帧协议组帧必须自建（最大的一块自建工作）**。ZLToolKit 只给原始字节流（一次回调一次读、Buffer 复用），半包缓冲、粘包切帧、定长头解析全部要写在 `Session::onRecv` 里；建议在基类 Session 上实现"累加缓冲 + 头部长度字段解析 + 完整帧回调"的框架，各协议子类只填"帧头解析函数"。

2. **发送线程安全是个陷阱**。接口有锁（默认 createSocket 开锁），但 TcpServer/UdpServer 的 peer socket 默认 `enable_mutex=false`（性能考量）。GUI 命令通道若想从界面线程直接 `send()` 是**不保证安全**的：要么在 `setOnCreateSocket` 里改为 `Socket::createSocket(poller, true)` 换取线程安全（少量性能损失），要么统一 `session->async([buf]{ send(buf); })`。推荐后者——与 ZLToolKit 的线程模型一致（一切事件都在 poller 线程）。

3. **心跳断线检测完全可行且是标准做法**：`Timer`/`doDelayTask` 毫秒精度足够秒级心跳；每个 Session 在 `onManager()`（TCP 每 2 秒、UDP 每 2 秒回调）里做 `Ticker` 超时判定，超时 `safeShutdown(Err_timeout)`；UDP 会话不会自己断开，必须靠 onManager 踢。注意 onManager 里不要直接 `shutdown`，用 `safeShutdown`（线程安全）。

4. **日志可自定义输出到 GUI**：继承 `LogChannel` 重写 `write()` 即可把日志转发到界面线程（内部可用任意队列/回调）；或直接加一个 `EventChannel` 挂 NoticeCenter 监听。滚动文件开箱即用（大小/天数/个数）。多 logger 隔离（比如服务器核心日志与协议日志分开）也支持，但注意 `TraceL` 等宏固定走 `getLogger()` 全局单例——业务代码若用宏打印需 `setLogger` 切到自己的实例，或用 `WriteL`/自定义封装。

5. **消息路由**：全局 `SessionMap::get(id)` / `for_each_session` 线程安全，可跨线程做按标识寻址与广播；TCP 会话 ID 默认是"序号-fd"，业务应在 Session 构造时用自己协议里的设备/会话 ID 覆盖 `getIdentifier()`（它在 SessionMap 注册时被读取，见 Server.cpp:30-31，注意 `getIdentifier()` 有缓存 `_id`，首次调用后不可变——应在首个 add 前设定）。`enable` 标志不能用于 TCP 暂停，UDP 的暂停是框架自用的。

6. **连接数限制需自建**：框架不限制连接数；用 `ObjectStatistic<TcpSession>::count()`（现成的原子计数）做连接计数，在 `onAcceptConnection` 前或 Session 构造处拒连（如 `socket->emitErr` 或直接不注册）；`setOnBeforeAccept`/`setOnCreateSocket` 是拦截钩子。fd 打满时框架已有 100ms 退避自愈。

7. **NoticeCenter 可用于进程内事件总线（如日志广播、路由表变更通知）**，但监听回调在发射线程同步执行且异常会穿透——发射方要 try/catch，监听方勿抛异常；跨线程通知需自己 async。与 Qt 信号槽相比缺少"队列连接"，线程归属完全由业务管理。

8. **Windows 构建零负担**：默认 CMake 配置（wepoll ON、OpenSSL 找不到也编译过、/utf-8、导出符号）开箱可用；只需注意库目标名是 `ZLToolKit`（单目标，BUILD_SHARED_LIBS 控制），README 里的 static/shared 双目标说明已过时。

---

## 附录：主要依据文件清单

| 文件 | 主题 |
|------|------|
| `src/Network/Socket.h/.cpp` | 读事件、发送队列、锁、emitErr、accept |
| `src/Network/BufferSock.h/.cpp` | SocketRecvBuffer（读缓存）、BufferList（写批处理） |
| `src/Network/Session.h/.cpp` | Session、SessionWithSSL/KCP、getIdentifier |
| `src/Network/TcpServer.h/.cpp` | TCP 服务器、onManagerSession、2 秒 Timer |
| `src/Network/UdpServer.h/.cpp` | UDP 服务器、peer fd、enable、延迟删除 |
| `src/Network/Server.h/.cpp` | SessionMap、SessionHelper |
| `src/Poller/Timer.h/.cpp`、`src/Poller/EventPoller.h/.cpp` | 定时器、延时任务、共享读缓存、epoll/wepoll |
| `src/Thread/TaskExecutor.h` | DelayTask/TaskCancelableImp 取消语义 |
| `src/Util/logger.h/.cpp` | 日志架构、FileChannel 滚动 |
| `src/Util/NoticeCenter.h`、`src/Util/util.h` | 事件总线、ObjectStatistic、Any |
| `CMakeLists.txt`、`src/win32/*` | 构建配置、wepoll |
