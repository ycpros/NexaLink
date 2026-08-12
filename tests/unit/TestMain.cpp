/**
 * @file TestMain.cpp
 * @brief 单元测试统一入口：聚合运行全部测试类。
 *
 * QTEST_MAIN 每个进程仅限一个（否则 main 重复定义）；新增测试类时在本文件注册即可。
 *
 * @project NexaLink Server
 */

#include <QtTest>

#include "ControlMessagesTest.h"
#include "FrameProtocolTest.h"
#include "MessageRegistryTest.h"
#include "ScaffoldTest.h"
#include "SessionRegistryTest.h"

int main(int argc, char* argv[]) {
    int status = 0;  // 测试结果按位聚合：任一测试类失败即非零退出码（ctest 判定）
    ScaffoldTest scaffoldTest;          // 骨架占位测试：引擎版本常量
    FrameProtocolTest protocolTest;     // 帧协议测试：编解码/组帧器/UDP 解析
    ControlMessagesTest controlTest;    // 控制消息测试：5 条消息编解码与结构校验
    MessageRegistryTest registryTest;   // 消息 ID 注册表测试：分区判定与 ID→名称查询
    SessionRegistryTest sessionRegTest; // 注册状态机测试：校验/踢旧/未注册拒绝
    status |= QTest::qExec(&scaffoldTest, argc, argv);
    status |= QTest::qExec(&protocolTest, argc, argv);
    status |= QTest::qExec(&controlTest, argc, argv);
    status |= QTest::qExec(&registryTest, argc, argv);
    status |= QTest::qExec(&sessionRegTest, argc, argv);
    return status;
}
