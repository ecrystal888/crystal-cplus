# Crystal C++ IDE R3 应用层验证

- Debug CTest：9/9 通过
- Release CTest：9/9 通过
- Release 两次清洁构建 SHA-256 仍为 `7139AD6874FD504866572ADC850AD39338E64BC7BEFB281B353FECC4B8F480D2`

## 新增应用层目标

- CMake 新增 `crystal_application`，只依赖 project/toolchain/compiler/platform，不允许链接 CLI、测试或 composition target。
- `crystal_workbench` interface 现在装配 application；未来 GUI 应直接依赖 application contracts，而非具体实现。

## TaskScheduler

- 返回稳定递增的 `TaskId` 和类型化 `TaskSubmission<T>`。
- 支持 BuildTask、CompileAndRunTask、ProjectBuildTask 调度。
- 提供取消、等待、任务状态快照和 `drain_events()` 可拉取事件队列。
- GUI 可在 UI 主线程定时拉取事件，避免管道线程直接操作控件。

## WorkbenchSession

- 统一持有工具链注册表路径、当前项目路径和 TaskScheduler。
- 提供工具链重载、项目打开、文件构建、编译运行和当前项目后台构建入口。
- 无项目时返回稳定 `ErrorCode::not_found`。
- 无效工具链/项目返回 `std::expected<T, Error>`。

## 错误与任务模型

- 新增稳定 ErrorCode：参数、未找到、冲突、路径逃逸、IO、启动失败、超时、取消、构建、项目、工具链和内部错误。
- 新应用 API 使用 `Result<T>`/`Status`（`std::expected`）；旧 bool/error_message API 保持兼容。
- `TaskStatus`、`TaskPhase`、`TaskKind`、`TaskEvent`、`TaskSnapshot` 为 GUI/CLI 共享合同。

## 验证

- session 测试覆盖错误 expected、工具链重载、无项目错误、项目打开、当前项目后台构建、任务 ID、状态快照和完成事件。
- 全部旧 process/toolchain/compiler/CLI/task/project/architecture 测试保持通过。
- CLI 尚未引用 application 目标中的新对象，因此 Release 二进制哈希保持上一轮值，证明重构未改变现有 CLI 行为。

## 当前边界

- CLI 命令仍直接调用部分具体服务，下一轮迁移到 WorkbenchSession。
- TaskScheduler 仍为每任务独立 AsyncOperation 线程加 monitor，尚未形成有界 worker pool；事件只有准备/编译/完成阶段。
- project.cpp 仍约 953 行，尚未拆 build/state/workspace guard。
- 旧结果 DTO 仍以字符串错误为主，新 API 已提供稳定 ErrorCode，后续逐步迁移。
