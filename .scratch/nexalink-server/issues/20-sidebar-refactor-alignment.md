# 20 — 导航骨架重构与既有页对齐

**What to build:** 管理控制台导航骨架与原型信息架构一致，为新页面就位占位入口，客户端类型在界面可见。交付：**侧边栏 + 顶栏**——左侧品牌区（logo/产品名/副标）+ 6 项导航（总览/客户端管理/消息监控/消息路由/系统日志/服务器配置）+ 底部信息，顶栏（页面标题 + 面包屑 + 状态 pill「运行中/已停止」+ 启动/停止按钮），QStackedWidget 页面切换；消息监控/消息路由/服务器配置三页占位（随 21/23/25 填充）；**类型列**——引擎会话事件与统计快照行暴露 `clientType`（注册载荷类型，未注册为未知），总览最近客户端表与客户端管理页展示中文类型名（仿真节点/显示终端/传感器/通用，未知显示 "—"）；装饰取舍落地：快速配置模态框/客户端页刷新按钮/统计卡趋势副文本明确不做，实例卡保持只读。本片完成后：GUI 信息架构与原型一致，类型列真实可读。

**Blocked by:** None — can start immediately

**Status:** done

- [x] 侧边栏 6 项导航 + 品牌区 + 顶栏状态 pill 与启停按钮，页面切换正确（代码实现 + GUI 冒烟通过；UIA 自动化验收待执行——ticket 17/18 同先例）
- [x] 类型列：引擎 clientType 字段集成测试（2 用例全过）；UI 中文类型名/「—」映射实现（UIA 验收待执行）
- [x] 既有页功能不回归（190 用例 Debug/Release 全量回归通过）
- [ ] 手动验收：界面信息架构与原型一致（目检 + UIA 自动化——留用户验收环节执行）

## Comments

- 2026-08-12：演进 grilling 定案（Q2 A 组件级一致 / Q3 A 侧边栏重构 / Q7 A 类型列数据源 = 引擎真实 clientType / Q10 装饰元素批量取舍）。视觉沿用 Fusion 暗色，不逐像素对齐。
- 2026-08-12：/to-tickets 垂直切片重组（原 ticket 21 并入引擎 clientType 扩展；彩色标签终端组件移至 21——方向数据在消息行扩展落地）。
- 2026-08-12：实施完成（Status: done）。**实施摘要**——引擎侧：SessionEvent/SessionStatsRow 增 clientType（uint8_t 注册载荷原值，kClientTypeUnknown=0xFF 哨兵表示未注册/未知）、SessionRegistry::clientTypeOf 查询（groupOf 同构）、emitEvent/onError 事件携带注册类型（断开事件在注册表清理前快照）。GUI 侧：MainWindow 重构为侧边栏（品牌区 logo/产品名/副标 + 6 项导航 + 底部版本信息）+ 顶栏（页面标题/面包屑「本机 / 通信服务器 / X」/状态 pill/启停按钮）+ QStackedWidget 页面切换；消息监控/消息路由/服务器配置三页占位（PlaceholderPage，随 21/23/25 替换）；总览最近客户端表与客户端管理页新增「类型」列（formatClientType 中文名映射，未知/未注册「—」）；新增 3 个导航图标（messages/routes/settings，手写 SVG 同既有风格）；新控件设 accessibleName（ticket 18 裁定 9 先例）。
- 2026-08-12：**裁定记录**——①clientType 字段用 uint8_t 而非 ClientType 枚举：注册表容忍未知枚举值原样保留（ControlMessages.h 解码哲学），事件字段同值传递，枚举→中文名映射归展示层（Format.h）；未注册/未知统一为 kClientTypeUnknown 哨兵。②被踢旧会话（同 ID 顶替）的断开事件 clientId/clientType 均为空/未知：注册表在踢出投递前即清理旧身份（registerSession 步骤 4），onError 快照查不到；与既有 clientId 语义同构、事件时刻身份已移交，裁定接受不补测。③装饰取舍（快速配置模态框/刷新按钮/趋势副文本/实例卡可编辑）确认未实现，符合 ticket 定案。
- 2026-08-12：**调试记录**——①本片最严重问题：**修改公共头（engine.h）后增量构建崩溃**。构建为 unscanned 依赖模式（build.ninja 规则后缀 _unscanned，头文件依赖不跟踪），engine.h 布局改动后仅被直接修改的源文件重编，陈旧 obj 的 SessionEvent 旧布局与新布局混用 → 事件拷贝错位 → 堆损坏（_Orphan_all_locked 崩溃，崩溃位置随机）。修复：clean-first 全量重编后 Debug/Release 190 用例全绿。教训：**公共头修改后必须全量重编验证，不可依赖增量**（后续 ticket 同守此纪律）。②Qt 测试运行：ctest 经 ENVIRONMENT_MODIFICATION 注入 Qt bin PATH；手动跑 exe 需同路径注入。
- 2026-08-12：**挂账**——UIA 自动化验收（导航切换/类型列展示/状态 pill/启停按钮）与界面目检留用户验收环节执行（ticket 17/18 同先例）；侧边栏/顶栏像素级视觉对齐非本片范围（spec：不逐像素对齐）。
