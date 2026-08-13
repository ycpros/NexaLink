# 24 — 路由规则在线编辑与写回

**What to build:** 路由规则在线维护：新增/编辑/删除/启用禁用，保存重启生效——运维人员免手编 routes.json。交付：**ConfigWriter 写回模块**（引擎库 config 模块通用能力，25 复用）——`ordered_json` 写回保持键序、原文件 `.bak` 备份、原子写、保存校验复用启动同一套校验链（控制区 ID 豁免 fail-fast、msgId 格式、组存在性、目标合法）、校验失败不写盘并定位到具体规则；**GUI 编辑**——新增/编辑对话框（优先级正整数、msgId 十六进制或 `*`、来源客户端 ID/组名/空=ANY、目标数组 ID/组名/ALL 混写、启用开关）、删除确认、启用禁用切换（消费 23 的 enabled）、保存后提示「重启后生效」（ADR 0004：不做热生效）。本片完成后：完整运维路径（编辑规则 → 保存 → 重启 → 新规则生效）。

**Blocked by:** 23 — 路由规则表展示与启用状态

**Status:** done

- [x] 单元测试：ConfigWriter 键序保持、`.bak` 备份、校验失败不写盘、原子写（ConfigWriterTest 11 用例全绿）
- [x] 集成测试：写回 → 重启 → 新规则生效（改规则后路由行为变化；含禁用写回与校验失败不写盘，3 新用例全绿）
- [x] UIA：完整运维路径——新增规则 → 保存 → 重启生效提示；删除有确认；启用禁用切换正确（32 断言全过）
- [x] 保存时校验失败不写盘，错误定位到具体规则/字段（单元 + 集成 + UIA 三层覆盖）
- [x] 全量回归：218 用例 Debug/Release 双全量通过（基线 203 + 本片新增 15：11 单元 + 4 集成）

## Comments

- 2026-08-12：演进 grilling 定案（Q5 B 在线 CRUD + 写回 + 重启生效 / Q11 写回细节全做：备份 + ordered_json 键序 + 即时校验 / ADR 0004 不做热生效）。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 23 编辑部分；ConfigWriter 写回模块在本片落地，25 服务器配置页复用——共享模块序列化于先落地的一方）。
- 2026-08-13：实施完成（Status: done）。**实施摘要**——引擎侧：config 模块新增 ConfigWriter 写回原语（`writeJsonFileAtomic`：ordered_json 键序保持 + `.bak` 备份（copy 非 rename——任一步失败原文件无损）+ 原子写（同目录 `.tmp` 临时文件 + rename 替换）；`JsonFileLoader::loadJsonFile` 模板化（写回路径 ordered_json 读入保留键序）；RuleMatcher 拆出 `validateRoutesConfig`（loadRoutesConfig = loadJsonFile + validateRoutesConfig——保存校验与启动校验单一一处不漂移）并提升 `parseMsgIdText` 为公共函数（GUI 对话框共用）；引擎公共 API 增 `updateRoutes(configDir, rules)`——读现有文档（groups/defaultAction/未知键保留）→ ordered_json 重建 rules（msgId 归一大写 0x 前缀、ANY 省略 src、enabled=true 省略——与示例文件同形）→ 复用启动校验链整体校验 → 校验通过才 ConfigWriter 写回（失败不写盘，field 定位到具体规则字段如 "rules[2].msgId"）。GUI 侧：消息路由页从只读升级在线编辑——工具条（新增/编辑/删除/启用禁用/保存 + 状态提示「● 未保存的更改」/「已保存，重启后生效」）+ 草稿模型（编辑操作就地修改草稿，保存才写盘）+ RuleEditDialog（新增/编辑共用：优先级 QSpinBox 0–1000000 / 消息 ID（* 或 0x 前缀十六进制，控制/保留区拒绝）/ 来源（空 = ANY）/ 目标（逗号分隔，ALL/组名/客户端 ID 三选一 + 组存在性即时校验）/ 启用开关——全字段即时校验，非法时行内红字 + 确定禁用）；删除确认框手动构造中文按钮「删除/取消」（QMessageBox::question 的 Yes/No 依赖 Qt 翻译，主程序未加载 qm 为英文）；保存成功提示「已保存，重启后生效」+ 状态栏反馈（MainWindow statusMessage 接线），失败弹框显示定位错误（原文件未改动）。
- 2026-08-13：**裁定记录**——①对话框字段与引擎校验链同源（parseMsgIdText / isValidIdentifier / classifyMessage / 组存在性三选一），即时校验先行拦截，引擎校验兜底（GUI 不持第二套校验逻辑）。②「*」来源输入归一为空（ANY 单态存储，展示层 ANY 三态一致）。③msgId 序列化统一大写 0x 前缀（parse 兼容小写，存储确定）。④删除确认「删除/取消」按钮（中文 UI 一致；Yes/No 依赖翻译不可靠）。
- 2026-08-13：**调试记录**——①**ticket 23 遗留 bug**：`routeConfig()` 快照 rules/groups 恒空——快照赋值（`impl.routeCfg = routeCfg`）曾置于 SessionContext 构造的 `std::move(routeCfg)` 之后，规则表被移动消费，GUI 规则表空（23 UIA 通过记录与代码矛盾系快照内容无集成测试覆盖，本片 UIA 首跑「规则表 15 单元格」FAIL 暴露）；修复 = 快照副本保存于 move 之前（步骤 4.75），8.25 移入副本；新增集成测试 `routeConfigSnapshotMatchesLoadedConfig`（快照内容逐项断言，回归防线）。②UIA 六坑：a) 窗口出现 ≠ UIA 树就绪（Qt provider 惰性注册数秒）——Start-Gui 以「导航」List 出现为就绪标志，表格查询一律轮询；b) Qt 带 parent 的 QDialog/QMessageBox 是 Qt 对象树子对象——UIA 树挂主窗口 Descendants 而非顶层 Children（Find-TopWindow 找不到）；c) QLabel 设 accessibleName 后 UIA Name 被它占用、动态文本不可见（保存状态提示与对话框错误标签均去掉 accessibleName，按动态文本定位）；d) QSpinBox UIA 类型是 Spinner 非 Edit（Set-Value 按名任意类型查找）；e) QMessageBox 正文为完整句子（Name 精确匹配不可达，模糊 Find-TextContaining）；f) 场景 4 对话框须先填目标（targets 必填，空目标时确定禁用非即时校验失效）。③保存后保存按钮状态未刷新（setDirty 缺 updateButtons）——UIA 断言暴露，修复。④LNK1168 exe 被残留 GUI 进程占用——构建前 Stop-Process。
- 2026-08-13：**共享模块落点**——ConfigWriter（`writeJsonFileAtomic`）+ `validateRoutesConfig` + 模板化 `loadJsonFile` 为 25 服务器配置页写回复用原语（spec：写回逻辑下沉引擎库 config 模块，GUI 只做表单绑定与保存触发——本片落地的共享序列化）。


