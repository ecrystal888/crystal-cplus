# ADR-0006：Crystal 模块化单体与依赖规则

- 状态：Accepted
- 日期：2026-12-23
- 审查基线：初始架构基线 Crystal C++ IDE 0.3.1 / `31e31c2`；当前验证基线为 `cd6c375` 后的专家验收收口提交

## 决策

Crystal 采用 Windows 优先的模块化单体与轻量 Ports & Adapters，不拆微服务，不引入全局事件总线、反射式依赖注入、动态插件 ABI 或立即切换 C++ Modules。

当前物理目标：

```text
crystal_workbench (INTERFACE composition facade)
└── crystal_application
    ├── crystal_project
    │   ├── crystal_compiler
    │   │   └── crystal_platform
    │   ├── crystal_toolchain
    │   │   └── crystal_platform
    │   └── crystal_platform
    ├── crystal_toolchain
    ├── crystal_compiler
    └── crystal_platform
```

依赖只能向下：

- `crystal_platform` 不得依赖 compiler、toolchain、project、CLI 或测试。
- `crystal_compiler` 不得依赖 toolchain 或 project。
- `crystal_toolchain` 不得依赖 compiler 或 project。
- `crystal_project` 不得依赖 composition facade、CLI 或测试。
- `crystal_application` 只能依赖 project/toolchain/compiler/platform，不得依赖 composition facade、CLI 或测试。
- CLI、未来 GUI 和测试通过明确的 composition target 装配具体实现。

`tools/check-architecture.cmake` 通过 CTest `architecture` 执行源文件 include 和目标链接方向检查。`workbench_core` 单体目标不得恢复。

## 本轮已落地

