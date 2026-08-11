# Qt6 Widgets 管理界面关键技术事实

> 研究时间：2026-08-11。用途：NexaLink 通信服务器管理控制台（Qt6 Widgets，Windows，可能闭源商用）。
> 涉及：版本现状、图表许可选型、表格性能、跨线程信号、图标与暗色主题。

---

## 1. Qt 6 版本现状（截至 2026 年 8 月）

**结论：现行 LTS 是 Qt 6.8 LTS（商业支持至 2029-10-08）；6.9 / 6.10 / 6.11 均为非 LTS 普通版本。最新版本是 6.11.1（2026-05-13）。下一版 LTS 是 6.12（预计 2026 年 10 月发布）。Windows 上官方仅支持 MSVC 2022（Qt 6.8 起弃用 MSVC 2019）与 MinGW 13.1。**

关键版本时间线：

| 版本 | 发布日期 | LTS? | 商业支持结束 | OSS 用户支持结束 |
|---|---|---|---|---|
| 6.5 LTS | 2023-03-31 | 是 | 2026-03-31（已结束） | 2023-10-09 |
| 6.8 LTS | 2024-10-07 | **是（现行）** | **2029-10-08** | 2025-04-02 |
| 6.9 | 2025-04-02 | 否 | 2026-04-02（已结束） | 2025-10-07 |
| 6.10 | 2025-10-07 | 否 | 2026-10-07 | 2026-04-07（已结束） |
| 6.11 | 2026-03-23 | 否 | 2027-03-23 | 2026-09-22 |
| 6.12 | 预计 2026-10 | **下一个 LTS** | — | — |

要点：

- **LTS 政策变化（从 6.8 起）**：每个 LTS 商业支持期从 3 年延长到 **5 年**，新 LTS 每两年发布一次（每 4 个 minor 版本一个）。对开源用户，LTS 与普通版本待遇相同（OSS 补丁支持在下一版本发布时即结束）——LTS 的长期支持本质上是商业许可权益。
- **6.8 LTS 现状**：最新公开补丁 6.8.3（2025-03-26）；商业渠道 2026 年仍有后续补丁（聚合站点显示 2026-05 已有商业版 6.8.7，未逐条官方核实）。
- **6.9 不要用于新项目**：支持已全部到期。
- **Windows 支持范围**（Qt 6.11 官方页）：Windows 10 1809+ / Windows 11（x86_64）、Windows on ARM（ARM64）；编译器 MSVC 2022 与 MinGW-w64 13.1。**Qt 6.12 将是最后一个支持 Windows 10 的版本**。
- 6.8 官方支持矩阵：Windows 10 1809+、Windows 11、MSVC 2022（6.8 起不再提供 MSVC 2019 构建），安装包名 `win64_msvc2022_64`。

来源：
- https://endoflife.date/qt （版本/支持时间线）
- https://www.qt.io/blog/ensuring-product-longevity-with-qt-long-term-support （LTS 5 年政策）
- https://www.qt.io/development/qt-framework/qt-lts （LTS 产品页）
- https://www.qt.io/blog/qt-6.8-released （6.8 LTS 发布博客）
- https://doc.qt.io/qt-6.8/windows.html （Qt 6.8 Windows 平台页）
- https://doc.qt.io/qt-6/supported-platforms.html （Qt 6.11 支持平台页）
- https://lists.qt-project.org/pipermail/development/2025-September/046574.html （6.11 计划；6.12 为下一 LTS 的说法另见 Qt wiki 与开发邮件列表）

---

## 2. Qt Charts 许可与图表方案选型

**结论：Qt Charts 模块的许可为「商业 或 GPLv3」二选一，没有 LGPL 选项 —— 闭源商用不可免费使用（除非整个应用按 GPL 开源，或购买 Qt 商业许可）。推荐本项目的实时流量折线图采用自绘 QPainter 实现（零许可风险、成本低）；需要高级图表功能时备选 Qwt（免费、闭源商用可用）或购买 QCustomPlot 商业许可。**

### 2.1 Qt Charts —— 闭源商用不可用（免费情况下）

第一手来源：qtcharts 源码树（6.8 分支）的 REUSE.toml 中，源代码文件的许可表达式为 **`LicenseRef-Qt-Commercial OR GPL-3.0-only`**，全程没有 LGPL。官方文档许可页亦把 Qt Graphs（Qt Charts 的后续演进模块）列为 GPL-3.0-only；Qt 官方 FAQ 明确"部分模块开源用户仅提供 GPLv3"。

