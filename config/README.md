# 默认配置（三份 JSON）

部署时经 windeployqt POST_BUILD 复制到可执行文件同目录；运行时可用 `--config-dir` 覆盖（ticket 15 已实现，GUI 入口解析）。

| 文件 | 用途 | 键名状态 |
|---|---|---|
| `server.json` | 监听地址/端口/心跳/最大包长/日志等（spec「配置层」） | 全字段校验已定案（ticket 15）：全部字段必填（除 recordMessagePayload/log 段可选，见注释规范），log 段出现时 level/fileMaxSizeMB/fileMaxCount 三项齐备 |
| `clients.json` | 预置客户端元数据（spec：可选，MVP 允许空） | 空模板 `{}`；缺失/空均可启动（ticket 15），非空时键 = 客户端 ID、值 = 元数据对象 |
| `routes.json` | 组列表 + 默认行为 + 路由规则表（schema 已定案） | groups/defaultAction/rules 为定案键名；含 3 条示例规则（PositionUpdate/TrackBatch/ControlCommand 示例路径，ticket 15 填充） |

配置内容一律 UTF-8 无 BOM（跨平台纪律：Linux 解析器对 BOM 敏感）。
