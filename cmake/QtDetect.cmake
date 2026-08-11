# Qt 安装路径探测（须在 find_package(Qt6) 之前 include）。
#
# 优先级：
#   1. 用户已显式设置 CMAKE_PREFIX_PATH —— 尊重，不做任何探测；
#   2. QT_ROOT 缓存变量或环境变量 —— 显式指定 Qt 安装目录（kit 根，如 .../msvc2022_64）；
#   3. 常见安装路径探测 —— 本机（D:/Software/Qt）与 CI（aqtinstall 默认 C:/Qt）开箱即用；
#   4. 均未命中 —— 保持原样，交给 find_package(Qt6) 的默认搜索并报错。

# 用户显式指定过 CMAKE_PREFIX_PATH（非空）则直接返回，避免覆盖用户意图
if(CMAKE_PREFIX_PATH)
    return()
endif()

# QT_ROOT 显式指定（缓存变量优先于环境变量）
set(_nexalink_qt_root "")
if(DEFINED QT_ROOT)
    set(_nexalink_qt_root "${QT_ROOT}")
elseif(DEFINED ENV{QT_ROOT})
    set(_nexalink_qt_root "$ENV{QT_ROOT}")
endif()

# 探测表：本机安装 + CI 安装（aqtinstall 默认布局 C:/Qt/6.8.3/msvc2022_64）。
# 命中判定：Qt6 CMake 包目录存在（lib/cmake/Qt6）。
# 注意：Qt 版本升级时需同步维护——本表、.github/workflows/ci.yml 的 aqtinstall 版本、
# 以及 gui/tests 的 find_package(Qt6 6.8) 版本约束，三处保持一致。
set(_nexalink_qt_candidates
    "${_nexalink_qt_root}"
    "C:/Qt/6.8.3/msvc2022_64"
    "C:/Qt/Qt6.8.3/6.8.3/msvc2022_64"
    "D:/Software/Qt/Qt6.8.3/6.8.3/msvc2022_64"
)

foreach(_candidate IN LISTS _nexalink_qt_candidates)
    if(_candidate AND EXISTS "${_candidate}/lib/cmake/Qt6")
        set(CMAKE_PREFIX_PATH "${_candidate}")
        message(STATUS "Qt 探测：命中 ${_candidate}（可用 QT_ROOT 环境变量覆盖）")
        break()
    endif()
endforeach()

# 清理局部变量，避免泄漏到调用方作用域
unset(_nexalink_qt_root)
unset(_nexalink_qt_candidates)
unset(_candidate)
