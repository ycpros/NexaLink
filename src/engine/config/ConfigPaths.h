/**
 * @file ConfigPaths.h
 * @brief 配置路径构造：目录 + 文件名经 std::filesystem 平台无关拼接（跨平台纪律第 1 条）。
 *
 * @project NexaLink Server
 */

#pragma once

#include <filesystem>
#include <string>

namespace nexalink {

// 拼接配置文件路径（跨平台纪律第 1 条：路径一律平台无关 API 构造，无手写分隔符）。
// dir: 配置目录（可为空 → 相对路径；ZLToolKit exeDir 输出正斜杠风格，尾部分隔符有无均兼容）。
// fileName: 配置文件名（如 "server.json"）。
// 返回平台原生路径（Windows '\' / POSIX '/'），窄字符串编码与输入同通道——Windows 下
// 为 ANSI 代码页（exeDir 同通道，std::ifstream 窄路径原生打开，research/linux-support.md ②-1）。
inline std::string configFilePath(const std::string& dir, const std::string& fileName) {
    return (std::filesystem::path(dir) / fileName).string();
}

}  // namespace nexalink
