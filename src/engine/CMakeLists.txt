# nexalink_engine：引擎静态库（纯 C++17，不依赖 Qt）。
#
# 目录规划（ticket 08）——各子目录由后续切片填充，当前以 .gitkeep 保留结构：
#   protocol/  帧编解码、FrameAssembler、控制消息
#   session/   ServerSession/UdpSession（ZLToolKit 子类）
#   router/    规则匹配、目标展开、投递（ticket 13）
#   stats/     计数器、处理延迟、1s 快照（ticket 14）
#   log/       日志管道：GUI 日志通道（缓冲/限频/批量分发，ticket 18）
#   config/    三份 JSON 加载与校验（nlohmann/json；server.json 会话字段已接入，其余随 ticket 15）
add_library(nexalink_engine STATIC
    engine.cpp
    engine.h
    HexFormat.h
    protocol/FrameCodec.cpp
    protocol/FrameCodec.h
    protocol/FrameAssembler.cpp
    protocol/FrameAssembler.h
    protocol/ProtocolException.cpp
    protocol/ProtocolException.h
    protocol/MessageRegistry.cpp
    protocol/MessageRegistry.h
    protocol/Identifier.h
    protocol/ControlMessages.cpp
    protocol/ControlMessages.h
    record/PayloadRecorder.cpp
    record/PayloadRecorder.h
    session/SessionRegistry.cpp
    session/SessionRegistry.h
    session/ServerSession.cpp
    session/ServerSession.h
    router/RuleMatcher.cpp
    router/RuleMatcher.h
    router/Router.cpp
    router/Router.h
    stats/Stats.cpp
    stats/Stats.h
    log/GuiLogChannel.cpp
    log/GuiLogChannel.h
    config/ServerConfig.cpp
    config/ServerConfig.h
    config/ClientsConfig.cpp
    config/ClientsConfig.h
    config/ConfigPaths.h
    config/JsonFileLoader.h
    config/ConfigWriter.cpp
    config/ConfigWriter.h
)

# 公共头路径：下游 include <engine.h> / <protocol/...> 等
target_include_directories(nexalink_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# 第三方头（nlohmann/json，vendored 于 third_party/）：
# 按 SYSTEM 引用——第三方头不参与本工程 /W4 警告策略
target_include_directories(nexalink_engine SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/third_party)

# ZLToolKit：库目标单一（BUILD_SHARED_LIBS=OFF 静态），头文件/编译宏由 PUBLIC 属性传播
target_link_libraries(nexalink_engine PUBLIC ZLToolKit)

# /W4（不开 /WX）：统一经 cmake/Warnings.cmake（见该模块的 slash 风格坑位记录）
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
nexalink_enable_warnings(nexalink_engine)
