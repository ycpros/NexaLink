/**
 * @file TestMain.cpp
 * @brief 测试统一入口：聚合运行全部单元与集成测试类。
 *
 * QTEST_MAIN 每个进程仅限一个（否则 main 重复定义）；新增测试类时在本文件注册即可。
 * QCoreApplication 必须在测试类执行前创建——集成测试的真实 socket 客户端（QTcpSocket/QUdpSocket）
 * 的 waitFor* 阻塞等待依赖事件循环实例（spec：集成测试 test 进程内起真 TCP/UDP 服务器）。
 *
 * @project NexaLink Server
 */

#include <QtTest>

#include "Util/logger.h"  // ZLToolKit 日志（退出前显式释放 writer，规避静态析构顺序问题）

#include "ClientsConfigTest.h"
#include "ConfigPathsTest.h"
#include "ConfigWriterTest.h"
#include "ControlMessagesTest.h"
#include "FrameProtocolTest.h"
#include "MessageRegistryTest.h"
#include "RuleMatcherTest.h"
#include "ScaffoldTest.h"
#include "ServerConfigTest.h"
#include "SessionRegistryTest.h"
#include "integration/ConfigurationIntegrationTest.h"
#include "integration/LogEngineApiIntegrationTest.h"
#include "integration/PayloadRecordingIntegrationTest.h"
#include "integration/RoutingIntegrationTest.h"
#include "integration/SessionLayerIntegrationTest.h"
#include "integration/StatsEngineApiIntegrationTest.h"
#include "integration/TxCliIntegrationTest.h"

int main(int argc, char* argv[]) {
    // 事件循环实例：集成测试（QTcpSocket 等）必需；单元测试（纯逻辑）不受影响
    QCoreApplication app(argc, argv);
    int status = 0;  // 测试结果按位聚合：任一测试类失败即非零退出码（ctest 判定）
    ScaffoldTest scaffoldTest;              // 骨架占位测试：引擎版本常量
    FrameProtocolTest protocolTest;         // 帧协议测试：编解码/组帧器/UDP 解析
    ControlMessagesTest controlTest;        // 控制消息测试：5 条消息编解码与结构校验
    MessageRegistryTest registryTest;       // 消息 ID 注册表测试：分区判定与 ID→名称查询
    SessionRegistryTest sessionRegTest;     // 注册状态机测试：校验/踢旧/未注册拒绝
    RuleMatcherTest ruleMatcherTest;        // 路由规则匹配器测试：配置校验/匹配语义（ticket 13）
    ConfigWriterTest configWriterTest;      // 配置写回测试：键序/备份/原子写/校验失败不写盘（ticket 24）
    ServerConfigTest serverConfigTest;      // server.json 校验测试：recordMessagePayload/log 段（ticket 15）
    ClientsConfigTest clientsConfigTest;    // clients.json 校验测试：可选元数据（ticket 15）
    ConfigPathsTest configPathsTest;        // 配置路径拼接测试：平台无关 API（ticket 15）
    SessionLayerIntegrationTest sessionLayerTest;  // 会话层集成测试：真实 TCP/UDP 全流程（ticket 12）
    RoutingIntegrationTest routingTest;     // 路由层集成测试：多客户端按规则路由全场景（ticket 13）
    StatsEngineApiIntegrationTest statsTest;  // 统计与引擎公共 API 集成测试（ticket 14 验收）
    PayloadRecordingIntegrationTest recordTest;  // 报文记录与导出集成测试（ticket 22 验收）
    ConfigurationIntegrationTest configTest;  // 配置体系集成测试：示例配置开箱即跑（ticket 15 验收）
    TxCliIntegrationTest txCliTest;           // tx_cli 端到端集成测试：工具进程全链路（ticket 16 验收）
    LogEngineApiIntegrationTest logTest;      // 引擎日志通道集成测试：批量回调/级别映射（ticket 18 验收 7）
    status |= QTest::qExec(&scaffoldTest, argc, argv);
    status |= QTest::qExec(&protocolTest, argc, argv);
    status |= QTest::qExec(&controlTest, argc, argv);
    status |= QTest::qExec(&registryTest, argc, argv);
    status |= QTest::qExec(&sessionRegTest, argc, argv);
    status |= QTest::qExec(&ruleMatcherTest, argc, argv);
    status |= QTest::qExec(&configWriterTest, argc, argv);
    status |= QTest::qExec(&serverConfigTest, argc, argv);
    status |= QTest::qExec(&clientsConfigTest, argc, argv);
    status |= QTest::qExec(&configPathsTest, argc, argv);
    status |= QTest::qExec(&sessionLayerTest, argc, argv);
    status |= QTest::qExec(&routingTest, argc, argv);
    status |= QTest::qExec(&statsTest, argc, argv);
    status |= QTest::qExec(&recordTest, argc, argv);
    status |= QTest::qExec(&configTest, argc, argv);
    status |= QTest::qExec(&txCliTest, argc, argv);
    status |= QTest::qExec(&logTest, argc, argv);
    // 显式释放日志资源（writer 线程 + 挂载的 channels）：全局单例的静态析构顺序与 Qt
    // 清理顺序不可控，先于 main 返回完成 ZLToolKit Logger 的全部清理，避免退出阶段竞态。
    // 顺序约束：先置空 writer（日志线程 join 退出），再删通道——运行期删除通道与日志线程
    // 并发会破坏通道表（ticket 18 调试记录：writeChannels 遍历中增删 → SEGFAULT）
    toolkit::Logger::Instance().setWriter(nullptr);
    toolkit::Logger::Instance().del("TestLogCollector");
    toolkit::Logger::Instance().del("TestLogCollectorTxCli");
    toolkit::Logger::Instance().del("ConsoleChannel");
    toolkit::Logger::Instance().del("nexalink-gui");
    toolkit::Logger::Instance().del("nexalink-file");
    return status;
}
