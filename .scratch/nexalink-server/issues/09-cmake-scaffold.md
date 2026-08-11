# 09 — 工程脚手架与构建基线

**What to build:** 从零建立可编译、可测试的 CMake 工程骨架，让后续所有切片有一个稳定的构建基线。交付：五个目标（引擎静态库/管理控制台可执行/模拟客户端工具/测试目标/第三方 ZLToolKit）；ZLToolKit 经 FetchContent 按固定 tag 拉取、本地已有克隆可覆盖；nlohmann/json 接入；Qt 6.8 组件（Core/Gui/Widgets/Test）；CMake Presets（VS2022 + Ninja、/MD、/W4、AUTOMOC/AUTORCC）；windeployqt 部署脚本；GitHub Actions workflow 写好并先跑 Windows job。本片完成后：`cmake --preset` 配置构建成功、空测试套件通过、管理控制台空窗口可启动、CI Windows job 绿色。

**Blocked by:** None — can start immediately

**Status:** done

- [x] CMake 工程可配置（Presets：VS2022 + Ninja、Debug/Release）并可完整构建全部目标
- [x] ZLToolKit 经 FetchContent 拉取成功；本地克隆覆盖路径（D:\Workspace\OpenSource\ZLToolKit）生效，离线可构建
- [x] 引擎静态库目标不链接 Qt（纯 C++17，/W4 通过）
- [x] 空测试目标注册 ctest，`ctest` 运行通过（空套件）
- [x] 管理控制台空窗口（Qt Widgets）可启动、可关闭
- [x] 模拟客户端工具目标可构建（骨架）
- [x] windeployqt 部署脚本可产出可运行目录（含 Qt 运行时）
- [x] GitHub Actions workflow：Windows job 配置→构建→ctest 全绿

## Comments

- 2026-08-12：已实施（/implement）。验收 8 项全部通过：2 生成器 × 2 配置本机全构建、ctest 4 preset 全绿、GUI 从 windeployqt 部署目录启动/关闭验证、ZLToolKit FetchContent 下载与本地覆盖双路径验证。
- 决策落地说明：ZLToolKit 上游无 tag，`GIT_TAG` 固定研究基线 commit 00f5652；OpenSSL/MySQL 显式关闭（spec：MVP 无 TLS、SqlPool 不启用）；/W4 须用 dash 风格 `-W4`（CMake 3.31 + Ninja 生成器丢弃 slash 风格警告级别选项）；源码经 `/utf-8` 解析（MSVC 默认 GBK 代码页会破坏中文注释）。
- 挂账：`--config-dir` 运行时覆盖随配置切片（15 号）落地；`install()` 规则与 tx_cli 同目录部署形态随 19-deploy-wrapup 落地；CI Linux job 已写好（`if: false`），MVP 验收后开启。
