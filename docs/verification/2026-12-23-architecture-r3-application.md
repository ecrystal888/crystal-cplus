# Crystal C++ IDE R3 应用层验证

- Debug CTest：9/9 通过
- Release CTest：9/9 通过
- Release 两次清洁构建 SHA-256：`9A604DB389F0AB0C4A94D81FFFB1EEEBE610936C0848E618E02933A3FA1ECFDA`

## 新增应用层目标

- CMake 新增 `crystal_application`，只依赖 project/toolchain/compiler/platform，不允许链接 CLI、测试或 composition target。
- `crystal_workbench` interface 现在装配 application；未来 GUI 应直接依赖 application contracts，而非具体实现。

## TaskScheduler

- 返回稳定递增的 `TaskId` 和类型化 `TaskSubmission<T>`。
- 支持 BuildTask、CompileAndRunTask、RunTask、ProjectBuildTask 调度。
- 提供取消、等待、任务状态快照和 `drain_events()` 可拉取事件队列。
- 使用固定 worker pool，默认数量 min(4, hardware_concurrency)，可显式设置。
- 排队任务保持 pending，不调用 AsyncOperation.start，也不创建任务线程。
- worker 通过 execute_inline() 运行任务；调度任务等待使用 wait_scheduled()，不会抢跑自动启动。
- GUI 可在 UI 主线程定时拉取事件，避免管道线程直接操作控件。

## WorkbenchSession

- 统一持有工具链注册表路径、当前项目路径和 TaskScheduler。
- 提供工具链目录查询、增加、更新、移除、启停、默认选择、重探测和 PATH 发现入口，并在每次修改后原子保存注册表。
- 工具链写操作同时使用会话互斥与跨进程文件锁；注册表临时文件名使用系统随机源，避免多进程碰撞和丢失更新。
- 项目 JSON 与构建状态的原子写入同样改用系统随机临时后缀，不再依赖进程内递增序号。
- 工具链注册表读取共享有界 JSON 支持，限制为 256 KiB 与 32 层嵌套；项目 JSON 复用同一深度/大小检查实现。
- 提供工具链路径探测、项目创建、读取、打开、清理和后台构建入口；项目构建通过 Session 透传超时、取消与事件配置。
- `current_project()` 持锁返回路径副本，避免与 `open_project()` 并发读写产生数据竞争。
- 提供工具链重载、项目打开、文件构建、编译运行、单程序运行和当前项目后台构建入口。
- 提供 `configure_file_build`，把工具链默认选择、Debug/Release profile 和编译器路径解析从 CLI 移入应用层。
- 无项目时返回稳定 `ErrorCode::not_found`。
- 无效工具链/项目返回 `std::expected<T, Error>`。

## 错误与任务模型

- 新增稳定 ErrorCode：参数、未找到、冲突、路径逃逸、IO、启动失败、超时、取消、构建、项目、工具链和内部错误。
- 新应用 API 使用 `Result<T>`/`Status`（`std::expected`）；旧 bool/error_message API 保持兼容。
- `ProjectCreationResult` 增加稳定 `ErrorCode`；项目创建、清理和构建锁内部统一返回 `Status`，区分参数错误、冲突、路径越界与 IO。
- `BuildResult`、`LinkResult`、`TargetBuildResult` 和 `ProjectBuildResult` 增加稳定 `ErrorCode`，保留原布尔值与错误文本；项目构建传播编译/链接的具体分类。
- `CompileAndRunResult` 增加稳定 `ErrorCode`；新增 `execution_failed` 区分程序启动、取消、超时与非零退出。
- `TaskStatus`、`TaskPhase`、`TaskKind`、`TaskEvent`、`TaskSnapshot` 为 GUI/CLI 共享合同。

## CompilerAdapter 边界

- `CompilerService::target_compile_arguments` 统一生成 profile、`-I` 与 `-D` 参数，项目层只传结构化路径和定义。
- `CompilerService::link` 统一处理 executable、GUI executable、shared library 和 static library 的链接/归档计划、工具选择、进程执行与 GCC 诊断解析。
- 适配器实现独立为 `compiler_adapter.cpp`（92 行），单文件编译实现 `compiler.cpp` 降至 425 行。
- 架构守卫禁止 project 目标源码出现 `ar.exe`、`-static`、`-shared`、`-mwindows`、`ProcessRunner` 或 `parse_gcc_diagnostics`。

