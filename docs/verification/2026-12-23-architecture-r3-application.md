# Crystal C++ IDE R3 应用层验证

- Debug CTest：9/9 通过
- Release CTest：9/9 通过
- Release 两次清洁构建 SHA-256：`C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`

## 新增应用层目标

- CMake 新增 `crystal_application`，只依赖 project/toolchain/compiler/platform，不允许链接 CLI、测试或 composition target。
- `crystal_workbench` interface 现在装配 application；未来 GUI 应直接依赖 application contracts，而非具体实现。

## TaskScheduler

- 返回稳定递增的 `TaskId` 和类型化 `TaskSubmission<T>`。
- 支持 BuildTask、CompileAndRunTask、RunTask、ProjectBuildTask 调度。
- 提供取消、等待、任务状态快照和 `drain_events()` 可拉取事件队列。
- `TaskEvent` 携带完成/总单元数、重建/缓存单元数和耗时；项目进度通过 `ProjectBuildProgress` 实时进入调度事件队列。
- 每个项目任务保留最近富进度；终态 `TaskEvent` 和 `TaskSnapshot` 继续携带完成、总数、重建、缓存与耗时，GUI 轮询不依赖额外状态缓存。
- 使用固定 worker pool，默认数量 min(4, hardware_concurrency)，可显式设置。
- 排队任务保持 pending，不调用 AsyncOperation.start，也不创建任务线程。
- worker 通过 execute_inline() 运行任务；提交方直接调用 wait_scheduled() 不会抢跑自动启动，`TaskScheduler::wait()` 使用完成发布屏障。
- 终态任务历史默认上限 256，未拉取事件队列默认上限 4096，构造参数小于 1 时钳制为 1。
- 待执行队列默认上限 1024，构造参数最小为 1；队列满时拒绝新任务、将其置为 cancelled 并发布 `pending task queue limit exceeded` 完成事件。
- 仅完成事件已发布的终态任务参与按 TaskId 自动裁剪；`prune_finished(keep_recent)` 支持显式裁剪，运行中或尚未发布完成事件的任务不会被删除。
- 事件队列使用 deque，满队列时以摊还 O(1) 丢弃最旧事件并累计到 `dropped_events()`；`drain_events()` 按原顺序取走当前保留事件。
- `wait()` 在任务终态后继续等待完成事件发布和自动裁剪完成，调用方返回时快照与事件已处于一致状态。
- 排队任务被取消时立即发布 cancelled 完成事件并唤醒 `wait()`；worker 之后取出该任务时不再发布 running 事件。
- `TaskScheduler` 析构由所有者线程先取消活动/排队任务、清空待执行队列并 join worker；worker/ProjectBuild 回调不再强持有调度器状态，避免自 join 和引用环。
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
- `ProcessResult` 增加稳定 `error_code`，区分参数、未找到、IO、启动失败、超时、取消和非零退出；`ToolchainInfo::error_code` 为可选稳定分类并写入 JSON。
- `ToolchainRegistry` 为 load/save/增删改/启停/默认选择/重探测提供无出参 `Status` 重载；旧 bool/string 重载继续保留并委托新合同语义。
- `ToolchainRegistry` 核心操作现直接返回原生 `Status`，错误码不再由英文消息反推；旧 bool/string 方法只读取 `Status::error()` 并作为兼容外观。
- `TaskStatus`、`TaskPhase`、`TaskKind`、`TaskEvent`、`TaskSnapshot` 为 GUI/CLI 共享合同。

## CompilerAdapter 边界

- `CompilerService::target_compile_arguments` 统一生成 profile、`-I` 与 `-D` 参数，项目层只传结构化路径和定义。
- `CompilerService::link` 统一处理 executable、GUI executable、shared library 和 static library 的链接/归档计划、工具选择、进程执行与 GCC 诊断解析。
- 适配器参数/链接实现位于 `compiler_adapter.cpp`（92 行），GCC depfile 解析位于 `compiler_dependencies.cpp`（164 行），单文件编译 `compiler.cpp` 为 465 行。
- 架构守卫禁止 project 目标源码出现 `ar.exe`、`-static`、`-shared`、`-mwindows`、`-MMD/-MF`、`ProcessRunner`、`parse_gcc_diagnostics` 或 `parse_gcc_dependency_file`。

## 依赖感知增量构建

