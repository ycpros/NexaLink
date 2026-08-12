# 23 — 路由规则表展示与启用状态

**What to build:** 消息路由页展示当前路由规则（与原型一致），禁用规则可视化。交付：**引擎 `rules.enabled`**（schema 可选字段，缺省 true 兼容现有 routes.json）——解析与启动校验（禁用规则**仍参与启动校验**，控制区 ID 豁免校验不因禁用规避，防禁用来规避校验）、匹配时跳过禁用规则；**GUI 路由页**——规则表五列（优先级/消息/来源/目标/状态，来源显示客户端 ID/组名/ANY，目标数组合并显示，禁用行标灰），路由模型图（静态示意：来源会话→协议解码→消息分发→单播/组播/广播/本地处理）；页面只读（编辑随 24）。本片完成后：规则表与原型一致，禁用规则可辨识。

**Blocked by:** 20 — 导航骨架重构与既有页对齐

**Status:** done

- [x] 单元测试：RuleMatcher 禁用规则跳过匹配 + 缺省 enabled 兼容现有 routes.json；禁用规则含控制区 ID 仍启动校验报错（3 新用例全绿）
- [x] 集成测试：enabled=false 规则不投递（消息走 defaultAction，drop 与 broadcast 两场景，2 新用例全绿）
- [x] UIA：规则表内容与 routes.json 一致、禁用行标灰、路由模型图展示（27 断言全过）
- [x] 全量回归：203 用例 Debug/Release 双全量通过（基线 198 + 本片新增 5：3 单元 + 2 集成）
- [ ] 手动验收：路由页信息架构与原型一致（目检——留用户验收环节执行，ticket 17/18/20 同先例）

## Comments

- 2026-08-12：演进 grilling 定案（Q9 A schema 加 `enabled` 缺省 true：禁用跳过匹配但参与启动校验，防禁用规避控制区校验；Q10-5 路由模型图做——静态文本组件）。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 20 enabled 部分 + 原 ticket 23 展示部分合并；编辑与写回在 24）。
- 2026-08-13：实施完成（Status: done）。**实施摘要**——引擎侧：RouteRule 增 enabled（可选字段缺省 true，类型错 fail-fast；parseRule 步骤 5 置于全部既有校验之后——禁用规则仍经受控制区 ID 等全部校验，防禁用规避）；matchRule 跳过 enabled=false 规则（视为不在规则表——消息落到后续规则或 defaultAction）；引擎公共 API 增 `routeConfig()` 查询（运行期快照拷贝，未启动 nullopt，生命周期 = 运行期——isRecordingEnabled 同哲学，引擎侧查询而非重读磁盘）。GUI 侧：消息路由页 RoutesPage 替换占位页——左侧「消息路由规则」卡片（QTableView + RoutesTableModel 只读五列：优先级/消息/来源/目标/状态；来源三态显示 ANY/GROUP:组名/客户端 ID 原样（组名前缀与同名 ID 区分，原型形式）；目标数组合并显示（", " 连接，组名 GROUP: 前缀）；消息列名称形式（"0x1001 PositionUpdate"，通配 "*"）；状态列「启用/禁用」+ 禁用行前景色标灰 #8a95a3）+ 右侧「路由模型」卡片（静态文本组件，terminal 风格：来源会话→协议解码→消息分发→单播/组播/广播/本地处理，Q10-5 定案）；数据源 = EngineBridge::routeConfig（serverStarted 拉取填充 / serverStopped 清空 + 提示「启动服务器后加载路由配置」——配置生命周期 = 运行期）；页面只读（无选择/无编辑，编辑随 24）。
- 2026-08-13：**裁定记录**——①规则表「消息」列用名称形式（formatMessageName 单一来源，与监控页一致）而非纯 0x 形式；通配显示 "*"。②来源/目标列组名带 GROUP: 前缀（原型 GROUP:AIR 展示形式；ticket 措辞「来源显示客户端 ID/组名/ANY」以前缀区分组名与同名 ID）。③禁用行标灰经模型 ForegroundRole 全列统一返回 #8a95a3（暗色主题可辨识灰）；Qt UIA 未实现 ForegroundColorProperty——自动化证据 = 状态列文本「禁用」+ 行位置，颜色经代码审查与目检兜底（UIA 脚本文件头⑥记录）。
- 2026-08-13：**调试记录**——①公共头 engine.h 修改 → clean-first 全量重编（ticket 20 纪律），Debug 194 用例全绿。②UIA 三坑：a) 残留 GUI 进程抢占 FindFirst（Name 相同返回旧窗口，断言作用在旧窗口误判）——Start-Gui 先杀进程 + 脚本 try/finally 保证 Close-Gui；b) `AutomationElement::InvokePattern/WindowPattern` 静态字段不存在（求值 null 抛 "Value cannot be null"）——须用 `InvokePattern.Pattern`/`WindowPattern.Pattern`（22 脚本同写法实际未生效走兜底，本片首次真正用上 InvokePattern）；c) 点击导航项后 TAB 焦点链不可靠（禁用按钮跳过焦点、页面首可聚焦控件是表格）——启动/停止按钮改用 InvokePattern（QPushButton 实测 GetSupportedPatterns 支持）。③路由页启动按钮未启动时焦点在导航列表——初始 TAB+SPACE 启动曾成功一次属运气（焦点链偶发），Invoke 路径彻底规避。