- 免费使用 Qt Charts = 整个产品必须按 GPLv3 开源（GPL 传染到你的应用代码）。
- 闭源商用：唯一合法途径是购买 Qt 商业许可（商业许可覆盖全部模块）。
- 补充：Qt Graphs 模块（Qt 6.8 起正式发布，Qt Charts 的演进方向）同样是 GPL-3.0-only / 商业，无 LGPL。

### 2.2 替代方案对比

| 方案 | 许可 | 免费闭源商用？ | 备注 |
|---|---|---|---|
| **Qt Charts / Qt Graphs** | 商业 或 GPLv3（无 LGPL） | **不可** | 除非购买 Qt 商业许可 |
| **QCustomPlot** | 默认 GPLv3；商业许可需联系作者购买（官网未公开定价） | **不可**（免费时）；购买商业许可后可 | 功能最全（缩放、多轴、图例、游标）；单文件/双文件库，易集成；其官网明确"Source codes and Software are licensed under the GNU GPL except as noted otherwise" |
| **Qwt** | LGPL-2.1 + Qwt License 1.0 例外（静态链接不视为衍生作品；子类化不视为衍生作品；仅需在程序中署名"based in part on the work of the Qwt project"） | **可（免费）** | 版本更新节奏慢：最新稳定版 6.3.0（SourceForge 发布，各发行版 2025 年起跟进打包）；官网称 develop 分支仍有活跃开发（支持 Qt ≥ 5.6、C++11），维护活跃度中等 |
| **自绘 QPainter 折线图** | 无第三方许可（自有代码） | **可（免费）** | 无依赖、无风险 |

### 2.3 自绘 60 秒滚动流量图的成本评估

对本项目场景（实时流量折线图，单/多系列，60 秒滚动窗口），自绘成本很低，约 **300–500 行**：

- 数据：环形缓冲区（`QVector` + 写指针）保存样本，容量 = 采样率 × 60（如 10 Hz × 60 s = 600 点/系列）。
- 绘制：`paintEvent` 里用 `QPainter` 画背景网格、坐标轴刻度、折线（`drawPolyline`），依据 `QStyleHints::colorScheme()` 或自定义暗色调色板取色。
- 刷新：`QTimer` 以 10–20 Hz 调 `update()`（Qt 自动合并同帧的多个重绘请求，天然节流）；数据由工作线程通过低频信号（或共享缓冲区 + 定时拉取）送入。
- 收益：零许可风险、完全掌控暗色主题观感、无第三方依赖、单文件即可。

### 2.4 明确推荐（含许可结论）

1. **首选：自绘 QPainter 折线图** —— 闭源商用可用（无第三方代码），实现成本低，满足 60 秒滚动图需求。
2. 备选一：**Qwt** —— 免费、**闭源商用可用**（LGPL + 例外），适合需要现成坐标轴/缩放/图例组件、不想写绘图代码的情况；注意其版本节奏慢。
3. 备选二：**QCustomPlot 商业许可** —— 需付费（价格未公开，须联系作者），闭源商用可用；免费 GPLv3 版本**不可**用于闭源商用。
4. **不建议：Qt Charts / Qt Graphs** —— 未购买 Qt 商业许可时，闭源商用不可用（GPLv3 传染）。

来源：
- https://raw.githubusercontent.com/qt/qtcharts/6.8/REUSE.toml （qtcharts 源码许可，第一手）
- https://doc.qt.io/qt-6/licensing.html （Qt 模块许可总览）
- https://www.qt.io/development/download-open-source （官方 FAQ："部分模块仅 GPLv3"）
- https://www.qcustomplot.com/index.php/license （QCustomPlot 官方许可页）
- https://qwt.sourceforge.io/qwtlicense.html （Qwt License 1.0 全文，第一手）
- https://qwt.sourceforge.io/ （Qwt 主页：最新 6.3.0、develop 分支活跃开发）

---

## 3. 表格性能：QTableWidget vs QTableView + 自定义 Model

**结论：客户端列表（几百行）与日志（数千行）都应使用 QTableView + QAbstractTableModel 自定义模型，不要用 QTableWidget（每个单元格是一个独立 QTableWidgetItem 对象，行数一上来就内存爆炸、更新卡顿）。日志若只需纯文本展示，优先 QPlainTextEdit + setMaximumBlockCount。两者都靠「批量通知 + 节流」保证流畅。**

