# NexaLink

基于 ZLToolKit 的通用通信服务器（TCP/UDP 二进制消息路由）与 Qt Widgets 单进程管理控制台。
当前处于工程脚手架阶段：五目标构建基线 + 空测试套件 + 管理控制台空窗口，核心功能由后续切片逐步填充。

## 前置依赖（Windows）

- Visual Studio 2022（MSVC x64 工具链）
- CMake ≥ 3.24
- Qt 6.8 LTS（msvc2022_64 kit，组件 Core/Gui/Widgets/Test）
- Ninja（Qt 安装器自带 `Tools/Ninja`，或 VS2022 附带）

## 构建

Ninja preset（推荐，命令行快速构建）——需在「x64 Native Tools Command Prompt for VS 2022」
（或已执行过 `vcvars64.bat` 的终端）中运行：

```
cmake --preset windows-ninja-debug
cmake --build --preset build-windows-ninja-debug
```

VS2022 生成器 preset（无需 vcvars，产出 .sln 供 IDE 使用）：

```
cmake --preset windows-vs2022-debug
cmake --build --preset build-windows-vs2022-debug
```

- **Qt 路径**：自动探测（本机 D:/Software/Qt、CI C:/Qt），也可用环境变量 `QT_ROOT` 覆盖。
- **ZLToolKit**：默认经 FetchContent 从 GitHub 拉取固定版本；本地克隆覆盖（离线可构建）：

```
cmake --preset windows-ninja-debug -DFETCHCONTENT_SOURCE_DIR_ZLTOOLKIT=D:/Workspace/OpenSource/ZLToolKit
```

## 测试

```
ctest --preset test-windows-ninja-debug
```

## 运行

管理控制台（构建目录内运行需 Qt bin 在 PATH；部署目录无需）：

```
build/windows-ninja-debug/src/gui/nexalink_gui.exe
```

构建 `nexalink_gui` 时 windeployqt 自动产出**部署目录**（exe 同目录）：Qt 运行库
（DLL + `platforms/` 插件）+ 默认三份配置（`config/`），目录可整体拷贝分发。

## 目录结构

```
├── CMakeLists.txt / CMakePresets.json   工程根与构建预设（VS2022 + Ninja）
├── cmake/                               Qt 探测 / windeployqt 部署模块
├── src/
│   ├── engine/                          nexalink_engine 静态库（纯 C++17，不依赖 Qt）
│   │   ├── protocol/ session/ router/ stats/ config/   各切片规划目录
│   └── gui/                             nexalink_gui 管理控制台（Qt Widgets）
├── tools/tx_cli/                        tx_cli 模拟客户端（骨架）
├── tests/                               nexalink_tests（ctest：unit/ + integration/）
├── third_party/nlohmann/                nlohmann/json 单头（vendored，MIT）
├── config/                              默认三份 JSON（server/clients/routes）
└── .github/workflows/ci.yml             CI（Windows job 启用，Linux job 预留）
```
