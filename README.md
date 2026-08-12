# NexaLink

基于 ZLToolKit 的通用通信服务器（TCP/UDP 二进制消息路由）与 Qt Widgets 单进程管理控制台。
内核通用，内置仿真场景（仿真节点/传感器/显示终端）作为示例配置与演示客户端。

MVP 已具备可交付形态：按本文档即可构建、运行并完成一次端到端演示（两个模拟客户端经服务器注册与消息互通）。

## 功能一览

- **服务器内核**（nexalink_engine，纯 C++17 静态库）：自定义二进制协议（帧头 + CRC32）、
  TCP/UDP 双协议监听、客户端注册（仅 ID 无凭据）、应用层心跳与断线检测、按优先级规则表的消息路由
  （单播/组播/广播）、会话级统计与监控数据三轨推送
- **管理控制台**（nexalink_gui，Qt Widgets）：三页——总览页（实时统计卡、服务器实例卡、自绘流量图、
  最近客户端表、实时消息终端、系统事件区）、客户端管理页（在线会话表格：ID/IP/协议/分组/状态/连接时长/
  最后心跳/RX/TX，搜索与协议/状态过滤、选中断开异常客户端）、系统日志页（引擎与应用统一日志流、
  级别过滤/搜索/暂停滚动/清空/行数上限）；工具栏启动/停止服务器
- **报文记录与导出**（深度诊断闭环）：`recordMessagePayload` 开启后引擎按会话环形缓冲（每会话 500 +
  全局 10000）记录完整报文（时间/方向/会话 ID/消息名/长度/完整帧 hex），消息监控页单按钮导出当前
  过滤后的缓冲为 CSV 元数据文件（+ 可选完整报文 hex 原文文件）
- **三份 JSON 配置**：server.json / clients.json / routes.json，启动加载、配置错误 fail-fast
- **模拟客户端工具** tx_cli：命令行发任意帧/注册/心跳/模拟断开/解析失败帧，兼作测试与现场调试

## 前置依赖（Windows）

- Visual Studio 2022（MSVC x64 工具链）
- CMake ≥ 3.24
- Qt 6.8 LTS（msvc2022_64 kit，组件 Core/Gui/Widgets/Test）
- Ninja（Qt 安装器自带 `Tools/Ninja`，或 VS2022 附带）
- Git（ZLToolKit 经 FetchContent 拉取；可用本地克隆覆盖实现离线构建，见下）

## 构建

Ninja preset（推荐，命令行快速构建）——需在「x64 Native Tools Command Prompt for VS 2022」
（或已执行过 `vcvars64.bat` 的终端）中运行：

```
cmake --preset windows-ninja-debug       # 或 windows-ninja-release
cmake --build --preset build-windows-ninja-debug
```

VS2022 生成器 preset（无需 vcvars，产出 .sln 供 IDE 使用）：

```
cmake --preset windows-vs2022-debug
cmake --build --preset build-windows-vs2022-debug
```

- **Qt 路径**：自动探测（本机 D:/Software/Qt、CI C:/Qt），也可用环境变量 `QT_ROOT` 覆盖（指向 kit 根目录）。
- **ZLToolKit**：默认经 FetchContent 从 GitHub 拉取固定版本；本地克隆覆盖（离线可构建）：

```
cmake --preset windows-ninja-debug -DFETCHCONTENT_SOURCE_DIR_ZLTOOLKIT=D:/path/to/ZLToolKit
```

## 测试

```
ctest --preset test-windows-ninja-debug    # 单元 + 集成测试（真 TCP/UDP 全流程）
```

## 运行

### 部署目录（推荐）

构建 `nexalink_gui` 时 windeployqt 自动产出**部署目录**（exe 同目录）：Qt 运行库
（DLL + `platforms/` 插件）、VC 运行库安装器 `vc_redist.x64.exe`、tx_cli 与默认三份配置。
目录可整体拷贝分发；也可经 `cmake --install` 安装到指定前缀（先完成构建，install 依赖
windeployqt 的 POST_BUILD 部署步骤已执行）：

```
cmake --install build/windows-ninja-debug --prefix C:/dist
```

启动：

```
C:/dist/nexalink_gui.exe
```

首次在未安装 VC++ 运行库的机器运行，先执行目录内的 `vc_redist.x64.exe`。

