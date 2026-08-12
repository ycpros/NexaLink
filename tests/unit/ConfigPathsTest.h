/**
 * @file ConfigPathsTest.h
 * @brief 配置路径构造单元测试类：平台无关拼接（跨平台纪律第 1 条，ticket 15 验收）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QtTest>

// 配置路径拼接测试：configFilePath 经 std::filesystem 构造路径（无手写分隔符），
// 兼容目录有无尾分隔符（ZLToolKit exeDir 输出正斜杠 + 尾分隔符）。
// 断言不比较含平台路径分隔符的原始字符串（跨平台纪律第 8 条）——以「拼接结果可打开
// 目标文件」为行为断言，Windows/Linux 通吃。入口在 TestMain.cpp 聚合注册。
class ConfigPathsTest : public QObject {
    Q_OBJECT

private slots:
    void joinProducesOpenablePath();   // 目录 + 文件名 → 拼接结果可打开目标文件
    void trailingSepTolerated();       // 目录带 '/' / '\\' 尾分隔符 → 同样可打开
    void emptyDirIsRelative();         // 空目录 → 相对路径（文件名本身，无分隔符）
};
