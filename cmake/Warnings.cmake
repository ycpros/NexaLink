# 警告级别设置（各目标统一入口）。
#
# nexalink_enable_warnings(<target>)：MSVC 下为目标添加 /W4（不开 /WX，spec 定案）。
# 统一放此模块：避免每个目标 CMakeLists 重复同一段选项与坑位注释。
#
# 坑位记录：slash 风格 /W4 在 CMake 3.31 + Ninja 生成器下会被丢弃（警告级别选项被内部消费），
# 必须用 dash 风格 -W4（cl.exe 等价接受）；目标级添加避免传播到 FetchContent 引入的第三方目标。

function(nexalink_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE -W4)
    endif()
endfunction()
