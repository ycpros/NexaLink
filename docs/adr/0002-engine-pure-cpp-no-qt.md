# ADR-0002：引擎纯 C++ 静态库，不依赖 Qt

- 状态：已接受（2026-08-11，ticket 08 定案）
- 出处：`.scratch/nexalink-server/issues/08-cmake-structure.md`

## 背景

管理控制台（Qt Widgets）与服务器内核共用进程。若内核直接依赖 Qt，
则无头部署、Linux 扩展与测试（纯引擎单元测试）都会被迫携带 Qt 依赖。

## 决策

服务器内核（协议编解码/会话管理/路由/统计）实现为 `nexalink_engine` 纯 C++17 静态库，
**不依赖 Qt**：配置解析用 nlohmann/json 单头（MIT，vendored），JSON 配置为唯一配置通道
（不用 QJsonDocument / QSettings）。GUI 层经引擎公共 API（生命周期/事件订阅/会话操作）
桥接为 Qt 信号。C++17 为 ZLToolKit（C++11+）与 Qt6 的公约数。

## 后果

- 引擎可独立构建与测试（单元测试零 Qt 依赖），为拆双进程预留缝（引擎 API 即进程边界）
- 引擎与 GUI 的线程边界清晰：引擎内部 poller 线程回调 → GUI queued connection
- 代价：nlohmann/json 单头进入 vendored 依赖（MIT 许可，无冲突）
