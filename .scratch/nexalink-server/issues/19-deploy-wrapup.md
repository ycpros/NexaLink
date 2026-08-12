# 19 — 部署验证与收尾

**What to build:** 让 MVP 具备可交付形态。交付：windeployqt 发布目录验证（拷贝到干净机器即可运行，含 Qt 运行时与插件）；跨平台纪律 8 条清单人工复核（路径 API/线程/socket 抽象/UTF-8/大小写敏感/Qt 组件声明/编译隔离/测试可移植）；README 完整说明（构建/运行/配置三文件/模拟客户端用法）；CI 全套跑绿（Windows job 执行完整构建 + 全部测试）。本片完成后：任何人按 README 可构建、运行并完成一次端到端演示。

**Blocked by:** 18 — 管理控制台：客户端与日志页

**Status:** done

- [x] 发布目录验证：windeployqt 部署后拷贝到干净位置即可启动（不依赖开发环境）
- [x] 三份 JSON 配置随发布目录提供，默认配置可直接运行
- [x] 跨平台纪律 8 条逐条人工复核通过（按 research/linux-support.md 清单），违规为零或已记录
- [x] README 完整：构建步骤（Presets）、运行方法、配置说明（三文件 + --config-dir）、模拟客户端用法示例
- [x] CI Windows job：配置→构建→单元+集成测试全绿
- [x] 完整验收演示：按 README 从零构建、启动、用模拟客户端完成注册与路由互通

## Comments

