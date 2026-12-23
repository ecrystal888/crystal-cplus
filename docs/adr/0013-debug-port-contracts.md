# ADR-0013：独立 GDB/MI 调试端口契约

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0006（模块化单体）、ADR-0009/0011（GUI 应用端口与线程边界）、ADR-0010（GDB Unicode 暂存）

## 背景

G4B 包含断点、栈帧、变量、继续/单步、停止和进程清理。GDB/MI 文本协议、Unicode 路径暂存和 debugger 生命周期都不应扩散到 `ApplicationPort` 或 Qt 层。在实现 adapter 前需要先冻结 GUI 可消费的纯值调试契约。

## 决策

1. 新增无链接依赖的 `crystal_debug_contracts` 与 `include/crystal/ide/debug_contracts.hpp`，只依赖纯值头 `error.hpp` 和 `diagnostic.hpp`，不依赖 Qt、Win32、平台进程或 GDB 文本协议。
2. `DebugPort` 是 GUI 唯一调试边界，覆盖：启动会话、断点增删查、继续、step over/into/out、暂停、停止、栈帧、变量、表达式求值、会话快照和事件拉取。
3. 调试事件采用非阻塞轮询：`DebugEvent` 表示 started/stopped/output/exited/failed；`drain_events()` 供 UI 定时拉取，`dropped_events()` 暴露队列溢出。
4. 与 ADR-0011 相同的线程边界：事件轮询可运行在 UI 线程；`launch` 与控制命令可能阻塞 adapter/进程，必须由 GUI 工作线程调用，adapter 不得在等待 GDB 时持有事件队列锁。
5. 源码身份使用 `std::filesystem::path` 和行号值语义；GDB adapter 必须复用 ADR-0010 的 ASCII 可执行暂存、UTF-8 字符集和 IDE 自有 Unicode 源码读取策略。
6. 调试进程必须随 stop、超时或会话销毁清理整个进程树；未来 adapter 实现前补 Job Object/进程树回归。
7. 后续 `crystal_debug` adapter 只依赖 `crystal_debug_contracts` 与 platform/process 边界；GDB/MI 解析、命令序列化和 stdin/stdout 管道只在 adapter 内。

## 兼容性与边界

- 新增契约不改变 `ApplicationPort`、CLI 或 core 库；尚未实现任何 GDB/MI adapter。
- 变量和表达式结果以文本快照返回，不适合承载数组对象模型；复杂数据结构视图可在未来增量扩展。
- 断点、栈帧和停止原因必须保持中文路径与 SourceMap 一致。
- 输出事件只有文本块，不携带时间戳；队列满时丢弃最旧事件并计数。

## 复审条件

- 首个 GDB/MI adapter 实现前，补启动超时、进程树清理、中文断点/栈帧、pending 断点和并发 stop 的端到端测试。
- 若 GDB/MI 协议需要持久状态或跨会话对象模型，再新增 ADR。