### 3.1 为什么不用 QTableWidget

- QTableWidget 每格一个 `QTableWidgetItem` 对象：1 万行 × 10 列 ≈ 10 万个对象；50 万行实测可达 1.2 GB 内存、UI 冻结 12 秒级。
- 更新视图时按单元格逐个触发重绘，无法批量。

### 3.2 QTableView + QAbstractTableModel 的正确用法

- 实现 `rowCount()` / `columnCount()` / `data()` 三个纯虚函数即可；数据存在模型外（如 `QVector` 结构体数组），视图只渲染可见区域（惰性取数），内存与总行数解耦——百万行也只需几 MB。
- **批量插入**：插入数据用 `beginInsertRows()` … `endInsertRows()` 包裹一次，视图只重绘一次；批量更新用 `dataChanged(topLeft, bottomRight, roles)` 通知指定区域。
- **批量加载时**：`setUpdatesEnabled(false)` 关刷新 → 批量填数据 → 重新 `setUpdatesEnabled(true)` 并一次 `update()`。
- 其他优化：固定行高（`verticalHeader()->setDefaultSectionSize()`）、`QStyledItemDelegate` 做自定义绘制（不要逐格放控件）、`QSortFilterProxyModel` 做排序过滤。
- **节流**：高频状态刷新（在线/离线/流量计数）不要在每次数据到达时立刻通知视图——用 QTimer 合并（如 100–250 ms 一次批量 `dataChanged`），或在槽里缓存最新值、用 `QTimer::singleShot(0, ...)` 延迟到事件循环空闲时更新。

### 3.3 日志视图

- **纯文本日志（推荐）**：`QPlainTextEdit` + `setMaximumBlockCount(N)` + `appendPlainText()`。官方文档原文：*"The combination of setMaximumBlockCount() and appendPlainText() turns QPlainTextEdit into an efficient viewer for log text."*（该组合使 QPlainTextEdit 成为高效的日志文本查看器）。默认值 0 = 不限行数，日志场景应设为 5 000–10 000。
- 追加性能注意：多次 `appendPlainText` 前先拼成一个 `QString` 一次追加；不要用 `setPlainText(toPlainText()+…)`（整篇重排，卡死元凶）；设 `setReadOnly(true)`。
- 行数上限防内存无限增长：`maximumBlockCount` 超限自动从头部删旧行（会禁用撤销/重做）。
- **结构化日志（带时间/级别/来源列，需着色/过滤）**：用 QTableView + 自定义 model，行数 1 万级完全没问题；同样需要行数上限（如 `beginRemoveRows` 截断头部）。
- 跨线程：QPlainTextEdit/QTableView 都不是线程安全的，**严禁在工作线程直接 append**——用信号槽（queued connection）或 `QMetaObject::invokeMethod` 切回 GUI 线程。

来源：
- https://doc.qt.io/qt-6/model-view-programming.html （模型/视图架构，惰性取数）
- https://doc.qt.io/qt-6/qabstractitemmodel.html （beginInsertRows/dataChanged 信号）
- https://doc.qt.io/qt-6/qplaintextedit.html （setMaximumBlockCount 官方原文、默认值 0）
- https://forum.qt.io/topic/111706/large-set-of-data-in-qtableview/16 （大表实践）

---

## 4. 跨线程信号：queued connection 注意事项

**结论：queued connection 的本质是把信号参数拷贝后打包成 QMetaCallEvent 投递到接收线程的事件循环，由接收线程执行槽——接收线程必须运行事件循环，否则事件永远不派发。自定义参数类型需要 Q_DECLARE_METATYPE 声明 + qRegisterMetaType 运行时注册（Qt 6 仍然需要，缺省时运行时报 "Cannot queue arguments of type ..."）。高频信号必须源端节流 + 接收端合并，否则 GUI 线程积压卡死。**

### 4.1 机制与前提

- `Qt::AutoConnection`（默认）：发射时判断发送/接收对象所在线程，跨线程自动转 queued。
- 接收方必须运行事件循环（GUI 线程天然有；工作线程需 `QThread::exec()` / `thread->start()`）。
- 槽在接收线程执行，不在发射线程执行；发射与 `connect()` 本身线程安全。

### 4.2 自定义参数类型的注册（Qt 6）

