/**
 * @file ScaffoldTest.cpp
 * @brief 骨架占位测试实现：引擎版本常量断言。
 *
 * @project NexaLink Server
 */

#include "ScaffoldTest.h"

#include "engine.h"  // 占位断言使用引擎库公开符号，验证测试目标可链接 nexalink_engine

void ScaffoldTest::engineVersionIsSemver() {
    const QString version = QString::fromUtf8(nexalink::kEngineVersion);
    QVERIFY2(!version.isEmpty(), "引擎版本常量为空");
    // 语义化版本格式校验：数字.数字.数字
    const QRegularExpression semver(QStringLiteral("^\\d+\\.\\d+\\.\\d+$"));
    QVERIFY2(semver.match(version).hasMatch(),
             qPrintable(QStringLiteral("引擎版本格式非法: %1").arg(version)));
}
