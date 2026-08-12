cmake_minimum_required(VERSION 3.24)

# NexaLink：基于 ZLToolKit 的通用通信服务器（TCP/UDP 二进制消息路由）+ Qt Widgets 管理控制台（单进程）。
# 本文件是工程根：五目标（nexalink_engine 静态库 / nexalink_gui / tx_cli / nexalink_tests / ZLToolKit 第三方）。
project(NexaLink VERSION 0.1.0 LANGUAGES CXX)

# ---- 语言与运行时基线 ----

# C++17：ZLToolKit（C++11+）与 Qt6 的公约数（spec「构建与部署」定案）
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC 动态运行时：Release 用 /MD、Debug 用 /MDd——与 Qt 官方 MSVC 构建的 CRT 选择一致。
# 关键约束：跨 DLL 边界传递 std::string（如 QString::toStdString() 由 Qt DLL 内部构造返回）
# 时，调用方与 Qt DLL 的 CRT/STL（_ITERATOR_DEBUG_LEVEL）必须匹配，否则 Debug 下数据损坏
#（ticket 12 集成测试定位：Debug 构建曾因 /MD + Qt Debug DLL 混合导致 toStdString 返回空并崩溃）。
# 经 generator expression 按配置求值（VS2022 多配置生成器同样适用）。
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# 源码按 UTF-8 解析（跨平台纪律：源码文件一律 UTF-8）。
# MSVC 默认按系统代码页（中文系统 936/GBK）解析无 BOM 的 UTF-8 源码，中文注释会乱码甚至破坏解析。
# 注意：/W4 警告级别用 target_compile_options 加在各目标上（避免传播到 FetchContent 的 ZLToolKit）。
if(MSVC)
    add_compile_options(/utf-8)
endif()

# ---- Qt 安装路径探测 ----
# 必须在 find_package(Qt6) 之前：QT_ROOT（缓存/环境变量）优先，其次常见安装路径探测
include(cmake/QtDetect.cmake)

# ---- 第三方：ZLToolKit（FetchContent 固定版本）----
include(FetchContent)

# 兼容两种覆盖变量名：官方 FETCHCONTENT_SOURCE_DIR_<name> 与 ticket 08 文档使用的
# CMAKE_FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT——指向本地克隆（如 D:\Workspace\OpenSource\ZLToolKit）时跳过下载，
# 支持离线构建（验收项：本地克隆覆盖路径生效，离线可构建）
if(DEFINED CMAKE_FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT)
    set(FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT "${CMAKE_FETCHCONTENT_SOURCE_DIR_ZLTOOLKIT}")
endif()

# ZLToolKit 按静态库构建（BUILD_SHARED_LIBS=OFF）：与引擎静态库同一部署形态，避免额外 DLL。
# 注意：须在 FetchContent_MakeAvailable 之前设置——ZLToolKit 的 option() 不覆盖已定义变量。
# 本工程其余目标均显式指定 STATIC/可执行类型，不受该全局默认影响。
set(BUILD_SHARED_LIBS OFF)

# 已拉取的依赖不再检查上游更新：版本锁定 + 重复配置/离线缓存友好
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

# ZLToolKit 可选项显式关闭（spec 定案：MVP 无 TLS、无数据库需求——SqlPool 不启用）：
# 避免本机（装有 MySQL/OpenSSL）与 CI 构建行为不一致、产物意外引入第三方 DLL 依赖。
set(ENABLE_OPENSSL OFF CACHE BOOL "ZLToolKit: OpenSSL 非本项目依赖（MVP 无 TLS）" FORCE)
set(ENABLE_MYSQL OFF CACHE BOOL "ZLToolKit: MySQL 非本项目依赖（SqlPool 不启用）" FORCE)

# 固定版本：上游仓库当前无 tag，采用研究基线 commit（research/zltoolkit-deep-dive.md @ 00f5652，
# 即当前 master HEAD）；后续如需跟随上游，改 GIT_TAG 即可。
FetchContent_Declare(
    ZLToolKit
    GIT_REPOSITORY https://github.com/ZLMediaKit/ZLToolKit.git
    GIT_TAG 00f56528d28b5f4aaa94c175fe90ea9bdab4b17f
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(ZLToolKit)

# ---- 工程目标 ----
# ctest 注册（enable_testing 须在 add_subdirectory(tests) 之前）
enable_testing()

# 子目录顺序：tx_cli 先于 gui——发布目录部署（cmake/DeployQt.cmake）复制 tx_cli 到
# GUI exe 同目录（ticket 08 决策 6），configure 时 tx_cli 目标须已存在（add_dependencies 前提）
add_subdirectory(src/engine)
add_subdirectory(tools/tx_cli)
add_subdirectory(src/gui)
add_subdirectory(tests)
