# ADR-0009：GUI 专用应用契约与端口注入

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0005（Qt 与许可证）、ADR-0006（模块化单体与 R3 应用层）
- 验证基线：`1e45c3b` 之后的 GUI contracts 变更

## 背景

现有 `WorkbenchSession` 是 CLI/GUI 共用的应用入口，但其公共头直接包含 `compiler.hpp`、`project.hpp`、`toolchain.hpp` 和 `task_scheduler.hpp`。未来 `crystal_gui` 若直接包含这些头，会把具体请求、任务类、注册表和工具链实现类型暴露给 Qt 层，违背 ADR-0005/0006 的依赖方向。

GUI 需要稳定的工具链、项目、后台任务、进度事件、取消和结果视图，同时不能直接持有 Win32、进程、JSON、GCC 参数或领域任务对象。

## 选项

1. 让 GUI 直接依赖 `WorkbenchSession`。实现最快，但领域类型继续泄漏，拒绝。
2. 为每个用例建立独立控制器端口。边界清楚，但当前最小桌面工作台会形成过多单方法接口，拒绝。
3. 建立单一、无领域依赖的 `ApplicationPort` 与值类型契约，由应用层适配器实现，并由 composition root 注入。采用。

## 决策

1. 新增 header-only 目标 `crystal_application_contracts`，不链接任何平台、编译器、工具链、项目或应用实现库。
2. `application_contracts.hpp` 只复用纯值头 `error.hpp`、`task.hpp` 和 `diagnostics.hpp`，定义 GUI 可见的工具链、项目、构建/运行命令、进程结果和任务结果值类型。
3. `ApplicationPort` 是 GUI 唯一应用边界，提供：
   - 工具链查询、探测、发现、增删改、启停、默认选择和重探测；
   - 项目创建、打开、当前项目和清理；
   - 文件构建、编译运行、单程序运行、当前项目构建的后台任务启动；
   - 非阻塞任务快照、事件拉取、取消、显式裁剪、丢弃事件计数和终态结果查询。
4. GUI 不调用阻塞 `wait()`。任务完成通过 `TaskEvent`/`TaskSnapshot` 轮询观察，终态后使用 `task_outcome()` 获取值语义结果；事件队列溢出由 `dropped_task_events()` 暴露。
5. `application_runtime.hpp` 只声明 `create_workbench_application()` 工厂；实现 `SessionApplicationPort` 位于应用层，适配并持有 `WorkbenchSession`，把具体任务提交映射为有界跟踪表，并随 `TaskScheduler` 自动/显式裁剪同步清理。
6. `crystal_application` 以 PUBLIC 暴露契约、以 PRIVATE 链接领域实现库；未来 GUI 组件只链接 `crystal_application_contracts`，composition root 创建并注入 `ApplicationPort`。
7. `tools/check-architecture.cmake` 强制：
   - 契约头不得包含 compiler/project/toolchain/task_scheduler/process/workbench_session、Qt 或 `<windows.h>`；
   - `crystal_application_contracts` 不得调用 `target_link_libraries`；
   - 非 GUI 源码不得包含 Qt；
   - 未来 `src/gui` 源码不得包含领域实现头和 `<windows.h>`。

## 兼容性与边界

- 现有 `WorkbenchSession`、CLI 和测试 API 保持不变；新增端口为增量能力。
- 契约使用 `std::filesystem::path`、标准容器、`ErrorCode`、`Task*` 和 `Diagnostic` 等纯 C++ 值类型，不依赖 Qt 或 Win32。
- 端口调用由调用方在 UI/控制线程串行化；任务进度由 UI 定时轮询。实现内部仍以互斥量保护状态。
- 任务结果受 `TaskScheduler` 终态历史上限约束；被裁剪的任务 `task_outcome()` 返回空。GUI 若需长期保留，应在结果仍可用时复制到自己的展示模型。
- v1 契约在任务终态返回完整标准流和诊断，不提供逐块实时输出流；实时阶段与进度继续由 `TaskEvent` 提供。实时流如成为 G4B 必需项，需新增兼容扩展或 ADR。
- GDB/MI 是独立 debug adapter，后续调试会话应建立独立 debug port，不通过 `ApplicationPort` 暴露 GDB 文本协议。

## 后果

- Qt 层不需要包含 `compiler.hpp`、`project.hpp`、`toolchain.hpp`、`task_scheduler.hpp` 或 `workbench_session.hpp`。
- 领域 DTO 与 GUI DTO 之间需要显式映射和值复制，但隔离了实现演进，错误与输出字段不会直接扩散到 UI。
- CLI 仍可使用完整领域请求 DTO；应用端口与 CLI 可并行演进。
- 未来破坏 `ApplicationPort` 或结果 DTO 语义的变更必须新增 ADR，并提供 GUI 迁移；纯增量字段需更新契约测试。

## 复审条件

- 首次引入 Qt 前按 ADR-0012 校验官方最新版、源码包来源、哈希与许可证义务。
- 首个 Qt 窗口接入后复核 UI 线程约束、事件轮询延迟与任务结果消费时机。
- GDB/MI 开工前为断点、栈帧、变量、继续/单步和安全停止定义独立端口与 SourceMap 回映合同。

## 后续演进

- ADR-0011 扩展了本 ADR 的 v1 契约：增加有界实时输出与增量输入，明确管理操作的 GUI 工作线程约束，并将纯 `Diagnostic` 值类型拆到 `diagnostic.hpp`。原有非阻塞任务轮询与值语义隔离方向保持不变。
