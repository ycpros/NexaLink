/**
 * @file ClientsConfigTest.h
 * @brief clients.json 加载校验单元测试类：可选元数据（缺失/空允许，非法 fail-fast，ticket 15）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// clients.json 配置校验测试：ticket 15 验收——缺失/空均可正常启动（可选配置），
// 非空时结构校验（顶层对象/客户端 ID 键格式/元数据值对象）与元数据解析。
// 入口在 TestMain.cpp 聚合注册。
class ClientsConfigTest : public QObject {
    Q_OBJECT

private slots:
    void missingFileIsEmptyOk();       // 文件缺失 → 成功（空配置，可选文件语义）
    void emptyObjectOk();              // 空对象 {} → 成功（空配置，MVP 允许空）
    void validEntriesParsed();         // 合法条目 → 成功 + 元数据（name/type）解析
    void topLevelNotObjectFails();     // 顶层非对象（数组）→ 报错
    void invalidKeyFails();            // 键非合法客户端 ID → 报错
    void nonObjectValueFails();        // 值非对象 → 报错
};
