# tx_cli：模拟客户端命令行工具（兼作集成测试对端与现场调试工具，spec「模拟客户端」）。
# 骨架阶段仅打印用法；连接/注册/心跳/发帧/模拟断线/解析失败帧等命令由后续切片实现。
# 不依赖 Qt（纯 C++17）；是否链接 nexalink_engine 由实现切片决定。
add_executable(tx_cli main.cpp)

# /W4（不开 /WX）：统一经 cmake/Warnings.cmake
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
nexalink_enable_warnings(tx_cli)
