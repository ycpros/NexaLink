/**
 * @file ScaffoldTest.cpp
 * @brief 骨架占位测试：验证测试目标与引擎库的链接链路。
 *
 * @project NexaLink Server
 */

#include <QtTest>

#include "engine.h"  // 占位断言使用引擎库公开符号，验证测试目标可链接 nexalink_engine

// 骨架占位测试：真实用例（帧编解码/路由匹配/注册状态机等）由后续切片填充。
// 本用例仅验证工程链路：Qt Test 骨架可用 + nexalink_engine 可链接。
class ScaffoldTest : public QObject {
    Q_OBJECT

private slots:
    // 引擎版本常量存在且符合语义化版本格式（x.y.z）
    void engineVersionIsSemver();
};

void ScaffoldTest::engineVersionIsSemver() {
    const QString version = QString::fromUtf8(nexalink::kEngineVersion);
    QVERIFY2(!version.isEmpty(), "引擎版本常量为空");
    // 语义化版本格式校验：数字.数字.数字
    const QRegularExpression semver(QStringLiteral("^\\d+\\.\\d+\\.\\d+$"));
    QVERIFY2(semver.match(version).hasMatch(),
             qPrintable(QStringLiteral("引擎版本格式非法: %1").arg(version)));
}

QTEST_MAIN(ScaffoldTest)

#include "ScaffoldTest.moc"
