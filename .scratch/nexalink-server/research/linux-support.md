# Linux 支持路径研究 — ZLToolKit 构建事实 + 跨平台纪律清单

Type: research
Status: resolved
Ticket: `.scratch/nexalink-server/issues/06-linux-support.md`
日期：2026-08-11
本地源码基线：`D:\Workspace\OpenSource\ZLToolKit`（master @ 00f56528）

---

## ① ZLToolKit 在 Linux 的构建事实

### 1.1 CI 依赖安装清单（linux.yml 实际装了什么：什么都没装）

`.github/workflows/linux.yml` 完整流程只有 4 步：checkout → `cmake -E make_directory build` → `cmake $GITHUB_WORKSPACE -DCMAKE_BUILD_TYPE=Release`（-S/-B 老写法）→ `cmake --build . -j $(nproc)` → `ctest`。**没有任何 apt-get / 依赖安装步骤**。ubuntu-latest 镜像自带 gcc/cmake；OpenSSL 即使缺失也只是不启用 SSLBox（见 1.3），所以空依赖也能编译通过——这本身就是「openssl 非必需」的实证。

官方历史构建脚本 `build_for_linux.sh`（本地 4.0 分支留存；**master 已删除该文件但 README 仍引用 `./build_for_linux.sh`，属文档滞后，以 linux.yml 为准**）内容为：

```bash
sudo apt-get install cmake
sudo apt-get install libmysqlclient-dev
sudo apt-get install libssl-dev
mkdir -p linux_build && ln -s ./linux_build ./build && cd linux_build
cmake .. && make -j4 && sudo make install
```

即官方口径 Linux 依赖为：`cmake` + `libssl-dev` + `libmysqlclient-dev`（后两者均为可选，见下）。

README.md「编译(Linux)」章节：环境 Ubuntu16.04 + gcc5.4（最低 gcc4.7）+ cmake 3.5.1。

### 1.2 CMake 配置与 Windows 的差异（`CMakeLists.txt`，仓库根）

| 方面 | Linux | Windows |
|---|---|---|
| epoll | **头文件自动启用**（见 1.3），与 CMake 无关 | 仅当 `ENABLE_WEPOLL=ON`（默认）时由 CMake 定义 `HAS_EPOLL`、加入 `src/win32/` include 路径并编译 wepoll.c（epoll→IOCP 适配）；关掉则退化为 select |
| getopt | 排除 `src/win32/getopt.c`，用系统 getopt（`list(FILTER SRC_LIST EXCLUDE REGEX "getopt.c$")`） | 用 `src/win32/getopt.c` |
| 链接库 | 无系统库硬链接 | WS2_32、Iphlpapi、shlwapi；`CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON` |
| 编译宏 | 全局 `-D_GNU_SOURCE`；探测 `sendmmsg/recvmmsg/mmsghdr`（`check_symbol_exists`）→ 定义 `HAVE_SENDMMSG_API`/`HAVE_RECVMMSG_API`/`HAVE_MMSG_HDR`（UDP 批量收发，`src/Network/BufferSock.cpp` 引用，Windows 上无这些宏） | MSVC `/utf-8`；`WIN32_LEAN_AND_MEAN`、`_CRT_SECURE_NO_WARNINGS` 等 |
| 编译选项 | `-Wno-comment` `-Wno-deprecated-declarations` | — |
| 平台源文件 | 排除 `.mm`（仅 macOS） | 无 |

README「网络 IO 适配」表：多路复用 Linux(Android)=epoll/select、Windows=wepoll(IOCP)/select、macOS=iOS=kqueue/select；udp 发送 Linux=recvmmsg/sendmmsg、Windows=recvfrom/WSASend；tcp Linux=recvfrom/sendmsg。**差异全部被库内抽象，业务代码无感知。**

### 1.3 epoll 何时启用（`src/Poller/EventPoller.h` 第 29-31 行）