## 验证

- session 测试覆盖错误 expected、工具链重载与完整注册表变更、无法删除 bundled 工具链、项目创建/读取/打开/清理、无项目错误、当前项目后台构建、任务 ID、状态快照和完成事件。
- session 测试通过独占锁持有者验证注册表写冲突返回 `ErrorCode::conflict`，并在持锁释放后继续正常持久化。
- toolchain 测试验证超大注册表和超深嵌套在 JSON 解析前被拒绝，损坏配置不会进入 schema 或探测流程。
- session 测试覆盖重复项目 `conflict`、非法项目名 `invalid_argument`、项目清理锁冲突和清理成功后的目录删除。
- task 测试覆盖 RunTask 成功输出、TaskScheduler 调度、任务类型快照以及运行中取消。
- compiler 测试覆盖目标编译参数计划，以及 executable、GUI、static library、shared library 四类产物的适配器链接。
- compiler/task 测试覆盖参数错误、启动失败、编译失败、超时、取消、链接失败和缺失归档器分类；取消/超时立即返回，不再被“未产出文件”覆盖。
- task 测试覆盖编译运行失败继承编译错误码，以及可执行文件非零退出返回 `execution_failed` 并保留退出码。
- project 测试覆盖构建锁 `conflict`、路径逃逸 `path_escape`、链接失败 `build_failed` 及目标级错误传播。
- 全部旧 process/toolchain/compiler/CLI/task/project/architecture 测试保持通过。
- CLI 的 build、compile-run 和 project build 已迁移到 WorkbenchSession/TaskScheduler；这些命令现在通过任务 ID 等待并读取结果。
- CLI 的 run 已通过 WorkbenchSession/RunTask 调度，工具链注册表管理已全部通过 WorkbenchSession；外部文本、输出顺序和退出码保持兼容。
- CLI 的 project new/list/clean/build 与 toolchain 路径探测已全部通过 WorkbenchSession；CLI 源码不再直接引用 registry、项目构建服务、模板生成器或进程执行器。
- bounded=1 测试证明第一任务 running、第二任务 pending；取消后两者进入 cancelled。
- fixed worker pool 下项目完成事件正确发布，覆盖 wait 抢跑启动竞争。
- session 测试观察到项目 preparing、compiling、linking、saving_state、target running 和 terminal completed 阶段事件。
- 句柄继承探针会确认复用句柄槽仍为非事件对象，Debug/Release 测试套件并发运行时不再产生假阳性。

## 当前边界

- `CompileAndRunResult` 已提供稳定 ErrorCode；`ProcessResult` 仍以 `termination_reason` 和原始输出为主，`ToolchainInfo` 保留缺失工具/探测错误列表，旧文本 API 继续兼容。
- 固定 worker pool 已替代每任务 worker+monitor 结构；scheduler 销毁时取消活动/等待任务并停止 worker。
- 项目事件已包含 target、unit、cached/compiled、link、state saved 和 target completed 信息；单文件构建阶段仍较粗。
- project.cpp 已拆为 `project_json` 64 行、`project_model` 233 行、`project_templates` 173 行、`project_state` 192 行、`project_workspace` 51 行、`project_build_task` 69 行、`project_build` 446 行；公共 project.hpp 保持兼容。
- `project_state` 收口头文件与源文件内容签名、时间戳扫描以及构建状态 JSON 的加载和原子保存；`project_workspace` 负责跨进程构建锁与安全清理解析；`project_build_task` 负责异步任务协议；`project_build` 保留安全目录、编译/链接编排和事件发布。
- 旧结果 DTO 仍以字符串错误为主，新 API 已提供稳定 ErrorCode，后续逐步迁移。
- `project_build.cpp` 已不再包含 GCC 工具/选项或直接进程调用，只保留目标循环、增量判定、状态更新、错误传播和事件编排；当前 446 行，后续可再提取目标结果汇总辅助。
- CLI 已拆为 dispatcher、command support、toolchain、build/run、project 五个实现文件；最大文件 `build_commands.cpp` 318 行，单一 `commands.cpp` 从 828 行降至 28 行。
- `crystal_application` 按用例拆为 `workbench_session.cpp` 56 行、`workbench_projects.cpp` 100 行和 `workbench_toolchains.cpp` 376 行。
