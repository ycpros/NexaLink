/**
 * @file engine.cpp
 * @brief 引擎库骨架实现：版本常量定义与第三方头接入验证。
 *
 * @project NexaLink Server
 */

#include "engine.h"

#include <nlohmann/json.hpp>  // 第三方单头（vendored，MIT）：骨架阶段仅验证接入与编译，配置解析由 config 切片实现

// 静态断言：vendored 版本须为 3.x（与 spec「nlohmann/json 单头」约定一致）
static_assert(NLOHMANN_JSON_VERSION_MAJOR >= 3, "vendored nlohmann/json 版本过低，需要 3.x");

namespace nexalink {

// 骨架阶段初始版本；后续切片完成核心功能后按里程碑递增
const char* const kEngineVersion = "0.1.0";

}  // namespace nexalink