```cpp
#if defined(__linux__) || defined(__linux)
#define HAS_EPOLL
#endif //__linux__
```

**只要在 Linux 编译，HAS_EPOLL 就被头文件无条件定义**（无论 CMake 是否传入）；Windows 则由 CMake 在 ENABLE_WEPOLL 时定义同一宏。HAS_EPOLL 时 `EventPoller.cpp` include `<sys/epoll.h>`（Windows 上 wepoll 提供兼容头），`EPOLLEXCLUSIVE` 未定义时兜底为 0，`toEpoll/toPoller` 做事件位映射，Windows 上 `close_event` 走 `epoll_close`。若 HAS_EPOLL 与 HAS_KQUEUE 均未定义（如 Windows 关 wepoll），则退化为 `SelectWrap` 轮询。工程结论：**epoll 在 Linux 是默认且唯一的正规路径，无需任何配置。**

### 1.4 openssl 是否必须（`CMakeLists.txt` 第 102-110 行）

```cmake
option(ENABLE_OPENSSL "enable openssl" ON)
if (ENABLE_OPENSSL)
    find_package(OpenSSL)
    if (OPENSSL_FOUND)
        ... 设置链接与宏 ENABLE_OPENSSL ...
    endif ()
endif ()
```

`find_package(OpenSSL)` 失败**不是错误**，只是不链接、不定义 `ENABLE_OPENSSL`。该宏只 gate `src/Util/SSLBox.cpp`（TLS 黑盒，第 15/23 行 `#if defined(ENABLE_OPENSSL)`），未启用时 SSLBox 打印警告并整体禁用。MySQL 同理（`ENABLE_MYSQL` 默认 ON 但非致命，且依赖 `cmake/FindMYSQL.cmake` 自定义模块）。**结论：openssl 不是 ZLToolKit 的编译硬依赖**；本项目 MVP 无 TLS 需求，Linux 上可 `-DENABLE_OPENSSL=OFF`（默认开着也不影响，找不到就静默跳过）。Windows 侧 openssl 需要手动装（windows.yml 用 vcpkg `x64-windows-static` + `lukka/run-vcpkg` 装 openssl）。

### 1.5 其他佐证

- `src/win32/` 目录 = wepoll.c/h + getopt.c/h + tailor.h + LICENSE + README，纯 Windows 专属；`tailor.h` 是 zlib 系的目标适配头（MSDOS/OS2/WIN32 遗留宏，定义 `PATH_SEP2 '\\'` 等），**仅 Windows 参与编译**，Linux 构建完全不触碰。
- 线程命名（`src/Util/util.cpp:533` `setThreadName`）：Linux/Mingw → `pthread_setname_np`（**截断到 16 字符**）；macOS → 32 字符；MSVC → `SetThreadDescription`（Win10 1607+，动态获取，降级用调试器异常协议）；其余平台 thread_local 兜底。`ThreadPool`（`src/Thread/ThreadPool.h:32-47`）构造时自动为线程命名（"thread pool N"）并设置优先级与 CPU 亲和性（`set_affinity` 默认 true）；`EventPoller` 也有名字（`getThreadName()`）。
- sockaddr 抽象（`src/Network/sockutil.h`）：Windows 无 `socklen_t` 时 `#define socklen_t int`（第 38-44 行）；`SockUtil` 全部接口使用 `sockaddr_storage`（`make_sockaddr`、`get_sock_len`、`is_same_addr`、`inet_ntoa`/`inet_port`），IPv4/IPv6 统一处理。业务代码不应触碰裸 `sockaddr_in`。

---

## ② 跨平台纪律清单（编写代码时必须遵守的约束列表）

供设计文档引用。违反任一条 = 为 Linux 扩展欠技术债。

