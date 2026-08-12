# tx_cli：模拟客户端命令行工具（兼作集成测试对端与现场调试工具，spec「模拟客户端」）。
# 纯 C++17 不依赖 Qt（跨平台纪律：不依赖 GUI/控制台特定编码）；链接 nexalink_engine
# 复用协议编解码（FrameCodec/ControlMessages/MessageRegistry——协议单一来源不漂移），
# 网络层用 ZLToolKit TcpClient/UdpClient（经 engine 的 PUBLIC 属性传播头与库）。
add_executable(tx_cli
    main.cpp
    TxCliClient.cpp
    TxCliClient.h
)

target_link_libraries(tx_cli PRIVATE nexalink_engine)

# /W4（不开 /WX）：统一经 cmake/Warnings.cmake
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
nexalink_enable_warnings(tx_cli)
