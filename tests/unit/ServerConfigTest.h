/**
 * @file ServerConfigTest.h
 * @brief server.json 加载校验单元测试类：全字段解析与 recordMessagePayload/log 段校验（ticket 15）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// server.json 配置校验测试：ticket 15 补全字段（recordMessagePayload / log 段）的
// 解析、默认值与 fail-fast 错误路径，以及全字段示例的完整性（spec 配置层字段清单）。
// 入口在 TestMain.cpp 聚合注册。
class ServerConfigTest : public QObject {
    Q_OBJECT

private slots:
    void fullConfigWithLogLoads();        // 全字段（含 recordMessagePayload + log 段）→ 解析正确
    void optionalFieldsDefaulted();       // 无 recordMessagePayload / log → 默认值（false/info/128/30）
    void recordPayloadTypeFails();        // recordMessagePayload 非布尔 → 报错
    void logSectionTypeFails();           // log 非对象 / level 非字符串 / 缺滚动参数 → 报错
    void logLevelEnumFails();             // log.level 非枚举值 → 报错
    void logRangeFails();                 // fileMaxSizeMB / fileMaxCount 越界 → 报错
};
