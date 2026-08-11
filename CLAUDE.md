## Agent skills

### Issue tracker

Issues are tracked as local markdown files under `.scratch/<feature>/`. See `docs/agents/issue-tracker.md`.

### Domain docs

Single-context: one `CONTEXT.md` + `docs/adr/` at the repo root. See `docs/agents/domain.md`.

## 注释规范

所有代码使用**中文注释**，风格遵循 [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html#Comments) 的注释规则，统一使用 `//`（唯一例外：文件顶部的 Doxygen 头注释 `/** */`，见下）。规范参考 FengSui 项目（docs/12_agent_instructions.md）适配而来。

- **文件头注释**：每个 `.h` / `.cpp` 文件顶部必须包含统一的 Doxygen 注释，至少含 `@file`（当前文件名）、`@brief`（一句话说明文件职责）、`@project NexaLink Server` 三个标签；职责不明显的核心模块可在 `@brief` 后补充 1–3 行职责边界说明。**不添加**作者、创建日期、版本号、修改历史等可由 Git 获取的信息
  ```cpp
  /**
   * @file FrameAssembler.h
   * @brief TCP 流组帧器：按定长 12B 帧头 + Len 字段重组半包/粘包为完整帧。
   *
   * @project NexaLink Server
   */
  ```

- **类注释**：每个类声明前用 `//` 描述职责和关键设计决策（含线程安全语义）
  ```cpp
  // ServerSession 是 TCP/UDP 会话子类，承载注册状态机与业务消息处理。
  // 发送必须限定在 poller 线程执行（ZLToolKit 默认 enable_mutex=false，跨线程 send 不安全）。
  // 线程安全：回调均在所属 poller 线程，外部命令经事件循环投递。
  class ServerSession : public toolkit::Session { ... };
  ```

- **函数注释**：公开函数声明前注释功能、参数含义、返回值、线程安全性；`.cpp` 中所有私有成员函数和文件级静态函数声明前须有 `//` 注释说明用途和关键前置条件
  ```cpp
  // 向目标会话投递一帧消息（路由层调用，poller 线程内执行）。
  // session: 目标会话，必须在线且已注册，否则返回 false 并计数。
  // frame: 完整帧（含头与 CRC32），调用后所有权转移。
  // 返回 true 表示已进入发送队列（不保证送达，发送失败走 onError）。
  bool deliver(const Session::Ptr& session, Buffer::Ptr frame);
  ```

- **复杂逻辑块注释**：超过 15 行的连续逻辑块须用 `//` 分段注释，说明每步做什么；若逻辑对应协议/设计文档，引用文档编号（如 `// 步骤 2: spec.md 帧格式`）
  ```cpp
  // 步骤 1：检查读缓冲中是否有完整帧（12B 定长头 + Len 字段 + CRC32）
  while (frameAssembler.extract(buffer, frame, error)) {
      // 步骤 2：校验帧头 Ver，不符则丢弃 + 计数（spec：业务帧版本容错）
      // 步骤 3：按 MsgId 分区分流——控制消息交会话层，业务消息进路由
  }
  // 步骤 4：extract 返回 false 且 error 为空 → 半包，等待下次 onRecv
  ```

- **错误处理注释**：每个非常规错误处理路径须用行内 `//` 说明触发条件与恢复策略
  ```cpp
  if (parseFailed) {
      // CRC 校验失败：无线/干扰环境偶发；按 spec 丢弃 + 计数，不逐帧断开。
      // 恢复策略：连续 N 次（默认 10，server.json 可配）失败才升级断开会话。
      m_stats->onParseFailure();
      return;
  }
  ```

- **Qt connect 注释**：每个 `connect()` 调用须用 `//` 注释说明信号传递方向和数据流意图
  ```cpp
  // EngineBridge → DashboardPage: 统计快照（1s 一次），更新统计卡与流量图
  connect(m_bridge, &EngineBridge::statsSnapshot,
          this, &DashboardPage::onStatsSnapshot);

  // EngineBridge → MessageTerminal: 消息行（限速后），追加到终端视图
  connect(m_bridge, &EngineBridge::messageLine,
          m_terminal, &MessageTerminal::appendLine);
  ```

- **变量注释**：成员变量、静态常量、关键局部变量须用 `//` 注释说明含义和约束（单位、范围、所有权）
  ```cpp
  // .h 成员变量示例
  class SessionRegistry {
  private:
      std::unordered_map<std::string, Session::Ptr> m_sessions;  // ClientId → 会话，单 ID 单会话（注册即踢旧）
      uint32_t m_parseFailCount = 0;   // 连续解析失败计数，成功一帧清零，达阈值断开会话
      static constexpr int kHeartbeatTimeoutMs = 10000;  // 心跳断线阈值（毫秒），server.json 可配，默认 10s
  };

  // .cpp 关键局部变量示例
  // ❌ 禁止：英文或无语境
  int size = 0;

  // ✅ 正确：中文说明含义
  int frameLen = 0;  // 帧载荷长度，取自帧头 Len 字段（大端 4B），上限受最大包长约束
  ```

- **行内注释**：非自明的代码行用行内 `//` 解释为什么这么做，而不是复述代码做了什么
  ```cpp
  // ❌ 禁止：复述代码
  int count = sessions.size();  // 获取会话数量

  // ✅ 正确：解释意图
  int count = sessions.size();  // 含心跳异常但未断开的会话；UDP 僵尸由 2s 管理扫描回收
  ```

- **TODO 注释**：使用 `// TODO(用户名): 描述` 格式，标注负责人和到期时间
  ```cpp
  // TODO(dev): 2026-Q4 接入按会话报文记录扩展位（spec：recordMessagePayload 预留）
  ```

- **协议一致性**：协议相关注释（帧字段布局、错误码、控制消息表、配置 schema、路由语义）必须与 `.scratch/nexalink-server/spec.md` 一致，不得漂移；术语必须使用根 `CONTEXT.md` 词汇（客户端/会话/帧/消息/控制消息/业务消息/注册/心跳/错误码/路由规则/引擎/管理控制台）。

- **注释禁止事项**：
  - 不得出现无注释的公开 API（类、函数、枚举）
  - 不得出现无注释的私有函数（`.cpp` 中所有函数均须有注释）
  - 不得出现无注释的成员变量和静态常量
  - 不得出现无注释的 `connect()` 调用
  - 不得使用英文注释（全文一致用中文；代码标识符保持英文）
  - 不得出现被注释掉的代码块（删除代码用 git 历史）
  - 不得提交超过 15 行无分段注释的连续逻辑块