- 单文件编译可选开启 CompilerAdapter 的 `-MMD -MF` 依赖捕获；捕获参数位于用户/profile 参数之后，解析大小限制 2 MiB、token 限制 131072，并拒绝 NUL、非法控制字节和无效 UTF-8。
- 构建状态 `schemaVersion: 2` 用 `dependencyFiles` 唯一保存共享头文件签名，每个单元只保存排序去重的路径引用；旧状态迁移时安全重建一次，写入和读取均限制 16 MiB。
- 项目根递归路径集合签名覆盖 `__has_include`、相对 `../` include 与本地同名头文件遮蔽；新增文件触发保守重建，已引用头文件内容变化按文件哈希精确失效。
- 构建内文件缓存避免共享头文件重复哈希；编译完成、链接前和状态提交前复核源文件、依赖内容与路径集合，变化返回 `conflict` 且不提交成功状态。
- Windows 构建期使用递归 `DirectoryChangeWatcher`：一次初始路径集合扫描后由 scoped watcher 监视项目路径变化，忽略 `.crystal-build`/`.git`；监视失败或平台不支持时自动回退全树复核。
- 初始路径集合扫描通过 `.crystal-build/path-index.json` 按目录缓存时间戳与直接成员；后续只重扫时间戳变化的目录，并重建确定性路径哈希。索引损坏、超限或 schema 不符时自动回退全量扫描。
- 编译失败单元不写入成功状态；项目外非系统头文件返回 `path_escape`，系统头文件由工具链路径/版本/profile 签名约束。
- 工具链注册表支持 `trustedIncludeDirectories`/CLI `--trusted-include DIR`；受信任 SDK 头文件由 CompilerAdapter 自动加入 `-I`，按绝对路径唯一签名跟踪内容变化，未登记外部头仍返回 `path_escape`。
- `project_compile` 提供有界并行单元编译，单任务默认 min(4, hardware_concurrency)、硬上限 16；进程级信号量把跨任务并发编译限制为 min(hardware_concurrency, 16)。共享取消链，输出回调统一串行化，结果按源文件顺序合并且链接在所有单元完成后进行。
- `project_progress` 统一维护项目总单元、递增完成/重建/缓存计数与耗时；并行单元完成时立即发布，旧 `on_event` 继续兼容，调度器只产生一份富事件。
- `ProjectBuildRequest::max_parallel_compiles` 与 CLI `--jobs N` 支持显式并行度；`WorkbenchSession::build_current_project` 同步透传。

## 验证