- **`Q_DECLARE_METATYPE(MyType)`**（头文件，编译期声明）+ **`qRegisterMetaType<MyType>()`**（运行期，在第一次连接之前调用，如 main() 或构造函数）。
- Qt 6 下仍需要注册：缺省时运行时错误 `QObject::connect: Cannot queue arguments of type 'MyType' (Make sure 'MyType' is registered using qRegisterMetaType())`。注意报错类型带 `*` 时需注册指针类型 `qRegisterMetaType<MyType*>()`。
- Qt 6.5+ 对 QObject 派生类等部分类型放宽了 Q_DECLARE_METATYPE 的要求，但保守做法仍是「声明 + 注册」都写上（也兼容 Qt 5）。

### 4.3 高频信号的积压问题

- 每发一次信号 = 一个 QMetaCallEvent 入队 + 参数拷贝；若 GUI 线程繁忙/阻塞（如正在做整表刷新），事件持续堆积，解阻后一次性批量处理，表现为界面卡顿、假死数秒、内存增长。
- **缓解（按优先级）**：
  1. **源端节流**：工作线程按固定节拍发信号（如 QTimer 10–60 Hz），而不是每个样本都发；中间样本直接丢弃。
  2. **接收端合并**：槽内只存"最新值"，用 `QTimer::singleShot(0, ...)` 或 5 ms 单次定时器延迟到事件循环空闲时统一更新 UI——多次信号折叠成一次重绘（与 `QWidget::update()` 的重绘合并同理）。
  3. **批量载荷**：把一批样本打包成 `QVector` 一次发送，或只传指针/`QSharedPointer`（避免逐次拷贝大数据）。
  4. 流量图 10–20 Hz 的信号频率足以支撑 60 秒滚动图，不需要更高。

### 4.4 QMetaObject::invokeMethod vs connect

- 两者底层是同一机制（投递 QMetaCallEvent）。`invokeMethod(obj, functor, Qt::QueuedConnection)` 适合一次性/动态发起的跨线程调用（含 lambda）；参数同样需要 metatype 注册。
- 持续的数据流用 `connect`（可配合 `Qt::UniqueConnection` 防重连）；一次性通知用 `invokeMethod` 更省样板代码。二者的共同前提都是接收方事件循环在跑。

### 4.5 moveToThread 的正确组合

```cpp
auto* worker = new Worker;                 // 必须无 parent
worker->moveToThread(&thread);
connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
thread.start();                            // 启动工作线程的事件循环
```

- 带 parent 的对象不能 moveToThread；不要把 QThread 对象作为 worker 的 parent。
- 工作线程对象与 GUI 的交互一律走信号槽（自动 queued）或 `invokeMethod`，**绝不允许工作线程直接触碰 QWidget**（QWidget 及其子类只能从主线程使用）。
- 退出顺序：先 `thread.quit()`，再 `thread.wait()`；`deleteLater()` 依赖事件循环，必须在 quit 之前完成信号清理。

来源：
- https://doc.qt.io/qt-6/threads-qobject.html （queued connection 机制、moveToThread、事件循环要求、QWidget 仅主线程）
- https://doc.qt.io/qt-6/qt.html#ConnectionType-enum （连接类型语义）
- https://doc.qt.io/qt-6/qmetatype.html （metatype 注册）
- https://forum.qt.io/topic/164126/is-q_declare_metatype-still-necessary （Qt 6 注册要求讨论）
- https://forum.qt.io/topic/46946/dropping-signals （高频信号积压与"无法选择性丢包"）
- https://doc.qt.io/qt-6/qmetaobject.html#invokeMethod （invokeMethod）

---

## 5. 图标与暗色主题

**结论：QStyle::standardIcon 只有约 79 个标准图标且外观随平台样式变化，覆盖对话框/标题栏/箭头/媒体等基础场景，远不够管理界面的侧边栏导航、业务按钮、状态标签——应通过 QRC 打包一组 SVG 图标（注意图标集自身的许可）或使用字体图标库。暗色主题的现成做法是「Fusion 风格 + 自定义暗色 QPalette」在 QApplication 上设置；Qt 6.5+ 可用 QStyleHints::colorScheme() 跟随系统明暗并响应切换。**

### 5.1 标准图标够用吗？

