# 25 — 服务器配置页

**What to build:** 服务器参数在线维护：全字段表单，保存重启生效——运维人员免手编 server.json。交付：**表单两组**（网络设置——监听地址/TCP 端口/UDP 端口/最大连接数/工作线程；会话与协议——心跳周期/断线阈值/最大包长/CRC 失败断开开关/解析失败阈值/消息行限速/报文记录开关/日志级别与滚动参数）；**只展示真实字段**（认证开关/协议版本等幻影字段不出现——Q8 定案）；**即时校验**（端口范围/线程数/布尔/整数），保存整体校验复用启动同一套 ConfigLoader 校验链，失败不写盘并定位字段；**写回**复用 24 落地的 ConfigWriter（键序保持 + `.bak` 备份 + 原子写），保存后提示「重启后生效」（服务器运行中允许保存，不阻止）；**恢复默认**（写回内置默认值 + 确认对话框）。本片完成后：完整运维路径（改配置 → 保存 → 重启 → 新配置生效）。

**Blocked by:** 24 — 路由规则在线编辑与写回（共享 ConfigWriter 写回模块）

**Status:** done

- [x] 集成测试：写回 → 重启 → 新配置生效（改端口重启后新端口监听；运行中不热生效 + 校验失败不写盘，2 新用例）
- [x] 单元测试：恢复默认序列化与内置默认值一致（updateServerConfig(ServerConfig{}) 读回全默认；含键序保持/未知键保留/损坏文件从零构造修复，4 新用例）
- [x] UIA：表单字段与 server.json 一一对应（15 字段控件 + log 段含级别与滚动参数）、幻影字段不出现、即时校验反馈、保存流程与重启生效提示、恢复默认确认（71 断言全过）
- [x] 保存时校验失败不写盘，错误定位到具体字段（单元 + 集成覆盖引擎侧校验链；UIA 覆盖即时校验拦截非法输入——行内校验使非法值不可提交，「保存往返零失败」，GUI 侧防线）
- [x] 全量回归：224 用例 Debug/Release 双全量通过（基线 218 + 本片新增 6：4 单元 + 2 集成）

## Comments

