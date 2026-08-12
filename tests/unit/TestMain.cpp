/**
 * @file TestMain.cpp
 * @brief 单元测试统一入口：聚合运行全部测试类。
 *
 * QTEST_MAIN 每个进程仅限一个（否则 main 重复定义）；新增测试类时在本文件注册即可。
 *
 * @project NexaLink Server
 */

#include <QtTest>

#include "FrameProtocolTest.h"
#include "ScaffoldTest.h"

int main(int argc, char* argv[]) {
    int status = 0;  // 测试结果按位聚合：任一测试类失败即非零退出码（ctest 判定）
    ScaffoldTest scaffoldTest;      // 骨架占位测试：引擎版本常量
    FrameProtocolTest protocolTest;  // 帧协议测试：编解码/组帧器/UDP 解析
    status |= QTest::qExec(&scaffoldTest, argc, argv);
    status |= QTest::qExec(&protocolTest, argc, argv);
    return status;
}
