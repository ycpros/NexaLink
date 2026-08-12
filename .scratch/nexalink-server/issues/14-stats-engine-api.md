# 14 — 统计与引擎公共 API

**What to build:** 让引擎对外可观测、可驱动。交付：会话级统计（rx/tx 字节与消息数累计 + 1 秒窗口速率）与全局聚合（在线数/总速率/心跳超时/解析失败/路由丢弃计数）；引擎处理延迟（解析→路由完成处计时，1 秒窗口平均/最大）；三轨事件——统计快照每秒一次、会话事件（连接/断开/心跳超时）即推、消息行限速（默认 100 条/秒，超限丢弃并计数，阈值可配）；引擎公共 API 定型——生命周期（启动/停止，停止幂等）、事件订阅（三类回调）、会话操作（按 ID 断开）、启动错误结构化返回（配置错误/端口冲突/初始化失败）。本片完成后：测试经引擎公共 API 驱动真实服务器，断言事件输出。

**Blocked by:** 13 — 路由层

**Status:** done

- [x] 集成测试：引擎启动后统计快照每秒产生，字段（rx/tx 速率、消息吞吐、在线数）与真实流量一致（StatsEngineApiIntegrationTest，ticket 17 验收 2 交叉验证）
- [x] 集成测试：会话事件序列正确（连接→注册→断开各产生事件，含心跳超时事件）（StatsEngineApiIntegrationTest，ticket 17/18 客户端表事件差量验证）
- [x] 引擎处理延迟指标：平均/最大随快照输出，量纲正确（StatsEngineApiIntegrationTest，ticket 17 实例卡验收）
- [x] 消息行限速：超过阈值（默认 100 条/s）丢弃并计数，计数随快照可读（ticket 17 验收「150 条消息限速 100 放行 + 已丢弃 50 条精确显示」）
- [x] 会话计数：rx/tx 字节与消息数在会话生命周期内累计正确，断开后释放（ticket 17/18 客户端表 RX/TX 列验收）
- [x] 引擎停止幂等：重复调用停止不崩溃、无泄漏（多次启停循环测试）（StatsEngineApiIntegrationTest::stopIdempotentAcrossCycles）
- [x] 按 ID 断开会话的命令经事件循环投递生效（Engine::kickClient，ticket 17/18 断开所选客户端验收）
- [x] 启动错误结构化返回：三份配置错误/端口冲突/初始化失败均可区分（ticket 17 启动失败分级对话框验收）
- [x] 统计与事件回调从非引擎线程安全调用（队列投递，无数据竞争）（engine.h 线程安全注释 + GUI queued connection）

## Comments

- 2026-08-12：状态补正（非实施）。本片功能已由提交 `d432724`（统计层与引擎公共 API：快照/延迟/消息行限速/三轨推送与集成测试）实施，早于 ticket 17；实施后文件状态未更新，本次依据代码与 git 历史回填验收勾选与说明。ticket 17 裁定记录「ticket 14 定型 API 不动」即基于该实施；18 在 14 API 之上扩展（SessionEvent.protocol、addLogLineCallback 第四类事件）并新增 StatsEngineApiIntegrationTest 用例。
