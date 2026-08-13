/**
 * @file ConfigWriter.cpp
 * @brief 配置写回原语实现：备份 → 临时文件写入 → 原子替换（任一步失败原文件无损）。
 *
 * @project NexaLink Server
 */

#include "ConfigWriter.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>  // std::exception（filesystem 操作异常捕获）

namespace nexalink {

// 原子写回 JSON 配置文件（流程见头文件注释；异常统一捕获为失败详情返回——
// filesystem 操作抛 filesystem_error，写入失败走流状态检查，两类错误路径语义一致）
bool writeJsonFileAtomic(const std::string& path, const nlohmann::ordered_json& doc,
                         std::string& error) {
    error.clear();
    const std::filesystem::path target(path);
    const std::filesystem::path backup = std::filesystem::path(path + ".bak");  // 旧内容备份
    const std::filesystem::path tmp = std::filesystem::path(path + ".tmp");     // 原子替换中转
    // 步骤 1：原文件存在 → 备份（copy_file 覆盖旧备份；copy 而非 rename——本步骤失败时
    // 原文件未动，后续步骤全部中止也不会破坏现状；首次写回无原文件则跳过备份）
    if (std::filesystem::exists(target)) {
        std::error_code ec;
        std::filesystem::copy_file(target, backup, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            error = "备份原文件失败（.bak）: " + ec.message();
            return false;
        }
    }
    // 步骤 2：新文档序列化（缩进 2；UTF-8 无 BOM——跨平台纪律第 2 条）写临时文件。
    // dump(2) 与启动读取兼容（JSON 语法无关缩进）；流以二进制打开避免平台换行转换
    //（JSON 字符串内换行转义受 nlohmann 控制，文本/二进制输出等价，二进制更确定）
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "创建临时文件失败: " + path + ".tmp";
            return false;
        }
        out << doc.dump(2);
        out.flush();
        if (!out) {
            // 写入失败（磁盘满/权限）：清理临时文件后返回（原文件未动）
            std::error_code ec;
            std::filesystem::remove(tmp, ec);  // best-effort：残留清理失败不回传（主错误优先）
            error = "写入临时文件失败: " + path + ".tmp";
            return false;
        }
    }
    // 步骤 3：原子替换（POSIX 语义：目标存在则覆盖；Windows 下目标被占用时失败——
    // 如编辑器打开着原文件，报错提示用户关闭后重试，原文件无损）
    try {
        std::filesystem::rename(tmp, target);
    } catch (const std::exception& ex) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);  // best-effort：替换失败清理中转文件
        error = std::string("替换原文件失败: ") + ex.what();
        return false;
    }
    return true;
}

}  // namespace nexalink
