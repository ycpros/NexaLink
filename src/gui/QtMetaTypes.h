/**
 * @file QtMetaTypes.h
 * @brief 引擎事件负载的 Qt 元类型声明（Q_DECLARE_METATYPE 单一来源）。
 *
 * 为什么独立成头：AUTOMOC 把全部 moc 文件拼接为一个编译单元（mocs_compilation.cpp），
 * 编译顺序由文件排序决定——若某 moc 文件（如客户端管理页槽参数含 StatsSnapshot）先于
 * EngineBridge 的元类型声明展开，QMetaType::fromType<...>() 会先隐式实例化 QMetaTypeId，
 * 后续 Q_DECLARE_METATYPE 显式特化即冲突（MSVC C2908/C2766，ticket 18 调试记录）。
 * 独立头 + 所有使用事件类型的类头 include——任何 moc 文件展开时声明已就位，
 * 声明顺序与 moc 拼接顺序解耦。
 *
 * @project NexaLink Server
 */

#pragma once

#include <vector>

#include "engine.h"  // 事件负载类型定义（SessionEvent/StatsSnapshot/MessageLineEvent/LogLineEvent）

// 引擎事件负载注册为 Qt 元类型：queued connection 跨线程投递时 Qt 需按类型拷贝参数
//（research 4.2：Qt 6 仍需声明 + 运行期注册，缺省报 "Cannot queue arguments of type"；
// 运行期注册在 EngineBridge 构造完成——构造先于任何 connect）
Q_DECLARE_METATYPE(nexalink::SessionEvent)
Q_DECLARE_METATYPE(nexalink::StatsSnapshot)
Q_DECLARE_METATYPE(nexalink::MessageLineEvent)
Q_DECLARE_METATYPE(nexalink::LogLineEvent)
// 注：std::vector<LogLineEvent> 不做 Q_DECLARE_METATYPE——Qt6 对 STL 容器有内建元类型支持
//（元素类型注册后即可 queued 投递，重复声明会与内建特化冲突，C2908）
