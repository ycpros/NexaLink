# Qt 运行时部署（windeployqt 封装）。
#
# nexalink_deploy_qt(<target>)：为可执行目标注册 POST_BUILD 部署步骤：
#   1. windeployqt 把 Qt 运行库（exe + Qt6 DLL + platforms/ 插件等）部署到 exe 目录；
#   2. 复制 config/ 默认三份 JSON 到 exe 同目录（spec：配置默认 exe 同目录 + --config-dir 覆盖）；
#   3. 复制 tx_cli 模拟客户端到 exe 同目录（ticket 08 决策 6：tx_cli 与 GUI 同目录，现场调试用）；
#   4. 注册 install() 规则：`cmake --install <build> --prefix <dir>` 即得完整发布目录
#      （无安装器——ticket 08 决策 6，install 仅是标准化拷贝入口，产物与 POST_BUILD 部署一致）。
# 产物目录可整体拷贝分发（ticket 08：无安装器）。
# Debug/Release 由 windeployqt 自动判定，部署对应配置的 Qt 运行库。

function(nexalink_deploy_qt target)
    if(NOT TARGET Qt6::windeployqt)
        message(FATAL_ERROR "nexalink_deploy_qt: 找不到 Qt6::windeployqt 目标，请先 find_package(Qt6)")
    endif()

    add_custom_command(
        TARGET ${target} POST_BUILD
        # --no-translations：MVP 无翻译资源，跳过部署省时；VC 运行库保留默认部署。
        # --debug/--release：按构建配置显式指定——windeployqt 自动探测在 Debug 构建下
        # 实测会错配 Release DLL（exe 依赖 Qt6Cored.dll 而目录里是 Qt6Core.dll），必须显式指定。
        COMMAND Qt6::windeployqt --no-translations
                $<$<CONFIG:Debug>:--debug>
                $<$<CONFIG:Release>:--release>
                $<$<CONFIG:RelWithDebInfo>:--release>
                $<$<CONFIG:MinSizeRel>:--release>
                $<TARGET_FILE:${target}>
        # 默认配置复制：仅三份 JSON（config/README.md 是仓库文档，不进分发目录）
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/config/server.json $<TARGET_FILE_DIR:${target}>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/config/clients.json $<TARGET_FILE_DIR:${target}>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/config/routes.json $<TARGET_FILE_DIR:${target}>
        COMMENT "windeployqt: 部署 Qt 运行时与默认配置到 exe 目录"
    )

    # tx_cli 同目录（ticket 08 决策 6）：模拟客户端不依赖 Qt，仅拷贝 exe 即可；
    # 运行时依赖（VC 运行库）由 windeployqt 部署的 vc_redist.x64.exe 覆盖，无需额外处理。
    # 顺序保证：本命令与上方 windeployqt 同为 POST_BUILD，按定义顺序执行（复制发生在部署后）；
    # add_dependencies 保证 ninja 先构建 tx_cli 再执行本复制（顶层 add_subdirectory 顺序：
    # tx_cli 先于 gui 处理，target 在 configure 时已存在）。
    if(TARGET tx_cli)
        add_dependencies(${target} tx_cli)
        add_custom_command(
            TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:tx_cli> $<TARGET_FILE_DIR:${target}>
            COMMENT "部署 tx_cli 模拟客户端到发布目录"
        )
    endif()

    # install() 规则：把整个发布目录（exe + Qt 运行库/插件 + 三份 JSON + tx_cli）安装到前缀。
    # 源为生成器表达式（构建树内的部署目录，install 时求值）；排除构建残留
    # （CMakeFiles/*_autogen 等）与仓库文档（README.md，config/README.md 不进分发目录）。
    # 注意：install 依赖目标已构建——windeployqt 的 POST_BUILD 步骤先行执行，目录内容即发布形态。
    install(DIRECTORY $<TARGET_FILE_DIR:${target}>/
        DESTINATION .
        PATTERN "CMakeFiles" EXCLUDE
        PATTERN "*_autogen*" EXCLUDE
        PATTERN "cmake_install.cmake" EXCLUDE
        PATTERN "CTestTestfile.cmake" EXCLUDE
        PATTERN "*.pdb" EXCLUDE
        PATTERN "*.log" EXCLUDE
        PATTERN "README.md" EXCLUDE
    )
endfunction()