- 2026-08-12：演进 grilling 定案（Q4 B 在线编辑 + 写回 + 重启生效 / Q8 A 只展示真实字段，幻影字段（认证开关/协议版本）不出现 / Q11 写回细节全做：备份 + 键序保持 + 即时校验 + 恢复默认=内置默认值+确认对话框）。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 24；写回复用 24 的 ConfigWriter，Blocked by 24 为共享模块序列化依赖）。
- 2026-08-13：实施完成（Status: done）。**实施摘要**——引擎侧：ServerConfig 拆出 `validateServerConfig`（纯校验，loadServerConfig = loadJsonFile + validateServerConfig——保存校验与启动校验单一一处不漂移，RuleMatcher 同模式）；引擎公共 API 增 `updateServerConfig(configDir, cfg)`——读现有 server.json 逐字段更新值（ordered_json 键序保持：已存在键原位置 + 缺失键按规范顺序追加 + 未知键保留——写回不丢内容哲学，同 updateRoutes）→ 复用启动校验链整体校验 → 校验通过才 ConfigWriter 写回（失败不写盘，field 定位具体字段如 "heartbeatTimeoutSec" / "log.level"）；文件缺失/JSON 语法非法时从零构造规范文档——配置文件损坏仍可经 GUI 保存修复（免手编 JSON 承诺）。GUI 侧：服务器配置页替换占位页——左「网络设置」卡（监听地址/TCP 端口/UDP 端口/最大连接数/工作线程）+ 右「会话与协议」卡（心跳周期/断线阈值/最大包长/CRC 失败断开/解析失败阈值/消息行限速/报文记录/日志级别/日志文件大小/日志文件份数）+ 底部工具条（保存状态提示「● 未保存的更改」/「已保存，重启后生效」+ 恢复默认 + 保存）；只展示真实字段（认证开关/协议版本幻影字段不出现）；即时校验与校验链同语义（监听地址非空 / 最大包长 18–4294967295（超 QSpinBox 上限用 QLineEdit）/ 断线阈值 ≥ 心跳周期跨字段——行内红字 + 保存禁用，非法无法提交）；保存经引擎 API 校验 + 写回（成功提示「已保存，重启后生效」+ 重新加载表单，失败弹框 + 错误横幅 + 字段红框定位）；恢复默认（确认对话框「恢复默认/取消」+ 写回内置默认值 ServerConfig{}）；磁盘加载（配置页是文件编辑界面，与运行状态无关：严格校验失败走错误横幅 + 字段红框 + 宽容填充（类型匹配取真值、损坏字段默认值——表单恒可编辑修复）；onServerStarted 重新加载显示权威值）；QSpinBox/QComboBox 范围与枚举约束替代行内校验（校验链范围即控件范围）。
- 2026-08-13：**裁定记录**——①配置页数据源 = 磁盘 server.json（非引擎快照）：配置错误无法启动时仍可编辑修复（启动失败场景的修复入口）；与消息路由页（routeConfig 快照）哲学不同的原因 = 路由页是展示 + 编辑入口（快照权威），配置页是文件编辑界面（磁盘权威）。②「保存整体校验复用启动校验链」= validateServerConfig 拆出（loadServerConfig 拆两层，启动与保存单一一处不漂移）。③损坏文件从零构造（读失败不中止保存）——免手编 JSON 承诺的完整性：GUI 保存是唯一写盘路径，若读失败即中止则损坏文件无法经 GUI 修复。④校验文案：引擎校验链保留字段名定位（"不能小于 heartbeatIntervalSec"），GUI 即时校验用中文（"不能小于心跳周期"）——同语义不同形式（ticket 24 对话框先例同款）。⑤applyConfig 编程填充 blockSignals——否则 setValue 触发 markEdited 误判（保存成功后刷新会把「已保存」提示覆盖为「未保存的更改」）。
- 2026-08-13：**调试记录**——①UIA「重启后心跳周期显示 5」FAIL：带单位后缀的 QSpinBox（「 秒」）ValuePattern 返回值含后缀（"5 秒"）——按含单位完整值断言。②测试环境：本片中期 Smart App Control（智能应用控制）进入评估模式，拦截未签名的新构建 exe（nexalink_tests.exe 被拦、nexalink_gui.exe 因早前运行被放行）——CodeIntegrity 事件 3077/3033（Enterprise signing level）+ 注册表 VerifiedAndReputablePolicyState=1 定位；用户手动关闭 SAC 后恢复。③单元测试两处预期修正：校验链 reason 断言用字段名（"heartbeatIntervalSec"）非中文；损坏文件修复用例须用 server.json 本身（updateServerConfig 固定操作该文件，独立 broken.json 永不落盘）。
- 2026-08-13：**code review 裁定**（修复后重跑 Debug/Release 224 用例 + UIA 71 断言全绿）——①**崩溃级缺陷**（Spec 轴发现）：`doc["log"]["level"]` 对类型损坏的 `"log"`（字符串/数字/数组）抛未捕获 json::type_error(302) 进程终止，与「损坏文件可经 GUI 保存修复」承诺相悖——修复 = 赋值前非对象重建为对象（加载容忍与保存修复对称）；补单元测试回归防线。②**lenientLoad 越界回绕**：`get<uint16_t>` 对 70000 静默回绕为 4464——修复 = lenientInteger 辅助（类型 + 范围双检查，范围与校验链 readInteger 一致），损坏字段显示默认值而非误导值。③**硬性违规**（Standards 轴）：ServerConfigPage.h 悬空注释（断线阈值跨字段校验内联后注释残留）删除；`m_maxPacketValid` 只写不读死成员 + 注释失实——删除（m_maxPacketBytesValue 是唯一缓存）。④**判断性重构**：日志级别白名单双份（ServerConfig.cpp 与 GUI 组合框）→ 提升 `kLogLevels` 为 ServerConfig.h inline 数组单一来源（Shotgun Surgery 修复）；15 控件数组三处逐字重复（applyConfig 两处被迫改名躲遮蔽 + clearFieldOutlines）→ 抽 `fieldWidgets()` 成员函数单一来源；onSave/onRestoreDefaults 成功/失败路径各 ~8 行重复 → 抽 finishSaveSuccess/finishSaveFailure；错误红 `#ff6577` 散落 5 处 → kErrorRed 常量。⑤验收措辞修正：UIA 场景 2 覆盖即时校验拦截（行内校验使非法值不可提交——「保存往返零失败」GUI 侧防线），引擎侧保存失败呈现路径（弹框/横幅/红框）由单元 + 集成覆盖，ticket 检查项措辞如实更新。
