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

#include <QDateTime>  // QDateTime（消息行时间戳 → 本地时间展示）
#include <QLocale>    // QLocale（千分位分组符号）
#include <QString>

#include <cstdint>  // uint8_t（客户端类型展示入参）

#include "engine.h"               // MessageLineEvent / MessageDirection（消息行展示格式化入参）
#include "protocol/MessageRegistry.h"  // lookupMessageName（消息 ID → 名称映射）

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

// 消息 ID 十六进制展示形式（"0x1001"，4 位补零小写 hex 前缀 0x；spec：监控显示）。
// 单一来源：消息名展示与监控页消息 ID 子串过滤共用（ticket 22 提取——原三处复刻）
inline QString formatMsgIdHex(uint16_t msgId) {
    return QStringLiteral("0x%1").arg(msgId, 4, 16, QLatin1Char('0'));
}

// 消息名展示（内置 ID→名称注册表映射；未知 ID 显示 "0xXXXX" 原始形式，spec：监控显示）。
// 原为 OverviewPage 静态成员，ticket 21 消息监控页共用后上移本头（单一来源）
inline QString formatMessageName(uint16_t msgId) {
    const auto name = nexalink::lookupMessageName(msgId);
    if (name) {
        return formatMsgIdHex(msgId) + QLatin1Char(' ') +
               QString::fromUtf8(name->data(), static_cast<int>(name->size()));
    }
    return formatMsgIdHex(msgId);
}

// 消息行时间展示（事件自带服务器毫秒时钟 → 本地时区 "HH:mm:ss.zzz"；引擎与 GUI 同进程，
// 时钟一致——用事件时间戳而非 GUI 当前时间，忠实展示引擎事件时刻，ticket 21）
inline QString formatMessageTime(uint64_t timestampMs) {
    return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(timestampMs))
        .toString(QStringLiteral("HH:mm:ss.zzz"));
}

// 消息行正文展示（总览页实时消息终端与消息监控页共用，ticket 21）：
// RX 行：「0x1001 PositionUpdate  seq=7  len=6  src=SIM-01  616263646566  → 2 targets…」
//（消息 ID 与名称 / 序号 / 长度 / 来源客户端 / 截断 hex / 结果描述；空字段省略——不显示
// 占位噪音）；
// SYS 行：失败描述即正文（msgId/seq/Len/hex 无意义恒为空，展示层不显示空字段）
inline QString formatMessageLineBody(const nexalink::MessageLineEvent& line) {
    if (line.direction == nexalink::MessageDirection::Sys) {
        // SYS 事件行：失败描述即正文（方向标签由终端组件着色，正文不再重复语义）
        return QString::fromStdString(line.detail);
    }
    QString body = formatMessageName(line.msgId);
    body += QStringLiteral("  seq=%1  len=%2").arg(line.seq).arg(line.payloadLen);
    if (!line.sourceClientId.empty()) {
        body += QStringLiteral("  src=%1").arg(QString::fromStdString(line.sourceClientId));
    }
    if (!line.payloadHex.empty()) {
        body += QStringLiteral("  %1").arg(QString::fromStdString(line.payloadHex));
    }
    body += QStringLiteral("  %1").arg(QString::fromStdString(line.detail));
    return body;
}

}  // namespace nexalink_gui