- session 测试覆盖错误 expected、工具链重载与完整注册表变更、无法删除 bundled 工具链、项目创建/读取/打开/清理、无项目错误、当前项目后台构建、任务 ID、状态快照和完成事件。
- session 测试通过独占锁持有者验证注册表写冲突返回 `ErrorCode::conflict`，并在持锁释放后继续正常持久化。
- toolchain 测试验证超大注册表和超深嵌套在 JSON 解析前被拒绝，损坏配置不会进入 schema 或探测流程。
- session 测试覆盖重复项目 `conflict`、非法项目名 `invalid_argument`、项目清理锁冲突和清理成功后的目录删除。
- task 测试覆盖 RunTask 成功输出、TaskScheduler 调度、任务类型快照以及运行中取消。
- compiler 测试覆盖目标编译参数计划，以及 executable、GUI、static library、shared library 四类产物的适配器链接。
- compiler/task 测试覆盖参数错误、启动失败、编译失败、超时、取消、链接失败和缺失归档器分类；取消/超时立即返回，不再被“未产出文件”覆盖。
- task 测试覆盖编译运行失败继承编译错误码，以及可执行文件非零退出返回 `execution_failed` 并保留退出码。
- process/toolchain 测试覆盖缺失可执行文件/工作目录、相对路径、超时、取消、缺失工具、空根目录和 JSON `errorCode` 输出。
- toolchain/Session/项目构建已通过 Status 重载处理注册表失败码，并验证 `not_found`、`conflict` 等分类。
- project 测试覆盖构建锁 `conflict`、路径逃逸 `path_escape`、链接失败 `build_failed` 及目标级错误传播。
- project 测试覆盖 `__has_include` 后新增头文件、同名头文件遮蔽、选择性重建、传递头文件、内容相同大小/时间戳变化、缺失依赖恢复、旧状态迁移、共享依赖去重和项目外依赖拒绝。
- project 测试以 `--jobs=2` 并行编译两个产生警告的单元，验证用户输出回调不并发重入且诊断/结果顺序稳定。
- project/session 测试验证实时进度最终报告 `completed_units == total_units`、`rebuilt_units` 计数，以及进度与输出回调不重入。
- session 测试验证终态事件与任务快照保留相同的最终单元进度字段。
- compiler 测试覆盖中文与空格头文件名、depfile 续行/转义、缺失规则/源、NUL、非法 UTF-8、2 MiB 上限、token 上限以及 `-MF/-MD` 参数覆盖防护。
- toolchain/session/CLI/project 测试覆盖受信任目录持久化、规范化、未受信外部头拒绝、受信 SDK 构建及 SDK 头文件内容变化触发重编。
- 全部旧 process/toolchain/compiler/CLI/task/project/architecture 测试保持通过。
- CLI 的 build、compile-run 和 project build 已迁移到 WorkbenchSession/TaskScheduler；这些命令现在通过任务 ID 等待并读取结果。
- CLI 的 run 已通过 WorkbenchSession/RunTask 调度，工具链注册表管理已全部通过 WorkbenchSession；外部文本、输出顺序和退出码保持兼容。
- CLI 的 project new/list/clean/build 与 toolchain 路径探测已全部通过 WorkbenchSession；CLI 源码不再直接引用 registry、项目构建服务、模板生成器或进程执行器。
- bounded=1 测试证明第一任务 running、第二任务 pending；取消后两者进入 cancelled。
- session 测试验证 pending 取消立即完成且不产生 running 事件，以及调度器在运行中/排队中任务存在时析构会取消并同步回收 worker。
- session 测试验证待执行队列上限、过载拒绝事件、pending 数量/上限查询和 0 值钳制。
- session 测试验证终态历史上限、事件队列上限、最旧事件丢弃精确计数、非终态保留、显式 prune_finished、0 上限钳制，以及 wait 返回前的完成发布屏障。
- fixed worker pool 下项目完成事件正确发布，覆盖 wait 抢跑启动竞争。
- session 测试观察到项目 preparing、compiling、linking、saving_state、target running 和 terminal completed 阶段事件。
- 句柄继承探针会确认复用句柄槽仍为非事件对象，Debug/Release 测试套件并发运行时不再产生假阳性。
- process 测试验证目录 watcher 可检测外部文件新增、忽略 `.crystal-build` 内部对象变化并及时停止。
- project 测试覆盖路径索引创建、索引损坏后全量回退与重写，以及新增/删除/内容变化场景下增量正确性。
- toolchain 测试验证直接加载手写注册表时会拒绝相对受信任 include 路径，同时正常拒绝相对路径 add/update。

## 当前边界

- `CompileAndRunResult`、`ProcessResult`、`ToolchainInfo` 和 `ToolchainRegistry` 均已提供稳定错误分类，同时保留 `termination_reason`、缺失工具、错误文本和旧 bool/string 外观。
- 固定 worker pool 已替代每任务 worker+monitor 结构；scheduler 销毁时取消活动/等待任务并停止 worker。
- 项目事件已包含 target、unit、cached/compiled、link、state saved 和 target completed 信息；单文件构建阶段仍较粗。
- project.cpp 已拆为 `project_json` 70 行、`project_model` 234 行、`project_templates` 173 行、`project_state` 190 行、`project_workspace` 51 行、`project_build_plan` 140 行、`project_path_index` 357 行、`project_dependencies` 243 行、`project_compile` 182 行、`project_progress` 66 行、`project_build_task` 69 行、`project_build` 529 行；公共 project.hpp 保持兼容。
- `project_state` 负责 schema v2 状态和原子保存；`project_dependencies` 负责路径集合、唯一文件签名、缓存与稳定性校验；`project_compile` 负责有界并行单元执行；`project_progress` 负责富进度计数与串行回调；`project_build` 保留目标循环、链接和状态编排。
- `ProcessResult`、`ToolchainInfo` 和 `ToolchainRegistry` 核心均已提供原生稳定错误分类；旧文本/bool 外观仅用于兼容。
- `project_build.cpp` 已不再包含 GCC 工具/选项、depfile 解析或直接进程调用，只保留目标规划、并行调度、监视/复核、状态提交和事件编排；当前 529 行。
- CLI 已拆为 dispatcher、command support、toolchain、build/run、project 五个实现文件；最大文件 `build_commands.cpp` 318 行，单一 `commands.cpp` 从 828 行降至 28 行。
- `crystal_application` 按用例拆为 `workbench_session.cpp` 56 行、`workbench_projects.cpp` 100 行和 `workbench_toolchains.cpp` 410 行。
- `crystal_platform` 的 `directory_watcher.cpp` 374 行实现 armed 握手、同步 changed 屏障、溢出失败和 Win32 重叠 I/O。
