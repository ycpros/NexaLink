# 13 — 路由层

**What to build:** 让消息按规则到达目标。交付：routes.json 加载与启动校验（组列表、规则行结构、控制区消息 ID 出现在规则中即报错 fail-fast）；规则匹配——优先级升序首条命中、消息 ID 支持具体十六进制与全通配、来源三态（客户端 ID/组名/任意，先 ID 后组）、控制区消息硬性豁免不参与路由；投递——目标数组（客户端 ID/组名/ALL 混写）展开为会话集合去重后逐会话投递、不含来源会话、单播/组播/广播均覆盖；未匹配消息按 defaultAction（drop/broadcast/log）处理；命中规则可观测（供监控显示命中的规则）。本片完成后：多客户端注册后按规则路由的全部场景由集成测试覆盖。

**Blocked by:** 12 — 会话层接入 ZLToolKit

**Status:** done

- [x] 集成测试：规则按优先级首条命中，一个消息一个确定结果
- [x] 集成测试：单播（目标为客户端 ID）、组播（目标为组名）、广播（目标 ALL）三种投递正确
- [x] 集成测试：目标数组混写（组+成员）去重后每会话只收一份
- [x] 来源匹配：客户端 ID 精确、组名匹配组全部成员、来源为空=任意，均正确
- [x] 通配符 `"*"` 匹配全部业务区消息；控制区消息永不进路由
- [x] 未匹配消息按 defaultAction 处理（drop 计数 / broadcast / log），三种配置均验证
- [x] 规则中出现控制区消息 ID：启动配置校验报错（fail-fast），错误信息含规则位置
- [x] routes.json 非法（缺 groups/规则字段错/目标指向不存在组）启动校验报错
- [x] 命中规则可观测：路由事件携带命中规则（优先级 + 序号）
- [x] 组列表与注册校验共用：注册时分组名不存在于组列表即拒绝（错误码 3）

## Comments

- 2026-08-12：已实施（/implement）。验收 10 项全部通过：ninja Debug/Release 双配置构建（/W4 本工程代码零警告）+ ctest 全绿（单元 104 用例回归（新增 RuleMatcherTest 16 项）+ 集成测试 31 用例（会话层 15 回归 + 路由层 16：验收 12 项 + UDP 路由/显式来源 ID 2 项补充））。交付：`router/RuleMatcher.{h,cpp}`（RouteRule/RouteConfig/DefaultAction/RouteMatch 数据模型 + loadRoutesConfig 加载校验（组列表/规则行结构/控制区 ID fail-fast 含规则位置/目标三选一）+ matchRule 纯逻辑匹配（优先级升序首条命中、msgId 通配、来源三态先 ID 后组、控制区豁免））、`router/Router.{h,cpp}`（投递执行器：目标展开去重/隐含来源排除（显式 ID 豁免）/逐会话 async 投递/defaultAction 三动作/命中规则日志 priority+序号/原子计数器）、`protocol/Identifier.h`（isValidIdentifier 从 SessionRegistry 移出共用）、`config/JsonFileLoader.h`（JSON 文件读取共享）、SessionRegistry 增 groupOf/handlesInGroup/allRegisteredHandles、ServerSession 接路由（SessionContext 持 Router + deliverFrame 公开投递入口）、engine.cpp 启动加载 routeCfg、`tests/integration/RoutingIntegrationTest.{h,cpp}`（12 项验收 + 2 项补充）、`tests/unit/RuleMatcherTest.{h,cpp}`、`tests/integration/IntegrationTestUtils.h`（会话层测试辅助提取共享）。已过 /code-review：标准轴 2 处硬性违规（共享头无注释公开函数）已修；规格轴 2 个真实缺陷已修（**Router 计数器数据竞争**——route() 由多 poller 线程并发调用，计数器改原子成员并修正头文件「同线程访问」的错误注释；**来源排除语义对齐 spec 02 配套定案**——targets 显式含来源客户端 ID 时保留来源（原实现无条件排除），隐含展开（组/ALL）的来源仍排除）+ 投递循环重复提取 deliverToHandles + parseMsgId 死防御代码删除 + 补 UDP 路由集成用例。
- **裁定记录（对 spec/ticket 的最小必要扩展，均记录不漂移）**：
  1. **保留 ID 0x0000 亦禁止出现在规则**：spec 只点名控制区（0x0001–0x0FFF）报错；0x0000 为保留 ID，规则引用它永远不生效（matchRule 对 Reserved 豁免），fail-fast 报错更一致（错误信息注明「保留/控制区消息 ID」）。
  2. **组名不得为保留字 "ALL"**：targets 的 "ALL" 是广播关键字，组名取它会导致该组无法被 targets 引用（配置陷阱），启动校验报错。
  3. **targets 空数组报错**：无目标规则无任何投递效果，属于配置意图错误，fail-fast。
  4. **通配 "*" 覆盖用户区（0xF000–0xFFFF）**：CONTEXT.md 定义业务消息含用户自定义区（0x1000–0xFFFF 两段），通配按「全部业务区消息」匹配两者；具体 ID 亦允许引用用户区（非控制区即可）。
  5. **「目标指向不存在组」校验边界**：targets 元素 = ALL | 组名（须在组列表）| 合法客户端 ID 格式（[A-Za-z0-9_-] 1–32，动态 ID 存在性运行时判定）；非组名且非合法 ID 格式（空串/非法字符/超长）→ 报错——客户端 ID 目标无法在启动时校验存在性，schema 允许动态 ID，格式校验是「指向不存在组」的可检测闭包。
  6. **命中规则可观测经 RouteMatch 返回值 + InfoL 日志行承载**（priority + 排序后规则序号），未建独立事件通道（三轨推送归 ticket 14 消息行轨道，RouteMatch 为其接线数据源）。
  7. **测试辅助提取 IntegrationTestUtils.h**（会话层 355 行删除）：路由集成测试与会话层测试共用客户端设施，TestLogCollector 级别参数化（路由测试 LDebug 收集 Info/Debug 日志断言）。
- **挂账（ticket 14/15）**：Router::Counters 原子计数待统计层聚合导出；命中规则日志待消息行轨道接线；routes.json 示例规则（内置业务示例 ID 表 + 3 条示例规则）随 ticket 15 填充；loadGroups 已由 loadRoutesConfig 替代。
