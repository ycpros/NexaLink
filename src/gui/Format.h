/**
 * @file Format.h
 * @brief 总览页展示格式化工具：字节/速率/时长/延迟/吞吐/失败率的统一人类可读格式。
 *
 * 全部函数为内联（类内定义式）：GUI 侧纯展示格式，无状态、无跨模块依赖；
 * 口径与 spec/引擎快照字段一致（字节 = 完整线上帧字节数，延迟 = 微秒）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <QLocale>  // QLocale（千分位分组符号）
#include <QString>

#include <cstdint>  // uint8_t（客户端类型展示入参）

namespace nexalink_gui {

// 字节数人类可读（B/KB/MB/GB，保留 1 位小数，如 "12.4 MB"；小于 1024 显示整数 B）。
// 展示辅助，不参与任何计算口径。
inline QString formatBytes(uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0) {
        return QString::number(bytes) + QStringLiteral(" B");
    }
    return QString::number(value, 'f', 1) + QStringLiteral(" ") + units[unit];
}

// 字节速率（同 formatBytes 加 "/s"，如 "12.4 MB/s"；总览页接收/发送速率卡与流量图 Y 轴刻度）
inline QString formatBytesPerSec(uint64_t bytesPerSec) {
    return formatBytes(bytesPerSec) + QStringLiteral("/s");
}

// 时长（秒 → "HH:MM:SS"，如 "00:47:32"；服务器实例卡运行时长；仅向上取整展示，不四舍五入）
inline QString formatDuration(uint64_t seconds) {
    const uint64_t h = seconds / 3600;
    const uint64_t m = (seconds % 3600) / 60;
    const uint64_t s = seconds % 60;
    return QStringLiteral("%1:%2:%3")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

// 处理延迟（微秒 → 毫秒/微秒，如 "24 ms" / "800 µs"；实例卡平均与最大延迟；
// 引擎快照延迟字段量纲为微秒，spec：解析→路由完成处单调时钟计时）
inline QString formatLatencyUs(uint64_t us) {
    if (us >= 1000) {
        return QString::number(static_cast<double>(us) / 1000.0, 'f', us % 1000 == 0 ? 0 : 1) +
               QStringLiteral(" ms");
    }
    return QString::number(us) + QStringLiteral(" µs");
}

// 消息吞吐（条/秒，千分位分组，如 "4,216/s"；实例卡消息吞吐与消息速率）。
// 千分位经 QLocale 系统分组符号（跨平台纪律：不手写分隔符，避免区域假设）
inline QString formatMessagesPerSec(uint64_t perSec) {
    return QLocale().toString(static_cast<qlonglong>(perSec)) + QStringLiteral("/s");
}

// 解析失败率（百分比，2 位小数，如 "0.03%"；失败数/总帧数口径，GUI 侧由快照序列计算）
inline QString formatRatePercent(double rate) {
    return QString::number(rate * 100.0, 'f', 2) + QStringLiteral("%");
}

// 客户端类型展示名（注册载荷枚举 → 中文名：0=仿真节点/1=显示终端/2=传感器/3=通用；
// 未知枚举值与未注册（kClientTypeUnknown 哨兵）显示「—」——
// 引擎只给原始枚举字节，中文名映射归展示层（spec：类型列注册客户端显示中文类型名，
// 未注册显示「—」；数值与 protocol/ControlMessages.h ClientType 枚举一致）
inline QString formatClientType(uint8_t clientType) {
    switch (clientType) {
    case 0:
        return QStringLiteral("仿真节点");
    case 1:
        return QStringLiteral("显示终端");
    case 2:
        return QStringLiteral("传感器");
    case 3:
        return QStringLiteral("通用");
    default:
        return QStringLiteral("—");
    }
}

}  // namespace nexalink_gui