### 构建目录内运行

```
build/windows-ninja-debug/src/gui/nexalink_gui.exe
```

（构建目录内直接运行需 Qt bin 在 PATH；部署目录无需。）

### 启动服务器与端到端演示

1. 启动管理控制台，点击工具栏「启动服务器」——默认监听 TCP 9000 / UDP 9001（示例配置）。
2. 终端 A（显示终端，注册到 DISPLAY 组）：

```
build/windows-ninja-debug/src/gui/tx_cli.exe --tcp 127.0.0.1:9000 --register DISPLAY-A DISPLAY 1 --heartbeat
```

3. 终端 B（仿真节点，注册到 AIR 组并发送位置更新）：

```
build/windows-ninja-debug/src/gui/tx_cli.exe --tcp 127.0.0.1:9000 --register AIR-A AIR 0 --send 0x1001 01020304
```

4. 服务器按示例路由规则（PositionUpdate AIR→DISPLAY）把消息投递给终端 A——终端 A 打印
   `recv 0x1001 PositionUpdate ...`；两侧持续心跳保持在线，Ctrl+C 退出。

tx_cli 与 GUI 同处部署目录（发布形态，ticket 08 决策 6）；拷贝分发后使用分发目录内的 `tx_cli.exe` 即可。
完整参数说明见 `tx_cli.exe --help`（输出全英文 ASCII，Windows 控制台中文乱码时执行 `chcp 65001`）。

## 配置

三份 JSON 配置文件默认与可执行文件同目录；命令行 `--config-dir <目录>` 可指定其他配置目录
（多部署共存）：

```
nexalink_gui.exe --config-dir D:/deploy-config
```

| 文件 | 用途 |
|---|---|
| `server.json` | 监听地址、TCP/UDP 端口、工作线程数、最大连接数、心跳周期/断线阈值、最大包长、CRC 断开开关、解析失败阈值、消息行限速、日志级别与滚动参数 |
| `clients.json` | 预置客户端元数据（可选，MVP 允许空 `{}`） |
| `routes.json` | 组列表 + 默认行为（defaultAction）+ 路由规则表 `{priority, msgId, src, targets}` |

配置内容一律 UTF-8 无 BOM；启动时加载并校验，任何错误 fail-fast（GUI 弹出错误对话框并拒绝启动）。
示例配置（`config/`）含 3 条路由规则，开箱即可演示。

## 发布与部署

- **部署形态**：windeployqt（POST_BUILD）产出 exe 旁发布目录——Qt 运行库、插件、三份配置、
  tx_cli 模拟客户端，整体拷贝即可分发；`cmake --install` 为同一内容的标准化安装入口（无安装器）。
- **跨平台**：代码遵守跨平台纪律 8 条（路径 API / 线程 / socket 抽象 / UTF-8 / 大小写 / Qt 组件 /
  编译隔离 / 测试可移植，见 `.scratch/nexalink-server/research/linux-support.md`），
  CI 已写好双平台 workflow，MVP 期间先只跑 Windows job，Linux 构建验证在 MVP 验收后进行。

## 目录结构

```
├── CMakeLists.txt / CMakePresets.json   工程根与构建预设（VS2022 + Ninja）
├── cmake/                               Qt 探测 / windeployqt 部署模块
├── src/
│   ├── engine/                          nexalink_engine 静态库（纯 C++17，不依赖 Qt）
│   │   ├── protocol/ session/ router/ stats/ config/
│   └── gui/                             nexalink_gui 管理控制台（Qt Widgets，总览/客户端管理/系统日志三页）
├── tools/tx_cli/                        tx_cli 模拟客户端（可执行）
├── tests/                               nexalink_tests（ctest：unit/ + integration/）
├── third_party/nlohmann/                nlohmann/json 单头（vendored，MIT）
├── config/                              默认三份 JSON（server/clients/routes）
└── .github/workflows/ci.yml             CI（Windows job 启用，Linux job 预留）
```

## 文档

- 协议规范与设计决策：`.scratch/nexalink-server/spec.md`、`CONTEXT.md`（术语表）、`docs/adr/`
- 配置字段说明：`config/README.md`
- 设计研究（ZLToolKit / Qt 许可 / Linux 支持路径 / CMake）：`.scratch/nexalink-server/research/`
