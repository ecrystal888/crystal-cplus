# Crystal C++ IDE R3 应用层验证

- Debug CTest：9/9 通过
- Release CTest：9/9 通过
- Release 两次清洁构建 SHA-256：`DDCFC41294A96B662DDBA4697672FE56FAAFDC63BCDAA1DB8DCB3AD22195BE93`

## 新增应用层目标

- CMake 新增 `crystal_application`，只依赖 project/toolchain/compiler/platform，不允许链接 CLI、测试或 composition target。
- `crystal_workbench` interface 现在装配 application；未来 GUI 应直接依赖 application contracts，而非具体实现。

## TaskScheduler

- 返回稳定递增的 `TaskId` 和类型化 `TaskSubmission<T>`。
- 支持 BuildTask、CompileAndRunTask、ProjectBuildTask 调度。
- 提供取消、等待、任务状态快照和 `drain_events()` 可拉取事件队列。
- 使用固定 worker pool，默认数量 min(4, hardware_concurrency)，可显式设置。
- 排队任务保持 pending，不调用 AsyncOperation.start，也不创建任务线程。
- worker 通过 execute_inline() 运行任务；调度任务等待使用 wait_scheduled()，不会抢跑自动启动。
- GUI 可在 UI 主线程定时拉取事件，避免管道线程直接操作控件。

## WorkbenchSession

- 统一持有工具链注册表路径、当前项目路径和 TaskScheduler。
- 提供工具链重载、项目打开、文件构建、编译运行和当前项目后台构建入口。
- 提供 `configure_file_build`，把工具链默认选择、Debug/Release profile 和编译器路径解析从 CLI 移入应用层。
- 无项目时返回稳定 `ErrorCode::not_found`。
- 无效工具链/项目返回 `std::expected<T, Error>`。

## 错误与任务模型

- 新增稳定 ErrorCode：参数、未找到、冲突、路径逃逸、IO、启动失败、超时、取消、构建、项目、工具链和内部错误。
- 新应用 API 使用 `Result<T>`/`Status`（`std::expected`）；旧 bool/error_message API 保持兼容。
- `TaskStatus`、`TaskPhase`、`TaskKind`、`TaskEvent`、`TaskSnapshot` 为 GUI/CLI 共享合同。

## 验证

- session 测试覆盖错误 expected、工具链重载、无项目错误、项目打开、当前项目后台构建、任务 ID、状态快照和完成事件。
- 全部旧 process/toolchain/compiler/CLI/task/project/architecture 测试保持通过。
- CLI 的 build、compile-run 和 project build 已迁移到 WorkbenchSession/TaskScheduler；这些命令现在通过任务 ID 等待并读取结果。
- bounded=1 测试证明第一任务 running、第二任务 pending；取消后两者进入 cancelled。
- fixed worker pool 下项目完成事件正确发布，覆盖 wait 抢跑启动竞争。
- session 测试观察到项目 preparing、compiling、linking、saving_state、target running 和 terminal completed 阶段事件。

## 当前边界

- toolchain registry 管理和单程序 run 仍直接调用具体服务，后续可继续收口到应用端口。
- 固定 worker pool 已替代每任务 worker+monitor 结构；scheduler 销毁时取消活动/等待任务并停止 worker。
- 项目事件已包含 target、unit、cached/compiled、link、state saved 和 target completed 信息；单文件构建阶段仍较粗。
- project.cpp 已拆为 `project_json` 121 行、`project_model` 233 行、`project_templates` 163 行、`project_state` 193 行、`project_build` 498 行；公共 project.hpp 保持兼容。
- `project_state` 收口头文件与源文件内容签名、时间戳扫描以及构建状态 JSON 的加载和原子保存；`project_build` 保留工作区保护、构建锁、编译/链接编排和任务包装。
- 旧结果 DTO 仍以字符串错误为主，新 API 已提供稳定 ErrorCode，后续逐步迁移。
- `project_build.cpp` 仍包含安全构建流程、工作区守卫和任务包装，下一轮可继续拆 workspace guard 与执行编排。
