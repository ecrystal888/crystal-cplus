# Crystal C++ IDE R2/R3 架构演进验证

- Debug CTest：8/8 通过
- Release CTest：8/8 通过
- Release 两次清洁构建 SHA-256：`7139AD6874FD504866572ADC850AD39338E64BC7BEFB281B353FECC4B8F480D2`

## R2 展示层与实现拆分

- `src/cli/main.cpp` 缩为 23 行，只负责宽字符/字节参数入口和调用 `crystal_cli_run`。
- CLI 命令解析、组合与输出迁入 `src/cli/commands.cpp`。
- compiler 单文件构建实现降为 402 行。
- compiler 异步任务独立 173 行。
- project 模板 163 行独立；toolchain 探测 308 行、注册表 333 行独立。
- 业务/命令源码不包含 `<windows.h>`。

## R3 统一任务协议

- 新增 `crystal::ide::TaskStatus` 与 `TaskPhase`。
- `BuildTaskStatus` 成为 `TaskStatus` 兼容别名。
- 新增内部 `AsyncOperation<Result>`，统一线程、状态、等待、取消和结果存储。
- `BuildTask`、`CompileAndRunTask` 删除重复状态机并复用 `AsyncOperation`。
- 新增 `ProjectBuildTask`，项目构建可后台运行、等待和取消。
- `ProcessRequest`、`BuildRequest`、`RunRequest`、`ProjectBuildRequest` 支持 `std::stop_token`；旧 atomic cancellation 保留兼容。
- 任务取消、进程树终止、构建/运行取消和项目任务取消回归通过。

## 当前边界

- `commands.cpp` 仍按工具链/构建/项目分为一个命令文件，下一轮可按领域拆文件。
- `project.cpp` 仍同时承载模型、安全策略、增量状态和构建编排；下一轮拆 build/state/workspace guard。
- `TaskEvent/TaskPhase` 类型已建立，但尚未形成有界 `TaskScheduler`、任务 ID 订阅和 GUI 主线程事件派发。
- `WorkbenchSession` 与稳定 ErrorCode/`std::expected` 尚未实现；这是 GUI 前的下一应用层门禁。
