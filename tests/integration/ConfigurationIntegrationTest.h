/**
 * @file ConfigurationIntegrationTest.h
 * @brief 配置体系集成测试类：示例配置开箱即跑 / --config-dir 生效 / 缺省目录 / clients.json 可选。
 *
 * @project NexaLink Server
 */

#pragma once

#include <memory>

#include <QtTest>

#include "engine.h"  // Engine（经公共 API 驱动，spec：测试 seam）

// 配置体系集成测试：覆盖 ticket 15 验收——默认三份示例配置（config/ 源码目录）直接启动
// 即可监听并按示例规则路由示例消息；--config-dir 指向的配置目录三份文件均从该目录加载
//（含 clients.json 缺失/非法两种边界）；缺省配置目录 = 可执行文件同目录（toolkit::exeDir）。
// 测试进程内起真 TCP 服务器，真实 socket 客户端断言网络行为（spec：好测试定义）。
// 入口在 TestMain.cpp 聚合注册。
class ConfigurationIntegrationTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();  // ZLToolKit 全局日志挂载（AsyncLogWriter，多 poller 并发日志安全）
    void init();          // 临时配置目录 + 空闲端口探测 + 引擎实例
    void cleanup();       // Engine::stop（幂等）+ 临时目录清理

    // 验收 1：示例配置（源码 config/ 三份文件，仅覆盖端口）直接启动，示例规则路由示例消息
    void sampleConfigStartsAndRoutes();
    // 验收 2：--config-dir 生效——server.json 缺失 → 启动失败（三份文件均从该目录加载）
    void configDirMissingServerJsonFails();
    // 验收 3：缺省配置目录 = 可执行文件同目录（exe 目录写入三份配置后 start("") 成功）
    void defaultConfigDirIsExeDir();
    // 验收 4：clients.json 缺失 → 正常启动（可选元数据）
    void clientsMissingStillStarts();
    // 验收 4b：clients.json 非法 → fail-fast（配置错误纪律，结构化错误）
    void invalidClientsJsonFailsStart();
    // 验收 5（ticket 25）：写回 → 重启 → 新配置生效——改端口后重启新端口监听、
    // 旧端口不再监听；运行中写回不做热生效（ADR 0004，旧端口仍监听）
    void serverConfigWriteBackTakesEffectAfterRestart();
    // 验收 5b（ticket 25）：校验失败不写盘 → 重启后旧配置仍生效（无任何行为副作用）
    void invalidServerConfigUpdateKeepsOldConfig();

private:
    // 读取源码 config/ 示例配置（server.json 覆盖 tcp/udp 端口为探测值），写入临时目录并启动；
    // 返回 start 结果（示例配置形状原样保留——含 recordMessagePayload/log 段与 3 条示例规则）
    bool startEngineWithSampleConfig();
    // 写 routes.json（固定组列表 SIM + 空规则）并启动引擎
    bool startEngineSimple();
    // 写 server.json（obj 即文件完整内容）并启动引擎；返回 start 结果
    bool startEngine(const QJsonObject& serverConfig);
    // 默认测试配置（探测端口；心跳加速版，与既有集成测试一致）
    QJsonObject defaultServerConfig() const;
    // 临时配置目录路径（server.json/routes.json/clients.json 所在）
    QString configDirPath() const;

    QTemporaryDir* m_tempDir = nullptr;           // 每用例独立临时配置目录
    std::unique_ptr<nexalink::Engine> m_engine;   // 引擎实例（每用例新建，stop 后丢弃）
    quint16 m_tcpPort = 0;                        // 探测的空闲 TCP 端口（Engine 监听用）
    quint16 m_udpPort = 0;                        // 探测的空闲 UDP 端口（Engine 监听用）
};
