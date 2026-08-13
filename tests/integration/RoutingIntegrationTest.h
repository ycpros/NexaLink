/**
 * @file RoutingIntegrationTest.h
 * @brief 路由层集成测试：多客户端注册后按规则路由的全部场景（ticket 13 验收 10 项）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QtTest>

#include "engine.h"  // Engine（经公共 API 驱动，spec：测试 seam）

// 路由层集成测试：覆盖 ticket 13 验收清单——规则按优先级首条命中 / 单播·组播·广播投递 /
// 目标混写去重 / 来源三态 / 通配与控制区豁免 / defaultAction 三种 / 配置校验报错（fail-fast）/
// 命中规则可观测 / 注册分组校验共用。测试进程内起真 TCP 服务器（Engine::start + 临时配置目录），
// 多个真实 socket 客户端注册后按规则收发，断言网络行为与路由日志。入口在 TestMain.cpp 聚合注册。
class RoutingIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（LDebug 级别收集，路由日志断言依赖）
    void init();          // 临时配置目录 + 空闲端口探测 + Engine 实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 验收 1：规则按优先级首条命中，一个消息一个确定结果（乱序写入验证排序）
    void priorityFirstMatchWins();
    // 验收 2：单播（目标为客户端 ID）/ 组播（目标为组名）/ 广播（目标 ALL）三种投递正确
    void unicastGroupcastBroadcastDelivery();
    // 验收 3：目标数组混写（组+成员）去重后每会话只收一份
    void mixedTargetsDedup();
    // 验收 4：来源匹配——客户端 ID 精确 / 组名匹配组全部成员 / 来源空 = 任意
    void sourceMatchingVariants();
    // 验收 5：通配符 "*" 匹配全部业务区消息；控制区消息永不进路由
    void wildcardMsgIdAndControlExemption();
    // 验收 6a：未匹配消息 defaultAction=drop——丢弃，无投递
    void defaultActionDrop();
    // 验收 6b：未匹配消息 defaultAction=broadcast——广播全部（不含来源）
    void defaultActionBroadcast();
    // 验收 6c：未匹配消息 defaultAction=log——只记日志不转发
    void defaultActionLog();
    // 验收 7：规则中出现控制区消息 ID：启动配置校验报错（fail-fast），错误信息含规则位置
    void controlMsgIdInRuleFailsStart();
    // 验收 8：routes.json 非法（缺 groups / 规则字段错 / 目标指向不存在组）启动校验报错
    void invalidRoutesConfigFailsStart();
    // 验收 9：命中规则可观测——路由日志携带命中规则（优先级 + 序号）
    void matchedRuleObservable();
    // 验收 10：组列表与注册校验共用——注册时分组名不存在于组列表即拒绝（错误码 3）
    void registrationGroupNotInListRejected();
    // 补充：UDP 会话与 TCP 同一路由路径（spec：UDP 与 TCP 同一解析器/处理，双协议覆盖）
    void udpRoutingDelivers();
    // 补充：targets 显式含来源客户端 ID 时来源保留（spec 02 配套定案，非隐含展开的排除）
    void explicitSourceInTargetsDelivered();
    // 补充（ticket 23）：enabled=false 规则不投递——消息跳过禁用规则走 defaultAction
    void disabledRuleNotDelivered();
    // 补充（ticket 23）：禁用规则 + defaultAction=broadcast——广播全量而非禁用规则单播目标
    void disabledRuleFallsToDefaultBroadcast();
    // 补充（ticket 24）：写回 → 重启 → 新规则生效——改规则后路由行为变化（完整运维路径）
    void routeWriteBackTakesEffectAfterRestart();
    // 补充（ticket 24）：禁用规则写回 → 重启 → 禁用生效（enabled 切换的写回链路全语义）
    void routeWriteBackDisablesRuleAfterRestart();
    // 补充（ticket 24）：校验失败不写盘——错误定位到具体规则字段，重启后旧规则仍生效
    void invalidRouteUpdateKeepsOldConfig();
    // 补充（ticket 24 修复）：routeConfig() 快照内容与启动加载的 routes.json 一致
    //（ticket 23 遗留：快照赋值在 move 之后恒空——快照内容断言回归防线）
    void routeConfigSnapshotMatchesLoadedConfig();

private:
    // 写 server.json + routes.json（routesJson 为 routes.json 完整内容）并启动引擎
    bool startEngine(const QJsonObject& serverConfig, const QString& routesJson);
    // 默认测试配置（加速版心跳：周期 1s / 阈值 4s；与会话层集成测试一致）
    QJsonObject defaultServerConfig() const;
    // 默认 routes.json（固定组列表 SIM/RADAR/DISPLAY + defaultAction drop + 空规则）
    QString defaultRoutesJson() const;
    // 临时配置目录路径（server.json/routes.json 所在）
    QString configDirPath() const;

    QTemporaryDir* m_tempDir = nullptr;           // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;   // 引擎实例（每用例新建，stop 后丢弃）
    quint16 m_tcpPort = 0;                        // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                        // 探测的空闲 UDP 端口（Engine 监听用）
    std::shared_ptr<class TestLogCollector> m_log;      // ZLToolKit 日志收集（LDebug 级别，路由日志断言）
    std::shared_ptr<class EventCollector> m_events;     // 引擎会话事件收集（可选断言）
};
