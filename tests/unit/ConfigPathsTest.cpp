/**
 * @file ConfigPathsTest.cpp
 * @brief 配置路径构造单元测试实现：平台无关拼接（跨平台纪律第 1 条）。
 *
 * @project NexaLink Server
 */

#include "ConfigPathsTest.h"

#include <fstream>

#include <QFile>
#include <QTemporaryDir>

#include "config/ConfigPaths.h"  // configFilePath（配置路径平台无关拼接）

using namespace nexalink;

// ---- 用例 ----

// 目录（无尾分隔符）+ 文件名 → 拼接结果可打开目标文件（std::ifstream 原生打开——
// 跨平台行为断言，不比较分隔符字符串，纪律第 8 条）
void ConfigPathsTest::joinProducesOpenablePath() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.path() + QStringLiteral("/server.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{}");
    file.close();
    // dir.path() 为 Qt 原生路径（Windows 反斜杠）；configFilePath 按平台归一化拼接
    const std::string joined = configFilePath(dir.path().toStdString(), "server.json");
    std::ifstream in(joined);
    QVERIFY(in.good());
}

// 目录带尾分隔符（'/' 与 '\\' 两种写法）→ 拼接结果同样可打开（不产生双分隔符歧义）
void ConfigPathsTest::trailingSepTolerated() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.path() + QStringLiteral("/routes.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{}");
    file.close();
    // ZLToolKit exeDir 输出正斜杠 + 尾分隔符（research/zltoolkit-deep-dive.md）；两种写法都兼容
    const std::string base = dir.path().toStdString();
    QVERIFY(std::ifstream(configFilePath(base + "/", "routes.json")).good());
    QVERIFY(std::ifstream(configFilePath(base + "\\", "routes.json")).good());
}

// 空目录 → 相对路径（文件名本身，无分隔符成分；Windows/Linux 断言均安全）
void ConfigPathsTest::emptyDirIsRelative() {
    QCOMPARE(configFilePath("", "server.json"), std::string("server.json"));
}
