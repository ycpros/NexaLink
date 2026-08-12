# 11 — 控制消息与注册状态机

**What to build:** 让客户端身份模型可工作。交付：5 条控制消息的编解码（注册请求 0x0001 / 注册应答 0x0002 / 心跳 0x0003 / 心跳应答 0x0004 / 错误报告 0x0005，载荷结构按 spec）；注册状态机——未注册会话只允许控制消息、注册校验（客户端 ID 字符集与长度、分组名须存在于组列表）、同 ID 重复注册踢旧会话、注册应答携带 8 个错误码之一与服务器帧协议版本、帧版本不符的注册请求回错误码 1 而不硬断。本片完成后：注册全流程与全部拒绝路径由单元测试覆盖。

**Blocked by:** 10 — 帧协议与组帧器

**Status:** done

- [x] 5 条控制消息编解码正确（字段与 spec 控制消息表一致），单元测试通过
- [x] 注册状态机：未注册会话收到业务消息被拒（错误码 6 路径），单元测试通过
- [x] 注册校验：ID 字符集/长度非法回错误码 2；分组不存在回错误码 3；合法注册成功并锁定身份
- [x] 同 ID 重复注册：新注册成功、旧会话被标记踢出（单 ID 单会话）
- [x] 帧版本不符的注册请求：回错误码 1 + 服务器版本号，连接不中断
- [x] 客户端 ID 与分组名长度上限（32 字节）边界用例通过
- [x] 内置 ID→名称注册表（控制消息 5 条 + 业务示例 ID 区）可查询

## Comments

- 2026-08-12：已实施（/implement）。验收 7 项全部通过：ninja Debug/Release 双配置构建（/W4 本工程代码零警告）+ ctest 全绿（ScaffoldTest 3 + FrameProtocolTest 42 回归 + ControlMessagesTest 16 + MessageRegistryTest 10 + SessionRegistryTest 17，共 88 用例）。交付：`src/engine/protocol/ProtocolException.{h,cpp}`（ErrorCode 8 码枚举 + 协议异常，恒定错误码 5）、`MessageRegistry.{h,cpp}`（ID 三分区 + 内置 ID→名称 const 表：控制 5 条 + 业务示例 3 项）、`ControlMessages.{h,cpp}`（5 条控制消息载荷编解码）、`src/engine/session/SessionRegistry.{h,cpp}`（注册状态机 + 单 ID 单会话注册表，纯逻辑不依赖 ZLToolKit）；测试 3 个新类注册于 `tests/unit/TestMain.cpp` 聚合。已过 /code-review（标准轴 2 处轻微硬性项已修：类注释补线程安全语义、构造定义补注释；规格轴 1 个真实缺陷已修 + 补回归测试：同句柄换 ID 重注册曾残留孤儿条目）。
- **挂账（ticket 12 会话层接线）**：错误码 4（服务器已满）与 7（内部错误）的触发路径在 onAcceptConnection/异常边界；未注册拒绝的「丢弃 + 计数」动作（本片状态机只裁定错误码 6）；错误报告/注册应答的发送。
- **裁定记录**：①未知 ClientType 值解码后原样保留（容忍未知类型，与 Flags 忽略未知位同一向前兼容哲学）；②保留 ID 0x0000 帧 → 错误码 5（协议语义错误，spec 未明示）；③同句柄重复注册 = 覆盖更新分组/类型（不踢自己），换 ID 重注册 = 释放旧 ID 重新注册（注册后即锁定身份，一会话至多一个 ID）；④业务示例注册表仅入 spec 已定案 3 项，FormationState/WeaponEvent/ControlCommand 数值分配待 spec 填充（ticket 01 遗留，查询返回 nullopt 按十六进制展示）；⑤解码层不 enforce 32/64B 语义上限（长度/字符集归状态机错误码 2/3，描述上限归生成侧保证），职责边界在 ControlMessages.h 头注释固化。
