# 06 - Linux 支持路径研究

Type: research
Status: resolved
Blocked by: (none)

## Answer

研究产出：`research/linux-support.md`（2026-08-11，源码基线 master @ 00f56528）。要点：

1. **ZLToolKit Linux 构建零硬依赖**：linux.yml 无任何安装步骤；OpenSSL/MySQL 均为「找到才启用」的可选项（CMakeLists.txt:102-110，`ENABLE_OPENSSL` 非致命）；epoll 由 `EventPoller.h:29-31` 对 `__linux__` 无条件自动启用，无需 CMake 配置；Windows 走 wepoll。
2. **8 条跨平台纪律清单**（设计文档必须引用）：路径走平台无关 API 并收敛到一个函数（Win=exe 目录，Linux=XDG ~/.config）；业务不 new std::thread（Linux 线程名限 16 字符）；socket 走 SockUtil 的 sockaddr_storage 抽象；UTF-8 无 BOM；大小写敏感文件系统；Qt6 组件显式 find_package；平台差异只许在薄适配层、业务零 `#ifdef _WIN32`；测试不依赖 GUI/控制台编码。
3. **验证时机**：MVP 期间按清单写码但不验证 Linux；MVP 验收后第一周做首次 Linux 构建（WSL2/Ubuntu + qt6-base-dev）；CI 矩阵 workflow 建议 MVP 期间写好、先只跑 Windows job（参考 ZLToolKit linux.yml/windows.yml 写法）。
4. **对本项目的影响**：MVP 的 CMake 结构与代码纪律按清单执行，Linux 验证成本被压到「开开关」级别。

## Question

MVP 仅 Windows 验证，但代码须为 Linux 扩展留好路径。确认事实（读源码 + 官方文档）：

1. **ZLToolKit 在 Linux 的构建**：`.github/workflows/linux.yml` 的依赖安装清单（openssl-dev？其他 lib）、CMake 配置差异（epoll 自动启用）、与 Windows 构建的差异点。
2. **本项目代码的可移植注意点**：ZLToolKit 已抽象 epoll/wepoll，业务层还需要注意什么——文件路径（Windows `\\` vs Linux `/`）、线程 API（ZLToolKit 自带线程池，不直接用 std::thread 命名？）、socket 类型（sockaddr 长度）、字符编码、大小写敏感文件系统；Qt 侧的跨平台注意点（QSettings 路径等，MVP 用 JSON 文件——注意 Windows/Linux 配置文件路径约定）。
3. **验证时机建议**：Linux 构建验证放在 MVP 后哪个阶段（第二版？）、是否需要 CI（GitHub Actions 双平台矩阵）的初期准备。
4. **构建脚本**：ZLToolKit 自带的 build_for_linux.sh 内容与 CMake 流程。

产出：`research/linux-support.md`，列出跨平台纪律清单（写代码时的约束列表）——/to-spec 的平台章节输入。
