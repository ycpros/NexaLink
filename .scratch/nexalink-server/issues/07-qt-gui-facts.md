# 07 - Qt 管理界面事实研究

Type: research
Status: resolved
Blocked by: (none)

## Answer

研究产出：`research/qt-gui-facts.md`（2026-08-11）。对设计有直接影响的结论：

1. **Qt 版本基线**：现行 LTS = **Qt 6.8**（商业支持至 2029-10，OSS 补丁已停）；6.9/6.10/6.11 均非 LTS；下一 LTS = 6.12（2026-10，最后支持 Win10 的版本）。Windows 上 Qt 6.8+ 仅支持 **MSVC 2022** / MinGW 13.1（Win10 1809+）。CMake 目标：Qt 6.8 LTS + MSVC 2022。
2. **图表方案（许可关键结论）**：Qt Charts = 「商业 OR GPL-3.0-only」——**闭源商用不可免费使用，从依赖中排除**；QCustomPlot 默认 GPLv3 同样不可用；Qwt = LGPL-2.1 + Qwt License 1.0 例外（静态链接豁免，仅需署名）→ 闭源商用可用，但版本节奏慢。**推荐：自绘 QPainter 折线图**（60 秒滚动流量图约 300–500 行：环形缓冲 + paintEvent + 10–20 Hz QTimer 合并刷新），零许可风险；需要现成组件时备选 Qwt。
3. **表格与日志**：客户端列表/日志统一 **QTableView + QAbstractTableModel**（QVector 数据 + beginInsertRows/dataChanged 批量通知 + setUpdatesEnabled 包裹 + QTimer 节流）；终端式日志 = QPlainTextEdit + setMaximumBlockCount(5k–10k) + appendPlainText（官方确认的高效组合）；工作线程严禁直碰控件。
4. **跨线程信号**：queued connection 投递到接收线程事件循环（接收方必须跑事件循环）；自定义参数类型需 Q_DECLARE_METATYPE + qRegisterMetaType；高频信号必须源端节流 + 接收端合并；moveToThread 的 QObject 须无 parent；QWidget 只能在主线程。
5. **图标与主题**：QStyle::standardIcon 约 79 个通用图标、无业务语义，不够用 → QRC 打包开源 SVG 图标集（核对其许可）；暗色主题 = **Fusion 风格 + 自定义暗色 QPalette**，Qt 6.5+ 可配合 QStyleHints::colorScheme() 跟随系统明暗。

## Question

Qt Widgets 管理界面的关键技术事实（联网查证）：

1. **Qt6 版本现状**：当前 LTS 版本号（2026 年 8 月时点）、Windows/MSVC 支持范围、Qt Charts 模块在 LTS 中的可用性。
2. **Qt Charts 许可**：Qt Charts 的许可条款（GPLv3 + 商业？）、对闭源商用项目的限制；替代图表方案（QCustomPlot 的许可——GPL/商业？）、自绘（QPainter 轻量折线图）的成本。本项目定位可能闭源，图表方案选型必须避开 GPL 传染。
3. **表格性能**：QTableWidget vs QTableView+QAbstractTableModel 对数百行客户端列表、数千行日志的刷新性能做法（批量更新、节流）；终端式日志视图（QPlainTextEdit 追加的优化、行数上限）。
4. **跨线程信号**：queued connection 的注意事项（参数类型需 Qt 元类型注册、高频率信号积压、事件循环阻塞时的行为）；QMetaObject::invokeMethod 与信号槽的取舍。
5. **图标与主题**：Qt6 内置图标资源（QStyle 标准图标）是否够用管理界面，还是需要自带图标集。

产出：`research/qt-gui-facts.md`，含许可结论（直接影响「CMake 工程结构」ticket 的依赖清单）。