- 单一 `workbench_core` 拆成 `crystal_platform`、`crystal_compiler`、`crystal_toolchain`、`crystal_project` 和 `crystal_workbench` interface。
- `compiler.cpp` 拆出 `compiler_tasks.cpp`。
- `toolchain.cpp` 拆出 `toolchain_registry.cpp`。
- `project.cpp` 拆出 `project_templates.cpp`。
- UTF-8/宽字符路径转换从 compiler/project/toolchain 重复实现提取为 platform 的 `path_codec`。
- `nlohmann/json` 只作为 toolchain/project 目标的私有构建依赖。
- `bcrypt` 只由 compiler adapter 私有链接；`kernel32` 和线程由 platform 暴露。
- R1：文件身份、原子替换、安全目录、重解析点、树扫描、随机临时目录、跨进程锁和路径编码已收口到 `crystal_platform`；业务源码不再包含 `<windows.h>`。
- R2：CLI main 缩为入口，命令按 toolchain、build/run、project 和公共支持拆分；compiler、toolchain、project 的主要职责继续拆分。
- R3 基础：统一 `TaskStatus/TaskPhase`、`AsyncOperation<Result>`、`std::stop_token` 和 `ProjectBuildTask`；Build/CompileRun/ProjectBuild 不再各自实现线程状态机。
- R3 应用层：新增 `crystal_application`、`TaskScheduler`、`WorkbenchSession`、TaskId/Event/Snapshot 和 `std::expected<T, Error>`；GUI/CLI 共享入口已建立。
- CLI 的 build、compile-run、project build 已通过 WorkbenchSession 调度；工具链 profile 解析已从展示层移入 Session。
- TaskScheduler 已使用有界并发队列，默认上限 min(4, hardware_concurrency)，可显式配置。
- TaskScheduler 已升级为固定 worker pool；wait_scheduled 与直接 start/wait 分离，排队任务不会抢跑创建线程。
- TaskScheduler 终态历史默认保留最近 256 个 TaskSnapshot/进度记录，未拉取事件队列默认上限 4096，两者最小为 1；任务完成时按 TaskId 自动裁剪最旧终态任务并清理进度，支持显式 `prune_finished()`。事件队列满时以摊还 O(1) 丢弃最旧项并由 `dropped_events()` 累计计数；`wait()` 等待任务终态、完成事件发布和自动裁剪完成。
- TaskScheduler 待执行队列默认上限 1024 且最小为 1，过载任务被拒绝并发布 cancelled 完成事件；析构从所有者线程取消任务并 join worker，回调不持有调度器强引用。
- ProjectBuildService 通过 TaskPhase 事件报告准备、目标、单元编译/缓存、链接、状态保存和目标完成；Scheduler 自动注入 TaskId。
- `project.cpp` 已拆为 JSON storage、ProjectModel、ProjectTemplates 和 ProjectBuild 四个实现文件，公共 API 不变。
- `project_state` 收口 schema v2 状态与原子保存；`project_dependencies` 负责项目路径集合、唯一文件签名、构建内缓存与稳定性复核；`project_build_plan` 负责输出名、profile、目标签名和 include 参数计划。
- `project_workspace` 收口跨进程构建锁与安全清理，`project_build_task` 收口异步任务协议；`project_build` 保留目标循环、增量判定、状态提交和事件编排。
- CompilerAdapter 边界已建立：项目层通过 `target_compile_arguments` 和 `CompilerService::link` 请求编译/链接计划；`ar.exe`、静态/共享/GUI 链接参数、进程执行和 GCC 诊断解析都留在 `crystal_compiler`。
- CompilerAdapter 实现拆为 `compiler_adapter.cpp` 与 `compiler_dependencies.cpp`；GCC 参数、链接/归档和 `-MMD` depfile 语法由 `crystal_compiler` 持有，项目层只消费结构化依赖路径。
- 增量构建采用依赖内容哈希与项目路径集合组合：共享头文件状态唯一存储，新增/遮蔽候选保守失效；源代码与依赖在编译前后复核，变化返回 `conflict`。
- `project_compile` 提供单元级有界并行执行，保持项目 schema、任务取消链和回调串行合同；链接与状态提交仍在所有单元完成后执行。
- `project_progress` 统一计算项目单元进度与耗时，`TaskEvent` 为 GUI/CLI 暴露完成、总数、重建、缓存与耗时字段。
- 外部 include 信任归属于工具链注册表；项目只能消费受信任根，未登记外部依赖继续触发 containment 拒绝。
- 进程执行结果提供稳定 `ErrorCode`，工具链探测以可选错误码表示不可用/参数/IO 分类，同时保留原有 `termination_reason`、缺失工具和文本字段。
- `ToolchainRegistry` 核心操作直接返回 Status，Session 与项目构建不再解析文本；旧 bool/string 重载只读取 Status 错误消息作为兼容外观。
- 构建期目录监视以 `crystal_platform::DirectoryChangeWatcher` 暴露，Win32 重叠 I/O、通知解析和内部目录过滤留在平台层；上层仅消费 changed/failed 状态并保留扫描回退。
- `project_path_index` 持久化目录级时间戳/成员索引，以增量扫描生成路径集合哈希；索引属于构建缓存，损坏或版本不符时安全回退全量扫描。
- `WorkbenchSession` 已统一工具链与项目用例；展示层通过 Session 创建/读取/清理/构建项目并探测工具链，架构守卫禁止直接调用领域服务或进程执行器。
- 工具链注册表写操作增加跨进程文件锁和随机临时文件名；Session 的当前项目查询改为持锁返回值副本，公共应用接口不暴露内部可变状态引用。
- 项目创建 DTO 增加稳定 `ErrorCode`，构建锁与安全清理改为 `Status`；项目创建、清理的冲突、参数、路径越界和 IO 错误不再被应用层压成单一 `project_invalid`。
- 编译、链接、目标构建与项目构建 DTO 增加稳定 `ErrorCode` 并逐层传播取消、超时、启动失败、构建失败、冲突与路径分类；原 bool/error_message/工具输出保持兼容。
- `CompileAndRunResult` 增加稳定分类，`execution_failed` 表示程序已启动但非零退出；项目 JSON 原子写入使用系统随机临时后缀。
- 项目与工具链 JSON 读取共用内部有界解析支持；工具链注册表限制 256 KiB/32 层，项目保持现有 1 MiB/64 层，避免持久化入口绕过资源限制。
- `RunTask` 加入统一任务协议；单程序运行和工具链注册表增删改、启停、默认选择、重探测、发现均通过 `WorkbenchSession`，展示层不再直接持有注册表或进程执行器。
- 新增无链接依赖的 `crystal_application_contracts` 与 `ApplicationPort`；`crystal_application` 以 PRIVATE 链接领域实现，GUI 经 composition root 注入端口，细则见 ADR-0009。

## 后续阶段

- R1 平台收口已完成；Win32 与平台实现继续只进入 `crystal_platform`。
- **R2 文件拆分**：workspace guard、path index、dependency、compile/progress 已拆出；后续继续降低 `process.cpp`、`project_build.cpp` 和 registry canonical Status 实现规模。
- **R3 应用层**：固定池、Run/ProjectBuild、富进度、稳定 Error/Status、有界任务历史/事件队列和 GUI 专用 contracts 已落地；GDB SourceMap 验收已完成，G4B 首次引入 Qt 前剩余版本/包来源复核。
- **R4 表现层**：Qt GUI 只依赖 application contracts（ADR-0009）；GDB/MI 作为独立 debug adapter 复用进程端口。许可证与 Qt 集成约束见 ADR-0005。

## 禁止事项

- 不让 GUI 直接链接并调用 compiler/project JSON/Win32 实现。
- 不把 GCC 参数、`.exe/.dll/.a` 规则重新放回项目层；架构守卫要求编译/链接计划继续由 `crystal_compiler` 提供。
- 不为每个 helper 建接口；只在进程、文件系统/路径策略、仓库、编译器适配器、产物发布和源码映射等系统边界建立端口。
- 不在同一次变更中同时改变 schema、CLI 文本或编译行为。
