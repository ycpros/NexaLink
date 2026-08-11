# 19 — 部署验证与收尾

**What to build:** 让 MVP 具备可交付形态。交付：windeployqt 发布目录验证（拷贝到干净机器即可运行，含 Qt 运行时与插件）；跨平台纪律 8 条清单人工复核（路径 API/线程/socket 抽象/UTF-8/大小写敏感/Qt 组件声明/编译隔离/测试可移植）；README 完整说明（构建/运行/配置三文件/模拟客户端用法）；CI 全套跑绿（Windows job 执行完整构建 + 全部测试）。本片完成后：任何人按 README 可构建、运行并完成一次端到端演示。

**Blocked by:** 18 — 管理控制台：客户端与日志页

**Status:** ready-for-agent

- [ ] 发布目录验证：windeployqt 部署后拷贝到干净位置即可启动（不依赖开发环境）
- [ ] 三份 JSON 配置随发布目录提供，默认配置可直接运行
- [ ] 跨平台纪律 8 条逐条人工复核通过（按 research/linux-support.md 清单），违规为零或已记录
- [ ] README 完整：构建步骤（Presets）、运行方法、配置说明（三文件 + --config-dir）、模拟客户端用法示例
- [ ] CI Windows job：配置→构建→单元+集成测试全绿
- [ ] 完整验收演示：按 README 从零构建、启动、用模拟客户端完成注册与路由互通
