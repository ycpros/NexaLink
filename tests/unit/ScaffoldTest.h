/**
 * @file ScaffoldTest.h
 * @brief 骨架占位测试：验证测试目标与引擎库的链接链路。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 骨架占位测试：真实用例（帧编解码/路由匹配/注册状态机等）由后续切片填充。
// 本用例仅验证工程链路：Qt Test 骨架可用 + nexalink_engine 可链接。
class ScaffoldTest : public QObject {
    Q_OBJECT

private slots:
    // 引擎版本常量存在且符合语义化版本格式（x.y.z）
    void engineVersionIsSemver();
};
