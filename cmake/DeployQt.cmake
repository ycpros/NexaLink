# Qt 运行时部署（windeployqt 封装）。
#
# nexalink_deploy_qt(<target>)：为可执行目标注册 POST_BUILD 部署步骤：
#   1. windeployqt 把 Qt 运行库（exe + Qt6 DLL + platforms/ 插件等）部署到 exe 目录；
#   2. 复制 config/ 默认三份 JSON 到 exe 同目录（spec：配置默认 exe 同目录 + --config-dir 覆盖）。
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
    # 08 决策 6 的其余部署形态（install() 规则、tx_cli 同目录、--config-dir 运行时覆盖）
    # 随 19-deploy-wrapup ticket 落地，本切片不实现。
endfunction()
