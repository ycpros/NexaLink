/**
 * @file SessionRegistryTest.h
 * @brief 注册状态机与单 ID 单会话注册表单元测试类。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 注册状态机测试：未注册拒绝（错误码 6）、注册校验（ID 2 / 分组 3 / 版本 1）、
// 身份锁定、同 ID 踢旧、断开清理、32B 边界（ticket 11 验收点 2–6）。
// 入口在 TestMain.cpp 聚合注册。
class SessionRegistryTest : public QObject {
    Q_OBJECT

private slots:
    void rejectUnregisteredBusiness();         // 未注册会话业务/用户区消息 → 错误码 6
    void controlMessagesAllowedWhenUnregistered();  // 未注册会话控制消息可处理（不拒绝）
    void reservedIdRejected();                 // 保留 ID（0x0000）→ 错误码 5
    void registerSuccessLocksIdentity();       // 合法注册成功并锁定身份（双向查询一致）
    void registerInvalidClientId();            // 字符集/长度非法 → 错误码 2，身份不锁定
    void registerGroupNotFound();              // 分组非法/不存在 → 错误码 3
    void duplicateRegisterKicksOld();          // 同 ID 重复注册：新成功、旧被踢、单 ID 单会话
    void kickedSessionCleanupKeepsNew();       // 被踢旧会话断开清理不误删顶替者身份
    void removeSessionReleasesIdentity();      // 断开清理释放身份，可被重新注册
    void versionMismatchReturnsError1();       // 帧版本不符 → 错误码 1 + 服务器版本号，连接不中断
    void identifierLengthBoundary();           // 长度边界：1B/32B 成功、33B 拒绝（ID 与分组）
    void isValidIdentifierCases();             // 静态校验函数：合法/非法字符集逐项
    void registeredSessionAllowsBusiness();    // 已注册会话业务消息可处理（放行路由层）
    void sameHandleReregisterUpdates();        // 同句柄重复注册：覆盖更新分组/类型，不踢自己
    void sameHandleReregisterDifferentId();    // 同句柄换 ID 重注册：旧 ID 释放，无孤儿条目
};
