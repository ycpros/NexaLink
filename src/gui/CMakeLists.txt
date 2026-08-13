# nexalink_gui：管理控制台可执行（Qt Widgets，单进程与引擎共存）。
# 依赖组件：Core/Gui/Widgets——无 Charts（GPL-3.0-only 许可排除，流量图自绘 QPainter，research/qt-gui-facts.md）。
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets)

# AUTOMOC/AUTORCC：QObject 元对象编译 + QRC 资源打包（spec：AUTOMOC/AUTORCC 开启）
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# WIN32：GUI 子系统（无控制台窗口）
# ticket 17 新增文件（EngineBridge 桥接 / OverviewPage 总览页 / StatCard / TrafficChart 自绘流量图 /
# ClientsTableModel / Theme 暗色主题 / resources.qrc 图标——AUTORCC 编译资源）；
# ticket 18 新增（ClientsPage 客户端管理页 / ClientsPageModel 表格模型与过滤代理 / LogsPage 系统日志页）；
# ticket 20 新增（PlaceholderPage 占位页——消息路由/服务器配置两页占位）；
# ticket 21 新增（MessageTerminal 彩色标签终端共用组件 / MonitorPage 消息监控页）；
# ticket 23 新增（RoutesPage 消息路由页 / RoutesTableModel 规则表模型——只读五列 + 禁用行标灰）；
# ticket 25 新增（ServerConfigPage 服务器配置页——server.json 全字段表单 + 即时校验 + 写回重启生效）
add_executable(nexalink_gui WIN32
    main.cpp
    MainWindow.cpp
    MainWindow.h
    PlaceholderPage.cpp
    PlaceholderPage.h
    EngineBridge.cpp
    EngineBridge.h
    OverviewPage.cpp
    OverviewPage.h
    ClientsPage.cpp
    ClientsPage.h
    ClientsPageModel.cpp
    ClientsPageModel.h
    LogsPage.cpp
    LogsPage.h
    MonitorPage.cpp
    MonitorPage.h
    MessageTerminal.cpp
    MessageTerminal.h
    RoutesPage.cpp
    RoutesPage.h
    RoutesTableModel.cpp
    RoutesTableModel.h
    RuleEditDialog.cpp
    RuleEditDialog.h
    ServerConfigPage.cpp
    ServerConfigPage.h
    StatCard.cpp
    StatCard.h
    TrafficChart.cpp
    TrafficChart.h
    ClientsTableModel.cpp
    ClientsTableModel.h
    Theme.cpp
    Theme.h
    Format.h
    resources.qrc
)

target_link_libraries(nexalink_gui PRIVATE
    nexalink_engine
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)

# /W4（不开 /WX）：统一经 cmake/Warnings.cmake
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
nexalink_enable_warnings(nexalink_gui)

# windeployqt 部署（POST_BUILD）：exe 目录即为可运行分发目录
include(${CMAKE_SOURCE_DIR}/cmake/DeployQt.cmake)
nexalink_deploy_qt(nexalink_gui)