1. **路径一律平台无关 API 构造**：禁止手写 `\\` 或拼接字符串路径。用 `QDir::separator()` / `QDir::cleanPath` / `QFileInfo`（Qt 侧），或 `std::filesystem::path`（引擎纯 C++ 侧）。配置/日志目录解析收敛到**一个函数**（如 `appConfigDir()`），按平台分支默认值：Windows = exe 目录（`QCoreApplication::applicationDirPath()`）或 `%APPDATA%`；Linux = `~/.config/<app>/`（XDG，用户级）、`/etc/<app>/`（系统级，需 root 写入权限的注意点）或 `~/.local/share/`（数据）。三个 JSON 配置（server.json/clients.json/routes.json）的路径只允许经此函数 + 命令行覆盖。
2. **业务代码不直接 new std::thread**：统一用 ZLToolKit 的 `ThreadPool`（自动命名/优先级/亲和性）或 `EventPoller::async` 投递（GUI→引擎投递已是定案）；确实需要自建线程时用 `toolkit::setThreadName()` 命名——**Linux 上名字会被截断到 16 字符**，命名规划按短名设计。禁止用 `Sleep()`（Windows）这类 API，用标准库或 ZLToolKit 定时器。
3. **socket 操作走 SockUtil 封装**：不直接操作 `sockaddr_in`/长度/`in_addr` 字节序；用 `SockUtil::make_sockaddr` / `get_sock_len` / `inet_ntoa` 等（内部 `sockaddr_storage`，IPv4/IPv6 通吃）。监听地址配置（server.json）允许 IPv6 字面量（如 `::`），代码不假设 `AF_INET`；`socklen_t` 在 Windows 由库已兜底，业务层不必处理。
4. **编码纪律**：源码文件一律 UTF-8（MSVC 侧 CMake 已带 `/utf-8`）；不依赖 Windows 控制台代码页（GBK）；日志与配置内容统一 UTF-8；**JSON 配置文件写 UTF-8 无 BOM**（Linux 解析器对 BOM 敏感）；不得把中文或任意字节序列塞进文件名/客户端 ID 等被文件系统或协议使用的字符串。
5. **大小写敏感文件系统**：Linux 文件名/路径大小写敏感——资源文件名、配置键名、ID 比较、路由表匹配一律视为大小写敏感且代码内保持一致；不得在 Windows 上养成「大小写不敏感」依赖。同时避免 Windows 非法字符（`\ / : * ? " < > |`）与保留名（CON、NUL、COM1…）进文件名，路径生成处统一过滤/校验。
6. **Qt 侧约束**：`find_package(Qt6 REQUIRED COMPONENTS ...)` 显式列全组件（Core/Gui/Widgets/Charts/Test），不依赖 qmake 路径探测；MVP 用 JSON 配置文件而非 QSettings，规避 QSettings 在 Linux(INI in ~/.config) 与 Windows(注册表/INI) 的路径差异；UI 布局不假设字体与 DPI 默认值和 Windows 一致（Linux 常见 96dpi + 不同字体族），表格列宽/对话框尺寸留自适应。
7. **编译期隔离**：engine 库公共代码不包含 `windows.h` 及 MSVC 专属 API（`strcpy_s`/`_snprintf`/`__declspec` 仅限导出宏）；错误信息不用 Windows errno 语义，用 ZLToolKit 的 `get_uv_errmsg()` 等封装；平台差异只允许出现在薄适配层（如 util_win.cpp / util_linux.cpp），业务模块零 `#ifdef _WIN32`。
8. **测试可移植**：`tx_cli` 与集成测试不得依赖 GUI 或 Windows 控制台编码；断言不比较含平台路径分隔符/时间格式的原始字符串（统一经 Qt 或标准库格式化后比较）。CI 中 Windows/Linux 双平台都跑（见 ③）。

---

## ③ 验证时机与 CI 建议

### 3.1 验证时机

