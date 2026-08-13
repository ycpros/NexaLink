/**
 * @file ConfigWriter.h
 * @brief 配置写回原语：ordered_json 键序保持 + `.bak` 备份 + 原子写（routes.json / server.json 共用）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <string>

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：ordered_json（键序保持，spec：写回键序保持）

namespace nexalink {

// 原子写回 JSON 配置文件（ticket 24 消息路由页 / ticket 25 服务器配置页共享原语，
// spec：在线编辑写回文件——ordered_json 键序保持 + .bak 备份 + 原子写，重启生效，ADR 0004）。
// 职责边界：本函数只做写盘（备份 + 原子替换）；「保存前校验」由调用方执行
//（各配置文档的校验链：routes.json 见 validateRoutesConfig，与启动校验同一套——校验失败不写盘
// 由调用方流程保证：先校验、失败即返回，本函数不会收到未校验文档）。
// path: 目标文件路径（如 routes.json / server.json）；doc: 新文档（nlohmann::ordered_json——
// 对象键序按调用方构造顺序保持；调用方读取现有文件时用 ordered_json 读入即天然保留原键序）；
// error: 失败详情（中文，含失败步骤；成功时清空）。
// 流程（任一步失败即中止且原文件保持无损）：
//   ① 原文件存在 → std::filesystem::copy_file 备份为 <path>.bak（覆盖旧备份；copy 而非
//      rename——备份失败时原文件未动，无「备份后原文件缺失」窗口）；
//   ② 新文档 dump(2)（缩进 2，UTF-8 无 BOM——跨平台纪律）写同目录临时文件 <path>.tmp；
//   ③ flush + 关闭成功 → std::filesystem::rename 替换原文件（POSIX 语义：目标存在则原子覆盖）；
//   ④ ②/③ 失败 → best-effort 清理临时文件后返回 false。
// 线程安全：本函数不做并发互斥（配置写回由调用方串行化——GUI 保存按钮单线程触发）。
bool writeJsonFileAtomic(const std::string& path, const nlohmann::ordered_json& doc,
                         std::string& error);

}  // namespace nexalink
