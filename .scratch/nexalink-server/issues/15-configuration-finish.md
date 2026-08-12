# 15 — 配置收尾

**What to build:** 让配置体系完整可用、开箱即跑。交付：clients.json（预置客户端元数据，可选，允许空）；命令行 `--config-dir` 覆盖配置目录；默认三份示例配置（server.json 全字段示例、clients.json 空模板、routes.json 含组列表 + 内置业务示例 ID 表与 3 条示例规则——PositionUpdate/TrackBatch/ControlCommand 示例路径，取自 spec 定案）；配置目录的跨平台纪律落地（Windows 默认 exe 目录，路径经平台无关 API）。本片完成后：示例配置直接启动即跑，`--config-dir` 可切换部署。

**Blocked by:** 13 — 路由层

**Status:** done

- [x] 默认三份示例配置随工程提供，直接启动服务器即可监听并路由示例消息
- [x] `--config-dir` 指向的配置目录生效（三份文件均从该目录加载）
- [x] 缺省配置目录逻辑正确（Windows：可执行文件同目录）
- [x] clients.json 为空/缺失均可正常启动（可选元数据）
- [x] 内置业务示例 ID 表（原型消息名→十六进制 ID）随示例配置可用，监控可显示名称
- [x] 配置路径拼接经平台无关 API，无手写分隔符

## Comments

- 2026-08-12：已实施（/implement）。验收 6 项全部通过：ninja Debug/Release 双配置构建（clean-first 重建后 /W4 本工程代码零警告）+ ctest 全绿（单元 105 用例回归（新增 ServerConfigTest 6 项 / ClientsConfigTest 6 项 / ConfigPathsTest 3 项，MessageRegistryTest 扩展 3 项）+ 集成测试 47 用例（既有 42 回归 + 新增 ConfigurationIntegrationTest 5 项））。交付：`config/ConfigPaths.h`（configFilePath：std::filesystem::path 平台无关拼接，替换 engine.cpp 手写分隔符 joinConfigPath——跨平台纪律第 1 条）；`config/ClientsConfig.{h,cpp}`（clients.json 加载校验：缺失/空对象 → 空配置，顶层非对象/键非合法客户端 ID/值非对象 → fail-fast；可选字段 name/type 宽容解析）；ServerConfig 补全 `recordMessagePayload`（可选 bool，缺省 false）与 `log` 段（可选对象，出现时 level ∈ trace/debug/info/warn/error/fatal、fileMaxSizeMB 1–4096、fileMaxCount 1–1000 三项必填，与全字段示例对齐）；engine.cpp start 接入 clients.json 加载（fail-fast 前缀 clients.json）；MessageRegistry 补全业务示例 ID 表（见下）；`config/routes.json` 示例规则（组 AIR/DISPLAY/SENSOR + 3 条规则）；GUI 入口 `--config-dir` 解析（QCommandLineParser，WIN32 无控制台）经 MainWindow 保存（ticket 17 引擎桥接线点）；spec.md Further Notes 落库完整 ID 表与示例规则；`tests/integration/ConfigurationIntegrationTest.{h,cpp}`（5 项：示例配置开箱即跑路由示例消息 / 目录缺 server.json 启动失败 / 缺省 exe 目录生效 / clients.json 缺失正常启动 / 非法 fail-fast）。
- **裁定记录（对 spec/ticket 的最小必要扩展，均记录不漂移）**：
  1. **内置业务示例 ID 表补全 3 项（ticket 01 遗留落库）**：ControlCommand 0x1002（控制指令，紧邻 PositionUpdate）、WeaponEvent 0x1101（武器事件）、FormationState 0x1201（编队状态）；全部落在业务区 0x1000–0xEFFF 且不冲突，与 spec Further Notes 同步。
  2. **routes.json 示例组与规则取自原型规则表**（docs/ZLMediaKit_server_prototype.html）：组 AIR/DISPLAY/SENSOR（仿真场景：空中节点/显示终端/传感器），3 条规则 PositionUpdate(0x1001) AIR→DISPLAY / TrackBatch(0x2201) SENSOR→AIR / ControlCommand(0x1002) CONTROL-01→ALL——与 ticket 02 定案 schema 示例形状一致（第三条 msgId 由原型规则表的 ControlCommand 定名，非通配）。
  3. **clients.json schema 最小定案**：顶层对象，键 = 客户端 ID（[A-Za-z0-9_-] 1–32，与注册自报同格式保证预置可匹配），值 = 元数据对象（name/type 可选字符串，宽容解析——值内字段不深度校验，schema 未定前不过度约束）；内容 MVP 无消费者（仅校验承载），消费随 GUI 展示切片。
  4. **log 段校验范围**：段可选；出现时 level/fileMaxSizeMB/fileMaxCount 三项必填（「配置日志」的完整声明，半截段 fail-fast）；级别枚举对齐 ZLToolKit LogLevel 名称。字段仅承载校验与默认值，日志通道按配置初始化随日志切片接入。
  5. **测试基建**：tests/CMakeLists 注入 `NEXALINK_CONFIG_SOURCE_DIR`（源码 config/ 路径）供示例配置集成测试读取；集成测试写 exe 目录验证缺省目录逻辑，QScopeGuard 清理，测试崩溃残留由构建目录重建消除。
- **调试记录**：首次全量测试出现 Debug-only flaky 堆损坏（0xc0000374，位置漂移：HEAD 崩 SessionLayer、改动版崩 Routing），Release 全绿。git stash 二分 + 单类复现定位为**增量构建产物污染**（CMake 重配置后混合产物）——clean-first 重建后 Debug 全量稳定全绿（连续 3 次），非代码缺陷。
- **挂账**：`--config-dir` 的 GUI 消费（Engine::start(configDir) 接线）随 ticket 17；日志通道按 log 段初始化随日志切片；clients.json 元数据消费随 GUI 展示切片。