- **MVP（Windows 完整验证）期间**：不安排 Linux 构建验证；但 ② 清单从第一天开始执行（成本趋近零，属于写码习惯）。每合入一个大模块做一次清单人工复核（路径/线程/socket/编码四条是重灾区）。
- **MVP 验收后、Linux 适配版（第二版）的第一周**：做首次 Linux 构建验证。范围建议：WSL2 Ubuntu（22.04+）或原生 Ubuntu → `apt install cmake g++ libssl-dev qt6-base-dev`（若用 Qt Charts 加 `qt6-charts-dev`；Qt 组件按 ②-6 的 find_package 清单配全）→ 构建 engine 库 + `tx_cli` + GUI。预期问题面集中在：Qt 显示/字体渲染、配置文件默认路径、个别遗漏的路径拼接——三者都是小改动。
- **验收标准**：engine 库 + tx_cli 零源码改动编译通过（至多 CMake 微调）；集成测试（真 TCP/UDP 注册/心跳/路由/断线）双平台通过；GUI 能启动并完成只读三页展示。

### 3.2 CI 建议：MVP 期间就写好 workflow 文件，先只跑 Windows

- **推荐做法**：MVP 期间就把 GitHub Actions 双平台矩阵的 workflow 写好（YAML 是声明式的，写好后只勾 Linux job 与否即可），Linux job 从 MVP 验收后开启。这样平台矩阵是「打开开关」而非「补功课」，且 workflow 本身在 MVP 期间就持续验证、不会年久失修。
- **写法直接参考 ZLToolKit 两份 workflow**：
  - Linux job（参考 `.github/workflows/linux.yml`）：`runs-on: ubuntu-latest`，`shell: bash`，`cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j $(nproc) && ctest`。ZLToolKit 的做法是零 apt 依赖；本项目因 Qt6 需要加一步 `sudo apt-get update && sudo apt-get install -y qt6-base-dev`（+ charts/test 组件包）。
  - Windows job（参考 `.github/workflows/windows.yml`）：`runs-on: windows-2022`，Qt 用 aqtinstall 安装指定版本，ZLToolKit 侧如需要 openssl 用 vcpkg（`x64-windows-static` triplet，`lukka/run-vcpkg` 写法照抄）。
- **注意**：ZLToolKit 的 windows.yml 是单独文件、linux.yml 单独文件（非 matrix 语法）；若要一次构建两平台，也可用 `strategy.matrix: { os: [ubuntu-latest, windows-2022] }` 单文件实现——参考其注释「You can convert this to a matrix build」。建议我们直接上 matrix 单文件，依赖安装步骤用 `if: runner.os == 'Linux'` / `'Windows'` 分支。
- **CI 附加价值**：Linux job 天然是最便宜的「跨平台纪律」检查器——清单 ② 的任何违规（路径分隔符、大小写、编码、线程 API）都会在编译/测试期暴露，比事后 review 可靠。

---

## 附：结论速览

1. ZLToolKit Linux 构建零系统依赖（linux.yml 无安装步骤）；官方历史脚本装 cmake + libssl-dev + libmysqlclient-dev，但 openssl/mysql 均为「找到才启用」的可选项，**openssl 不是编译必需**。
2. **Linux 上 epoll 由 `EventPoller.h` 头文件对 `__linux__` 自动启用，无需任何 CMake 配置**；Windows 走 wepoll（CMake 定义 HAS_EPOLL），关 wepoll 退化为 select。差异全部被库内抽象。
3. 跨平台注意点集中在业务代码：路径 API、线程（用 ZLToolKit 线程池、Linux 命名限 16 字符）、sockaddr_storage 抽象、UTF-8 编码、大小写敏感文件系统、Qt6 组件显式声明——清单见 ②。
4. 验证时机：MVP 验收后第一周做首次 Linux 构建（WSL2/Ubuntu + qt6-base-dev）；CI 矩阵 workflow 建议 MVP 期间写好、先只跑 Windows，Linux job 在 MVP 后开启。
