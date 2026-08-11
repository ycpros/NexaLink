# 15 — 配置收尾

**What to build:** 让配置体系完整可用、开箱即跑。交付：clients.json（预置客户端元数据，可选，允许空）；命令行 `--config-dir` 覆盖配置目录；默认三份示例配置（server.json 全字段示例、clients.json 空模板、routes.json 含组列表 + 内置业务示例 ID 表与 3 条示例规则——PositionUpdate/TrackBatch/ControlCommand 示例路径，取自 spec 定案）；配置目录的跨平台纪律落地（Windows 默认 exe 目录，路径经平台无关 API）。本片完成后：示例配置直接启动即跑，`--config-dir` 可切换部署。

**Blocked by:** 13 — 路由层

**Status:** ready-for-agent

- [ ] 默认三份示例配置随工程提供，直接启动服务器即可监听并路由示例消息
- [ ] `--config-dir` 指向的配置目录生效（三份文件均从该目录加载）
- [ ] 缺省配置目录逻辑正确（Windows：可执行文件同目录）
- [ ] clients.json 为空/缺失均可正常启动（可选元数据）
- [ ] 内置业务示例 ID 表（原型消息名→十六进制 ID）随示例配置可用，监控可显示名称
- [ ] 配置路径拼接经平台无关 API，无手写分隔符
