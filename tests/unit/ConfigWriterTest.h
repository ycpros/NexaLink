/**
 * @file ConfigWriterTest.h
 * @brief 配置写回单元测试类：键序保持 / `.bak` 备份 / 原子写 / 校验失败不写盘（ticket 24/25）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 配置写回测试（ticket 24/25 清单）：writeJsonFileAtomic 原语（ordered_json 键序保持、`.bak`
// 备份与覆盖、原子写无临时文件残留、失败不破坏原文件）+ Engine::updateRoutes 写回路径
//（校验失败不写盘并定位到具体规则/字段、未知键保留、序列化形式与示例文件同形）+
// Engine::updateServerConfig 写回路径（ticket 25：恢复默认 = 写回内置默认值、校验失败
// 不写盘并定位字段、键序保持 + 未知键保留、损坏文件从零构造修复、合法写盘 + .bak）。
// 注：updateRoutes/updateServerConfig 用例直接构造 Engine（不 start——写回是文件层操作，
// 与运行状态无关，无网络交互，符合单元测试「纯 engine 不碰网络」边界）。入口在
// TestMain.cpp 聚合注册。
class ConfigWriterTest : public QObject {
    Q_OBJECT

private slots:
    void keyOrderPreserved();            // ordered_json 键序 → 写回后读回键序一致（保持）
    void backupCreated();                // 原文件存在 → 写回后 .bak 内容 = 旧内容
    void backupOverwritten();            // 多次写回 → .bak 始终为上一次旧内容（覆盖语义）
    void atomicWriteNoTmpLeft();         // 写回成功后同目录无 .tmp 残留（原子替换）
    void firstWriteNoBackup();           // 原文件不存在 → 首次写回不产生 .bak
    void failedWriteKeepsOriginal();     // 目标目录不存在 → 失败且不产生任何文件
    void updateRoutesRejectsInvalid();   // updateRoutes 控制区 ID → 错误定位 rules[i].msgId 且不写盘
    void updateRoutesPreservesDocument();  // 写回后：未知键保留、键序保持、序列化与示例同形
    void updateRoutesValidWritesFile();  // updateRoutes 合法规则 → 写盘成功 + .bak 备份生成
    void serverConfigRestoreDefaultWritesDefaults();  // updateServerConfig(ServerConfig{}) → 读回 == 内置默认值（ticket 25 恢复默认验收）
    void serverConfigRejectsInvalid();   // updateServerConfig 断线阈值 < 心跳周期 → 错误定位字段且不写盘
    void serverConfigPreservesDocument();  // 写回后：未知键保留、键序保持、损坏文件从零构造修复
    void serverConfigValidWritesFile();  // updateServerConfig 合法配置 → 写盘成功 + .bak 备份
};
