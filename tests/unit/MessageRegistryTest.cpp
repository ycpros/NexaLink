/**
 * @file MessageRegistryTest.cpp
 * @brief 消息 ID 注册表单元测试实现：三分区判定与内置 ID→名称查询。
 *
 * 覆盖 ticket 11 验收点 7：内置 ID→名称注册表（控制消息 5 条 + 业务示例 ID 区）可查询。
 *
 * @project NexaLink Server
 */

#include "MessageRegistryTest.h"

#include "protocol/MessageRegistry.h"  // 分区判定 / ID 常量 / 名称查询

using namespace nexalink;

// ---- 三分区判定 ----

// 0x0000 保留（非法 ID）
void MessageRegistryTest::classifyReserved() {
    QCOMPARE(static_cast<int>(classifyMessage(0x0000)), static_cast<int>(MessageClass::Reserved));
}

// 控制消息区边界：0x0001（注册请求）与 0x0FFF（区上限）均属控制区
void MessageRegistryTest::classifyControl() {
    QCOMPARE(static_cast<int>(classifyMessage(0x0001)), static_cast<int>(MessageClass::Control));
    QCOMPARE(static_cast<int>(classifyMessage(0x0005)), static_cast<int>(MessageClass::Control));
    QCOMPARE(static_cast<int>(classifyMessage(0x0FFF)), static_cast<int>(MessageClass::Control));
}

// 业务消息区边界：0x1000（区下限）与 0xEFFF（区上限）均属业务区
void MessageRegistryTest::classifyBusiness() {
    QCOMPARE(static_cast<int>(classifyMessage(0x1000)), static_cast<int>(MessageClass::Business));
    QCOMPARE(static_cast<int>(classifyMessage(0x1001)), static_cast<int>(MessageClass::Business));
    QCOMPARE(static_cast<int>(classifyMessage(0xEFFF)), static_cast<int>(MessageClass::Business));
}

// 用户自定义区边界：0xF000（区下限）与 0xFFFF（区上限）均属用户区
void MessageRegistryTest::classifyUserDefined() {
    QCOMPARE(static_cast<int>(classifyMessage(0xF000)), static_cast<int>(MessageClass::UserDefined));
    QCOMPARE(static_cast<int>(classifyMessage(0xFFFF)), static_cast<int>(MessageClass::UserDefined));
}

// ---- 内置 ID→名称注册表 ----

// 5 条控制消息名称全部可查询且准确（spec 控制消息表）
void MessageRegistryTest::lookupAllControlNames() {
    QCOMPARE(lookupMessageName(kMsgIdRegRequest).value_or(""), "RegRequest");
    QCOMPARE(lookupMessageName(kMsgIdRegResponse).value_or(""), "RegResponse");
    QCOMPARE(lookupMessageName(kMsgIdHeartbeat).value_or(""), "Heartbeat");
    QCOMPARE(lookupMessageName(kMsgIdHeartbeatAck).value_or(""), "HeartbeatAck");
    QCOMPARE(lookupMessageName(kMsgIdErrorReport).value_or(""), "ErrorReport");
}

// 业务示例 ID 区：完整表 6 项名称可查询且准确（spec 明示 3 项 + ticket 15 补全原型消息名 3 项，
// 数值分配见 spec Further Notes）
void MessageRegistryTest::lookupBusinessExamples() {
    QCOMPARE(lookupMessageName(kMsgIdPositionUpdate).value_or(""), "PositionUpdate");
    QCOMPARE(lookupMessageName(kMsgIdControlCommand).value_or(""), "ControlCommand");
    QCOMPARE(lookupMessageName(kMsgIdWeaponEvent).value_or(""), "WeaponEvent");
    QCOMPARE(lookupMessageName(kMsgIdFormationState).value_or(""), "FormationState");
    QCOMPARE(lookupMessageName(kMsgIdEntityState).value_or(""), "EntityState");
    QCOMPARE(lookupMessageName(kMsgIdTrackBatch).value_or(""), "TrackBatch");
}

// 未注册 ID（保留/区间边界/未分配业务 ID）→ nullopt，展示层显示原始十六进制
void MessageRegistryTest::lookupUnknownReturnsNullopt() {
    QVERIFY(!lookupMessageName(0x0000).has_value());
    QVERIFY(!lookupMessageName(0x1000).has_value());
    QVERIFY(!lookupMessageName(0x1003).has_value());  // ControlCommand(0x1002) 之后未分配
    QVERIFY(!lookupMessageName(0x1102).has_value());  // WeaponEvent(0x1101) 之后未分配
    QVERIFY(!lookupMessageName(0x1202).has_value());  // 状态区空隙（FormationState/EntityState 之间）
    QVERIFY(!lookupMessageName(0x2202).has_value());
    QVERIFY(!lookupMessageName(0xFFFF).has_value());
}

// 名称表与 ID 常量一致性：全部内置常量 ID 均可查到名称（11 项无缺项，与 lookupXxx 用例配合防漂移）
void MessageRegistryTest::lookupNamesMatchConstants() {
    const uint16_t ids[] = {kMsgIdRegRequest,   kMsgIdRegResponse, kMsgIdHeartbeat,
                            kMsgIdHeartbeatAck, kMsgIdErrorReport, kMsgIdPositionUpdate,
                            kMsgIdControlCommand, kMsgIdWeaponEvent, kMsgIdFormationState,
                            kMsgIdEntityState,  kMsgIdTrackBatch};
    int found = 0;
    for (uint16_t id : ids) {
        if (lookupMessageName(id).has_value()) {
            ++found;
        }
    }
    QCOMPARE(found, 11);
}