- `QStyle::standardIcon()` 的 `StandardPixmap` 枚举约 79 个图标，分类：标题栏按钮、消息框 4 种、文件对话框（驱动器/目录/文件）、方向箭头、媒体控制、工具栏/标签页关闭按钮等。
- 问题：**没有业务语义图标**（无"服务器/终端/图表/日志/设置"这类管理界面必备图标）；图形由当前 QStyle 决定，Windows 原生风格下是系统图标，不同平台/风格外观不一致；深色/浅色自适应依赖样式。
- `QIcon::fromTheme()` 在 Windows 上默认不可用（官方文档：默认仅 X11 支持主题图标）——除非你自己打包一个 Freedesktop 规范的图标主题（含 index.theme）并 `setThemeSearchPaths()` + `setThemeName()`，代价不低。
- **推荐做法**：选一套开源许可的 SVG 图标集（如 Tabler、Feather、Material Icons 等，注意各自许可证，需与闭源商用兼容），放入 QRC，用 `QIcon(":/icons/server.svg")` 直接加载；高 DPI 交给 Qt 的 SVG 缩放。备选：字体图标（Font Awesome 经 QFontIcon 之类封装）。

### 5.2 暗色主题

- **最稳做法（不依赖版本）**：`QApplication::setStyle("Fusion")` + 手写暗色 `QPalette` 并 `qApp->setPalette(dark)`（在创建任何 widget 之前）。Fusion 风格完全按 palette 渲染，支持任意自定义调色；设置 Window、Base、AlternateBase、Text、Button、Highlight、HighlightedText、Disabled 组等角色即可。原生 Windows（UxTheme）风格**不理会自定义 palette**，无法做暗色。
- **Qt 6.5+ 系统级方案**：`QStyleHints::colorScheme()` 返回当前系统明暗（Qt::ColorScheme::Dark/Light），`colorSchemeChanged` 信号响应切换；官方 6.5 博客明确"Windows 上应用可轻易支持暗色模式"（配合 Fusion）。注意：Windows 原生风格不跟随暗色，必须用 Fusion；macOS 原生风格自动跟随。
- 实践组合：Fusion + 根据 `colorScheme()` 选择暗/亮 palette 并监听切换信号；避免大面积 stylesheet（主题切换时难维护），QSS 只做点缀。
- 第三方控件（如 Qwt）按 palette 绘制，Fusion 暗色下同样适配。

来源：
- https://doc.qt.io/qt-6/qstyle.html （StandardPixmap 枚举全清单）
- https://doc.qt.io/qt-6/qicon.html#fromTheme （"By default, only X11 will support themed icons"）
- https://www.qt.io/blog/qt-6.5-lts-released （Qt 6.5 官方博客：Windows 暗色模式 + colorScheme）
- https://doc.qt.io/qt-6/qstylehints.html#colorScheme-prop （colorScheme 属性/信号）

---

## 6. 对本项目的影响（行动项汇总）

1. **Qt 版本**：选用 **Qt 6.8 LTS + MSVC 2022**（商业支持至 2029-10，6.9/6.10/6.11 均非 LTS；若项目计划 2026 年 10 月后定型，可评估直接上 6.12 LTS）。Windows 10 1809+/11、MSVC 2022 即官方支持矩阵。注意 6.8 的 OSS 补丁支持已结束，长期维护依赖商业许可或自行跟进。
2. **图表**：**自绘 QPainter 折线图**（环形缓冲 + paintEvent + 10–20 Hz QTimer 刷新），闭源商用零风险。不引入 Qt Charts/Qt Graphs（GPLv3 传染，闭源商用不可用）；需要现成图表组件时选 **Qwt**（LGPL+例外，免费闭源可用）或购买 QCustomPlot 商业许可。若公司整体购买 Qt 商业许可，Qt Charts 自动解禁。
3. **表格**：客户端列表与日志表格统一 **QTableView + QAbstractTableModel**（数据存 QVector 结构体），批量 `beginInsertRows`/`dataChanged`，状态刷新用 QTimer 合并；纯文本日志用 **QPlainTextEdit + setMaximumBlockCount(5000–10000) + appendPlainText**，工作线程只发信号，不碰控件。
4. **线程**：网络/日志工作对象 moveToThread + queued 信号回 GUI；自定义参数类型记得 `Q_DECLARE_METATYPE` + `qRegisterMetaType`；流量/日志信号源端节流（≤ 60 Hz，流量图 10–20 Hz 足够），GUI 侧合并更新，防止事件积压。
5. **图标与主题**：不依赖 standardIcon/fromTheme；QRC 打包开源 SVG 图标集（核对其许可）。暗色主题 = Fusion + 自定义暗色 QPalette，按 `QStyleHints::colorScheme()` 跟随系统并可切换。
