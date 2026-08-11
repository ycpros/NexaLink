# 08 - CMake 工程结构

Type: grilling
Status: resolved
Blocked by: (none)

## Answer

7 项决策全部定案（2026-08-11，两轮 grilling 全按推荐）：

### 目录树与目标布局（五目标）

```
NexaLink/
├── CMakeLists.txt / CMakePresets.json
├── src/
│   ├── engine/            # nexalink_engine 静态库（纯 C++17，不依赖 Qt）
│   │   ├── protocol/      #   帧编解码、FrameAssembler、控制消息
│   │   ├── session/       #   ServerSession/UdpSession（ZLToolKit 子类）
│   │   ├── router/        #   规则匹配、目标展开、投递
│   │   ├── stats/         #   计数器、处理延迟、1s 快照
│   │   └── config/        #   三份 JSON 加载与校验（nlohmann/json）
│   └── gui/               # nexalink_gui 可执行（Qt Widgets）
│       ├── pages/  models/  widgets/   # 只读三页 + 自绘流量图
├── tools/tx_cli/          # tx_cli 模拟客户端（可执行）
├── tests/                 # nexalink_tests（ctest）
│   ├── unit/              #   帧编解码/路由匹配/注册状态机（纯 engine）
│   └── integration/       #   真 TCP/UDP 服务器全流程
├── third_party/           # nlohmann/json（vendored 或 FetchContent）
└── config/                # 默认三份 JSON（server/clients/routes 示例）
```

1. **目标布局**：`nexalink_engine`（STATIC，纯 C++17 不链 Qt）+ `nexalink_gui`（EXE，Qt Widgets）+ `tx_cli`（EXE）+ `nexalink_tests`（ctest 注册）+ ZLToolKit（第三方）。
2. **ZLToolKit 集成**：FetchContent 固定 tag（版本锁定）；`CMAKE_FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT` 指向本地克隆（D:\Workspace\OpenSource\ZLToolKit）跳过下载。
3. **C++ 标准**：C++17（ZLToolKit C++11+ 与 Qt6 的公约数）。
4. **构建配置**：CMake Presets（VS 2022 + Ninja，Debug/Release）；MSVC /MD 动态运行时（与 Qt 官方 MSVC 构建一致）；/W4 不开 /WX；AUTOMOC/AUTORCC 开启；`find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)`——**无 Charts**（GPL 排除，流量图自绘）。
5. **引擎 JSON**：nlohmann/json 单头（MIT 许可，vendored 到 third_party/ 或 FetchContent）——engine 严格不依赖 Qt，QJsonDocument 不用。
6. **部署**：CMake install + windeployqt（POST_BUILD）到 exe 旁目录（exe + Qt DLLs + platforms/ 插件）；三份 JSON 默认 exe 同目录 + 命令行 `--config-dir` 覆盖；tx_cli 同目录；无安装器。
7. **测试集成**：nexalink_tests 注册 ctest——单元（纯 engine 不碰网络）+ 集成（test 进程内起真 TCP/UDP 服务器 + 测试客户端，参考 ZLToolKit tests/test_tcpEchoServer.cpp 风格）；tx_cli 兼作现场调试工具；ZLToolKit 自带 tests 不启用。

### 遗留（spec 阶段）
- CI workflow（GitHub Actions matrix：Windows job 先跑，Linux job 参考 research/linux-support.md 开启）随工程落地。

## 前置事实（研究已解决，本 ticket 直接引用）

- **ZLToolKit**（见 research/zltoolkit-deep-dive.md）：库目标单一 `ZLToolKit`（BUILD_SHARED_LIBS 控制）；OpenSSL 非硬依赖；CMake 最低 3.1.3。
- **Qt**（见 research/qt-gui-facts.md）：Qt 6.8 LTS + MSVC 2022；**Qt Charts 因 GPL 许可排除**，流量图自绘 QPainter（备选 Qwt）；组件 Core/Gui/Widgets/Test。
- **Linux**（见 research/linux-support.md）：CI 矩阵 workflow MVP 期间写好先只跑 Windows。

## Question

工程从零建立，CMake 布局需定案：

1. **目标布局**：分层——`engine` 静态库（协议编解码、会话层、Router/Registry/Stats，**不依赖 Qt**）、`gui` 可执行（Qt Widgets，依赖 engine）、`tx_cli` 命令行模拟客户端工具（依赖 engine 或独立）、`tests` 测试目标（单元 + 集成）。目录结构（src/engine、src/gui、tools/tx_cli、tests/）。
2. **ZLToolKit 集成方式**：FetchContent（从 GitHub 拉取指定 tag 固定版本）vs git submodule vs 系统安装 find_package——Windows 开发环境下的取舍与版本固定策略（依赖 research 05 的构建事实）。
3. **Qt 组件**：Core/Gui/Widgets 必需；Charts 是否进入依赖（依赖 research 07 的许可结论）；AUTOMOC/AUTORCC 配置。
4. **构建配置**：MSVC 运行时（/MD 动态 vs /MT 静态）、警告级别（/W4 /WX？）、C++ 标准（C++17 足够 ZLToolKit 与 Qt6，是否需要 C++20）、编译并行（Ninja vs VS 生成器）、第三方依赖路径管理。
5. **部署**：Windows 部署形态（windeployqt 打包、目录结构、配置文件位置——与可执行同目录 vs AppData）。

解决后需要产出：完整目录树 + 顶层 CMakeLists 结构草案——/to-spec 的工程结构章节输入。
