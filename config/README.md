# 默认配置（三份 JSON）

部署时经 windeployqt POST_BUILD 复制到可执行文件同目录；运行时可用 `--config-dir` 覆盖（后续切片实现）。

| 文件 | 用途 | 键名状态 |
|---|---|---|
| `server.json` | 监听地址/端口/心跳/最大包长/日志等（spec「配置层」） | **骨架约定**：键名按 spec 语义取 camelCase，以配置切片 ticket 定案为准 |
| `clients.json` | 预置客户端元数据（spec：可选，MVP 允许空） | 骨架空对象 |
| `routes.json` | 组列表 + 默认行为 + 路由规则表（schema 已定案） | groups/defaultAction/rules 为定案键名；规则示例随路由切片填充 |

配置内容一律 UTF-8 无 BOM（跨平台纪律：Linux 解析器对 BOM 敏感）。
