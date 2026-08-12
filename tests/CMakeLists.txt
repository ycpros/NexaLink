# nexalink_tests：测试目标（ctest 注册）。
#
# 布局（ticket 08）：
#   unit/         纯 engine 单元测试（帧编解码/路由匹配/注册状态机，不碰网络）
#   integration/  集成测试（test 进程内起真 TCP/UDP 服务器全流程）
# main 唯一性：QTEST_MAIN 每进程仅限一个，测试类统一在 unit/TestMain.cpp 注册聚合运行；
# 新增测试类 = 新增 .h/.cpp 对（类声明入 .h）+ TestMain.cpp 注册一行。
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Test Network)

set(CMAKE_AUTOMOC ON)

# GLOB + CONFIGURE_DEPENDS：新测试文件零配置接入（骨架阶段文件增长频繁）
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/*.cpp"
)

add_executable(nexalink_tests ${TEST_SOURCES})

# 测试根目录入 include 路径：unit/TestMain.cpp 跨目录引用 integration/ 测试类头
target_include_directories(nexalink_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Qt6::Network：集成测试的真实 TCP/UDP 测试客户端（spec：好测试用真实 socket 连接引擎）
target_link_libraries(nexalink_tests PRIVATE
    nexalink_engine
    Qt6::Core
    Qt6::Test
    Qt6::Network
)

# 配置集成测试读取源码 config/ 示例配置（验证「示例配置开箱即跑」，ticket 15 验收）：
# 源码目录经编译宏注入。CMAKE_SOURCE_DIR 为 CMake 正斜杠路径，作 C++ 字符串字面量安全
#（反斜杠会被当作转义序列）
target_compile_definitions(nexalink_tests PRIVATE
    NEXALINK_CONFIG_SOURCE_DIR="${CMAKE_SOURCE_DIR}/config")

# /W4（不开 /WX）：统一经 cmake/Warnings.cmake
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
nexalink_enable_warnings(nexalink_tests)

# ctest 注册：ctest --preset <test-...> 或 ctest -R nexalink_tests 运行
add_test(NAME nexalink_tests COMMAND nexalink_tests)

# 运行期 Qt DLL 解析：开发机与 CI 的 Qt bin 未必在 PATH（0xc0000135 即缺 DLL），
# 经 Qt6::qmake 定位 bin 目录，用 ENVIRONMENT_MODIFICATION 前置注入 ctest 环境
# （path_list_prepend 保留原 PATH 且按平台处理分隔符——Windows ; / Linux :）。
get_target_property(_qmake_location Qt6::qmake IMPORTED_LOCATION_RELEASE)
if(NOT _qmake_location)
    get_target_property(_qmake_location Qt6::qmake IMPORTED_LOCATION)
endif()
if(_qmake_location)
    get_filename_component(QT_BIN_DIR "${_qmake_location}" DIRECTORY)
    set_tests_properties(nexalink_tests PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT_BIN_DIR}")
endif()
unset(_qmake_location)
unset(QT_BIN_DIR)
