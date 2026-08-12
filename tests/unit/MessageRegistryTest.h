/**
 * @file MessageRegistryTest.h
 * @brief 消息 ID 注册表单元测试类：三分区判定与内置 ID→名称查询。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 消息 ID 注册表测试：三分区边界（0x0000 保留 / 控制 / 业务 / 用户区）、
// 内置 ID→名称注册表可查询（控制消息 5 条 + 业务示例 6 项，ticket 15 补全）、未知 ID 返回 nullopt。
// 覆盖 ticket 11 验收点 7 与 ticket 15 内置业务示例 ID 表。入口在 TestMain.cpp 聚合注册。
class MessageRegistryTest : public QObject {
    Q_OBJECT

private slots:
    void classifyReserved();           // 0x0000 → Reserved（保留 ID）
    void classifyControl();            // 0x0001 / 0x0FFF 边界 → Control
    void classifyBusiness();           // 0x1000 / 0xEFFF 边界 → Business
    void classifyUserDefined();        // 0xF000 / 0xFFFF 边界 → UserDefined
    void lookupAllControlNames();      // 5 条控制消息名称可查询且准确
    void lookupBusinessExamples();     // 业务示例 6 项名称可查询且准确
    void lookupUnknownReturnsNullopt();  // 未注册 ID → nullopt（按原始十六进制展示）
    void lookupNamesMatchConstants();  // 名称表与 ID 常量一致（ID→名称双向核对）
};