- 2026-08-12：已实施（/implement）。验收 6 项全部通过。交付：`cmake/DeployQt.cmake` 扩展（tx_cli 同目录部署 + `cmake --install` 规则——ticket 08 决策 6 的「其余部署形态」随本 ticket 落地）；顶层 `CMakeLists.txt` 子目录顺序调整（tx_cli 先于 gui，configure 时序前提）；`README.md` 重写（构建/运行/配置/测试/部署/端到端演示，不再是脚手架描述）；`docs/adr/0001-0003` 补齐（spec Further Notes 要求沉淀的 3 条 ADR，内容全部来自已有定案）。
- **验收记录**：
  1. **发布目录验证**：`cmake --install` 到独立前缀 → 目录含 nexalink_gui.exe/tx_cli.exe/Qt6 DLLs/platforms 等插件/d3dcompiler+dxcompiler/opengl32sw/vc_redist.x64.exe/三份 JSON，无构建残留（CMakeFiles/*_autogen/cmake_install.cmake/CTestTestfile.cmake 已排除）→ 拷贝到独立目录、默认 PATH（无 Qt/VS 路径）启动成功：进程存活、主窗口「NexaLink 管理控制台」出现、无缺 DLL 崩溃。
  2. **默认配置直接运行**：GUI 点击「启动服务器」→ TCP 9000 监听 + UDP 9001 绑定（默认 exe 同目录加载三份 JSON，无 --config-dir 干预）；示例路由规则（0x1001 AIR→DISPLAY 等）生效。
  3. **跨平台纪律 8 条复核**（逐条 grep/阅读）：①路径——全库无手写 `\` 拼接（ConfigPaths.h std::filesystem / engine.cpp toolkit::exeDir() / GUI --config-dir 注入）；②线程——无 std::thread/Sleep()，引擎 doDelayTask/EventPoller、GUI QTimer；③socket——无裸 sockaddr_in/in_addr/htons/inet_ntoa；④编码——全部源码 UTF-8 无 BOM（MSVC /utf-8），tx_cli 输出全 ASCII；⑤大小写——QRC alias（play/stop/server.svg）与磁盘文件、代码引用三处一致；⑥Qt 组件——find_package 显式列全（gui: Core/Gui/Widgets，tests: Core/Test/Network，无 Charts），JSON 配置非 QSettings，表格列宽自适应（无固定列宽）；⑦编译隔离——零 #ifdef _WIN32/windows.h/strcpy_s/_snprintf；⑧测试可移植——ConfigPathsTest 断言「可打开」而非分隔符字符串。**违规为零**。
  4. **README**：构建（Presets 两种生成器 + QT_ROOT 覆盖 + ZLToolKit 本地克隆覆盖）、测试（ctest preset）、运行（部署目录/构建目录/--config-dir）、端到端演示（终端 A/B 完整命令）、发布部署（install/VC 运行库说明）、目录结构、文档索引。
  5. **CI**：`.github/workflows/ci.yml`（已有）YAML 语法校验通过；Windows job 的命令序列（msvc-dev-cmd → aqtinstall Qt 6.8.3 → configure → build → ctest）本机等效执行全绿（Release ctest 73s 通过）；QtDetect 探测表命中 CI 布局 C:/Qt/6.8.3/msvc2022_64；Linux job 保持 `if: false`（MVP 验收后开启）。
  6. **端到端演示**（按 README 从 install 产物出发）：启动 GUI → 点击启动服务器 → 终端 A `--register DISPLAY-A DISPLAY 1 --heartbeat` → 终端 B `--register AIR-A AIR 0 --send 0x1001 A1B2C3D4 --send 0x1001 11223344` → 终端 A 打印两条 `recv 0x1001 PositionUpdate`（路由投递）✓ 心跳应答 rtt 0-1ms ✓ 注册应答 code=0 ✓ 退出码 0 ✓。
- **裁定记录（最小必要调整）**：
  1. **补写 docs/adr/ 3 条**（0001 控制消息同帧格式 / 0002 引擎纯 C++ 不依赖 Qt / 0003 单进程架构）：spec「Further Notes」明确要求「正式工程建立时」沉淀，工程已建立但长期欠账；本 ticket 收尾语义 + README 引用 docs/adr/，补写属最小必要（纯文档、内容全部提炼自已有定案，无新决策）。
  2. **ticket 18 未实施**（GUI 仅总览页，客户端/日志页无代码）：19 的 Blocked by 18 但状态 ready-for-agent；经核对 19 的 6 项验收均不依赖 18 的功能，README 如实描述 GUI 现状（「客户端管理页与系统日志页为后续切片」），不扩大范围实现 18。
  3. **VC 运行库形态**：windeployqt 默认 --compiler-runtime 部署 vc_redist.x64.exe（安装器）而非 DLL 拷贝；干净机器首次运行需执行该安装器，README 已说明。
  4. **CI 验证方式**：GitHub Actions 无法本地实跑，验证 = YAML 语法校验 + 命令序列本机等效执行全绿 + runner 镜像能力核对（windows-2022 自带 CMake/Ninja/Python；aqtinstall 布局命中 QtDetect）。
- **调试记录（关键根因，防回归）**：
  1. **if(TARGET tx_cli) 在 configure 时序上的坑**：原顶层顺序 engine→gui→tx_cli，src/gui 调用 nexalink_deploy_qt 时 tx_cli 目标尚不存在 → if(TARGET) 为假，tx_cli 复制命令静默不注册（构建成功但目录缺 tx_cli）。修复：顶层调整 add_subdirectory 顺序（tx_cli 先于 gui）+ add_dependencies 保证 ninja 先构建 tx_cli 再执行 POST_BUILD 复制。
  2. **install() 规则与 configure 时序**：install(DIRECTORY) 在 configure 时展开进 cmake_install.cmake——修改 DeployQt.cmake 后须重新 configure（cmake --build 触发）再 cmake --install，否则排除规则不生效（残留 cmake_install.cmake/CTestTestfile.cmake 混入安装产物）。
  3. **部署目录遗留 README.md**：构建目录存在历史遗留的 config/README.md 副本（DeployQt.cmake 注释明确「不进分发目录」），已清理并在 install PATTERN 中显式排除。
- **挂账**：GUI 客户端管理页与系统日志页（ticket 18）；Linux CI job 开启（MVP 验收后，去 `if: false` 即可，依赖安装步骤已写好）。
- **code review（2026-08-12，/code-review 双轴）**：Standards 轴 0 硬违规；Spec 轴实质缺口 1 项 + 文档瑕疵 2 处（已修）。审查后修正：README 演示命令路径改为部署目录 `build/windows-ninja-debug/src/gui/tx_cli.exe`（原为构建树 tools 目录，与发布形态不一致）；`cmake --install` 前置（须先构建，windeployqt POST_BUILD 先行）已注明。审查后补验：Debug 配置构建 + ctest 全套通过（部署目录含 tx_cli + 三份 JSON）。
- **审查挂账（非阻塞）**：
  1. **CI 真实 runner 验证**：GitHub Actions 无法本地触发，Windows job 全绿 = YAML 语法校验 + 命令序列本机等效执行（Release ctest 73s 通过）+ runner 镜像能力核对；首次 push 后应人工确认 ci.yml 实际运行结果。
  2. **Standards 轴 5 项轻微 smell**（均记录不返工）：DeployQt.cmake 的 copy_if_different 重复（4 处，可 foreach 收敛）；README 运行节与发布节对部署形态的重复描述（摘要 vs 操作，可接受）；函数名 nexalink_deploy_qt 职责已扩（头注释已声明）；if(TARGET tx_cli) 防御分支（有真实踩坑记录，issue 19 调试记录 1）；PATTERN EXCLUDE 集合若出现第二处 install 会重复。
  3. **ticket 18 阻塞链**：18 未实施（客户端/日志页），19 的 6 项验收经核对均不依赖 18；README 如实声明页面现状。
