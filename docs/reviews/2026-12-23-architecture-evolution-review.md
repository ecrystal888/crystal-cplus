# Crystal C++ IDE 架构专家评审与演进记录

- 评审基线：0.3.1 / Git `31e31c2`
- 团队方向：系统架构、C++/Win32 平台、质量与研发治理

## 1. 结论

当前架构是合理的 Windows 优先模块化单体起点，不需要推倒重写。最合理演进是 **模块化单体 + Ports & Adapters**：先把边界变成可编译、可检查的静态库依赖，再收口平台、应用任务和表现层。

不采用微服务、复杂事件总线、通用 DI 框架、动态插件 ABI 或当前立即切换 C++ Modules。

## 2. 评审前问题

- 单一 `workbench_core` 掩盖真实依赖，CMake 无法阻止反向引用。
- `project.cpp`、`compiler.cpp`、`toolchain.cpp`、CLI 单文件职责混合。
- UTF-8/宽字符转换、原子替换和 Win32 能力在多个文件重复。
- 项目层直接硬编码 GCC 工具、选项和平台扩展名。
- `BuildTask` 与 `CompileAndRunTask` 重复状态机；项目构建尚无异步任务/阶段事件。
- 错误以文本为主，GUI 难以稳定分类；公共头暴露进程、线程和实现状态。
- 测试统一链接单体，无法验证领域与平台边界。

## 3. 本轮已完成的 R0/R2 部分

- 建立 `crystal_platform → crystal_compiler/crystal_toolchain → crystal_project → composition` 单向目标图。
- CLI/测试改为通过 `crystal_workbench` interface 装配，不再使用 `workbench_core`。
- compiler 异步任务拆至 `compiler_tasks.cpp`。
- toolchain 注册表拆至 `toolchain_registry.cpp`。
- project 模板拆至 `project_templates.cpp`。
- 重复路径编码提取至 platform 的 `path_codec.cpp`。
- `nlohmann/json` 收窄为 toolchain/project 私有依赖。
- 新增架构守卫 CTest，检查目标存在、include 方向和链接依赖方向。

## 4. 当前目标图

```mermaid
flowchart TB
    CLI[crystal-cpp-ide]
    TEST[workbench-tests]
    IF[crystal_workbench INTERFACE]
    APP[crystal_application]
    PROJECT[crystal_project]
    COMPILER[crystal_compiler]
    TOOLCHAIN[crystal_toolchain]
    PLATFORM[crystal_platform]

    CLI --> IF
    TEST --> IF
    IF --> APP
    APP --> PROJECT
    APP --> COMPILER
    APP --> TOOLCHAIN
    APP --> PLATFORM
    PROJECT --> COMPILER
    PROJECT --> TOOLCHAIN
    PROJECT --> PLATFORM
    COMPILER --> PLATFORM
    TOOLCHAIN --> PLATFORM
```

## 5. 后续演进

### R1 平台适配层

- 将进程 Win32 实现、文件身份、安全临时目录、原子替换、重解析点、项目锁集中到 platform/Win32 adapter。
- 业务源码去除 `<windows.h>` 和直接 `CreateFile/CreateProcess/MoveFileEx`。
- 提供可 fake 的 Process、Filesystem/PathPolicy、Clock 和 Repository 端口。

### R2 文件与适配器

- 拆 `project_build_service`、`build_state`、`project_workspace_guard`、`project_model`。
- 拆 CLI toolchain/build/project command。
- 引入 `CompilerAdapter`：项目层请求 CompilePlan/LinkPlan/ArchivePlan，GCC 细节只存在于 adapter。

### R3 应用层与任务协议

- `WorkbenchSession` 成为 CLI/GUI 共同入口，保存当前项目、工具链和任务快照。
- `TaskScheduler` 驱动 `TaskHandle<T>`、`TaskEvent`、phase、进度、取消和错误。
- 通用 `AsyncOperation<T>` 消除 BuildTask/CompileAndRunTask 重复；新增 ProjectBuildTask。
- 通用任务协议继续覆盖 RunTask；单程序运行、工具链注册表管理和项目构建由同一 Session/Scheduler 调度。
- 新 API 使用稳定 ErrorCode/`std::expected<T, Error>`。

### R4 GUI/Debug

- GUI 只链接 application 与端口，经 composition root 注入基础设施。
- GDB/MI 为独立 debug adapter，复用进程端口。
- Qt 不进入 compiler/project/toolchain/platform。

## 6. 架构验收

- 当前全部行为测试与 architecture guard 通过。
- 后续每个阶段保持 CMake 无环依赖和公共行为兼容。
- 目标：业务源码不直接包含 `<windows.h>`，JSON 仅在持久化适配器，GCC 选项仅在 GCC adapter，Qt 仅在 GUI。

## 7. 本轮验证结果

- Debug CTest：8/8 通过（含 architecture guard）。
- Release CTest：8/8 通过。
- Release 两次清洁构建 SHA-256 均为 `1D4DAB403F1F68FF182996C51F275C199464896034CAF6D8A85A92452CCB61B0`。
- `compiler.cpp` 由 839 行拆为 544 行实现与 279 行异步任务。
- `toolchain.cpp` 拆为 312 行探测/输出与 363 行注册表。
- `project.cpp` 由 1260 行降至约 1074 行，模板生成独立为 163 行。
- 路径编码集中为 platform 的 66 行适配器。
- 单一 `workbench_core` 已移除，架构守卫阻止恢复。

本轮完成 R0 与部分 R2；project build/state/CLI 继续拆分和 R3 应用层统一任务仍是下一阶段。

R1 后续补充：Win32 文件身份、原子替换、安全目录、重解析点、树扫描、随机临时目录、跨进程锁和宽字符转换均已迁入 `crystal_platform`；compiler/project/toolchain/CLI 不再包含 `<windows.h>`，architecture guard 已扩展为禁止平台泄漏。R0、R1 均通过 Debug/Release 8/8。

R2/R3 补充：CLI 组合根缩为 23 行，命令迁入 `commands.cpp`；BuildTask/CompileAndRunTask 共用 `AsyncOperation<Result>`，新增 ProjectBuildTask，取消链支持 `std::stop_token` 并保留 atomic 兼容。Debug/Release 8/8，Release 哈希再次复现。TaskScheduler、WorkbenchSession、稳定 ErrorCode 和 `std::expected` 是下一轮应用层工作。

R3 应用层已完成基础：`crystal_application` 提供 TaskScheduler、WorkbenchSession、任务 ID/事件/快照和 ErrorCode/std::expected。Debug/Release 9/9。下一轮将 CLI 迁移到 Session，并把每任务线程收敛为有界执行器及细化构建阶段事件。

R3 迁移补充：CLI build、compile-run、project build 已迁移到 Session/Scheduler；toolchain profile 选择在 Session 内完成。Debug/Release 9/9，Release 新哈希可复现。剩余重点为有界执行器、project.cpp 继续拆分、toolchain/run 命令收口及更细阶段事件。

R3 执行器补充：TaskScheduler 已改为有界并发队列，默认 min(4, hardware_concurrency)，排队任务保持 pending；CLI 三项核心命令已通过 Session 调度。Debug/Release 9/9，Release 哈希 `80F9E837C0D1E00C2785BBDDA0FCD535E2F0EA91F0CB8D25AE7B8BB71BF84372` 可复现。

R3 固定池补充：TaskScheduler 已改为固定 worker pool，AsyncOperation 支持 execute_inline/wait_scheduled，排队任务不会抢跑；CLI build/compile-run/project build 均经 Session/Scheduler。Debug/Release 9/9，Release 哈希 `39BB68A0F81D44023400D8FB93BCAF19CDA755592DFCA5F6F54BEF77FAA46170` 可复现。

R3 事件补充：项目构建已发出准备、目标、单元编译/缓存、链接、状态保存和目标完成事件，Scheduler 注入 TaskId 并通过 drain_events 提供。固定 worker pool 与事件回归通过，Release 新哈希 `A7035E991E830105AAF61067AA59045E248AEDFEDB8C7EE0D6597849B34EF0D2` 可复现。

R2 项目拆补充：project.cpp 已拆为 project_json、project_model、project_templates、project_build，最大文件从 1004 行降至 676 行。固定 worker pool、细粒度事件和 CLI Session 调度保持通过；Release 哈希 `641DCA094DB0D53C063A14879F3A471280E2360C2C5E1AF72C96C1C686653197` 可复现。

R3 状态拆补充：构建状态签名与持久化已从 project_build 抽至 project_state，project_build 从 676 行降至 498 行，project_state 为 193 行；增量缓存、头文件变换、超大状态恢复和构建锁回归保持通过。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `DDCFC41294A96B662DDBA4697672FE56FAAFDC63BCDAA1DB8DCB3AD22195BE93`。

R3 运行与注册表收口补充：新增 RunTask、TaskScheduler::schedule_run 和 WorkbenchSession::run_program；工具链目录、增删改、启停、默认选择、重探测和 PATH 发现全部通过 WorkbenchSession。CLI 拆为 dispatcher/support/toolchain/build-run/project 五部分，最大文件 318 行。并发运行 Debug/Release 测试时发现句柄探针的句柄槽复用假阳性，已改为验证对象可执行事件操作。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `6E2FF170AECA442CCE90B2452A7185FB95D72AE5D98E94C053A7CB030893FB0C`。

R2 工作区与任务拆补充：project_workspace 收口构建锁和安全清理，project_build_task 收口异步任务包装，project_build 由 498 行降至 397 行。增量缓存、头文件变更、超大状态恢复、清理与构建锁回归保持通过；Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `49008DD64112B4B366FF81BCF442691B6F2CBDB7DFFD991471EDE6819A93ADD5`。

R2 CompilerAdapter 补充：项目层编译参数和链接/归档已收口到 `crystal_compiler`；新增四类链接结果与参数计划测试，架构守卫阻止 GCC 选项和直接进程调用回到项目层。`project_build.cpp` 为 383 行，`compiler.cpp` 为 475 行。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `590881E0DD96B59A4FDD6EB41E81F8949C253FF7F88B798FD02229B74474786F`。

R3 项目工作流收口补充：新增 WorkbenchSession 的项目创建/读取/清理/构建与工具链探测接口，项目构建超时参数可透传；CLI 已无直接领域服务或进程执行器调用。应用层拆为 session/projects/toolchains 三个实现文件。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `74B1D268B53F689DE2A8983EB28BC7B2245710F5D23F471DBDFEE3FDD7CD7318`。

R3 注册表并发补强：工具链写操作加入跨进程文件锁，保存临时名改用系统随机源；当前项目查询改为持锁副本。独占锁回归证明冲突稳定映射为 ErrorCode::conflict，并修复了错误构造中移动先于比较的求值顺序缺陷。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `0C331F7559553F8E0CBEC961F444132438552EAD469CEA3206FBDF65D070EB3B`。

R3 错误模型补充：ProjectCreationResult 增加 ErrorCode，构建锁和安全清理迁到 Status；重复项目、非法参数、项目锁冲突与 IO/路径越界现在具有稳定分类。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `1D33089942B9E2F854C4B0BDEEDFF36F42DB68C96589891627F1B55EF82CA18F`。

R3 构建错误传播补充：BuildResult、LinkResult、TargetBuildResult、ProjectBuildResult 增加 ErrorCode 并在项目目标间传播；新增超时/取消/启动/链接/路径/冲突分类回归，同时修复取消和超时被无产物检查覆盖的错误。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `CB5018C6BC5EB0E9094C6C087F8187A039AC52E67D255F70F8862B2EFBC1A7AC`。

持久化边界补强：抽取共享有界 JSON 读取实现，工具链注册表增加 256 KiB 与 32 层嵌套限制，项目保持 1 MiB/64 层；超限和嵌套攻击均在解析前拒绝。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `85A676B6707CE477123ABBAAC5A8C88EF9EBF2F4EF1F06ECFA634C237FB34D9B`。

运行错误与临时文件补充：CompileAndRunResult 新增 ErrorCode 与 execution_failed 分类，区分编译失败、启动失败、取消、超时和程序非零退出；项目 JSON 原子写入改用系统随机临时后缀。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `4CA80D76266613FC4940ED7D48B4F999BE319537C9A878959F6EF04AE848465C`。

R2 适配器文件拆补充：CompilerAdapter 的目标参数与链接实现独立为 compiler_adapter.cpp（92 行），compiler.cpp 降至 425 行，compiler_tasks.cpp 只处理异步任务协议。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `9A604DB389F0AB0C4A94D81FFFB1EEEBE610936C0848E618E02933A3FA1ECFDA`。

依赖感知增量与专家验收：三位专家审查识别并关闭了新头文件/遮蔽、共享依赖膨胀、编译竞态和 depfile 职责泄漏问题。最终采用编译器 depfile 内容哈希 + 项目路径集合 + schema v2 唯一文件表 + 双阶段稳定性复核；`CR-PROJ-002` 升级为 verified。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `CAF0C1B7266BF2FF415BC710B36B0273D1D80A9B918E47810047A700CEB58550`，详见 `docs/reviews/2026-12-23-dependency-incremental-acceptance-review.md`。

有界并行编译推进：新增 `project_compile` 与 `ProjectBuildRequest::max_parallel_compiles`/CLI `--jobs N`，默认 min(4, hardware_concurrency)、硬上限 64；共享取消链，输出回调串行化，结果按源顺序合并。并发 warning 回归与非法参数测试通过；Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `EB50DBBA88FE5B87D442B9E8663F6BEB410478CCD8D341280576D57B6C2D89C5`。

实时构建进度推进：新增 `project_progress` 和 `ProjectBuildProgress`，`TaskEvent` 暴露 completed/total/rebuilt/skipped units 与 elapsed milliseconds；并行单元完成时即时串行发布，调度器合并旧 `on_event`，不产生重复事件。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `8256779F783420E92077987ABAB8BD42F84719E52764BF9BCA1DE928E400D6F4`。

终态进度一致性补充：TaskScheduler 保留每个项目任务最近富进度，终态 TaskEvent 与 TaskSnapshot 同步 completed/total/rebuilt/skipped/elapsed 字段。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `68A863F9AF2BC6F1C8A00D32209BCF8A4F16648EB7B76B6017A85907E044AF8A`。

受信任外部 Include 根推进：新增 ADR-0008，工具链注册表/CLI/WorkbenchSession 支持 `trustedIncludeDirectories`/`--trusted-include`；构建自动注入 `-I`，外部已引用头按绝对路径签名增量跟踪，未登记依赖仍返回 path_escape。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `A43C32AFE43A7F95505CFEF890C4D5B50BA7E9D98DF8BCDD7EFD06EDF650FD2F`。

进程与探测错误分类推进：ProcessResult 增加稳定 error_code，ToolchainInfo 增加可选 error_code 与 JSON errorCode；启动、缺失路径、IO、超时、取消、执行失败和工具链不可用均由结构化分类覆盖。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `ED26D997FA99E1E8DD1F9E4DB7AE29B155631F6D4EBB130DCACA4D982C0F94D9`。

注册表 Status 合同推进：ToolchainRegistry 的全部 load/save/变异操作新增 Status 重载，WorkbenchSession 与项目构建改用结构化结果，旧 bool/string 重载保持兼容。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `C9AFE665F631E7533CC422F539678330EA65434BF89B528EF824AEC5C5DF8720`。

构建期目录监视推进：crystal_platform 新增 DirectoryChangeWatcher（ReadDirectoryChangesW 重叠 I/O），项目构建在初始快照后以 scoped watcher 替代各目标重复全树扫描，忽略 .crystal-build/.git，失败自动回退扫描。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `ADEECCF5BE419BB3927D8C35CC41A5FA5CF38664EF192AF791FE0B85312B5C27`。

目录代次索引推进：新增 project_path_index，按目录时间戳和直接成员持久化 `.crystal-build/path-index.json`，未变化目录复用、变化目录增量重扫；损坏索引自动回退并重写。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `50853F06897035A34AE40BF8D7CE29232DC4BA49A809ECE5E15CBBF804E1969E`。

注册表原生 Status 收口：ToolchainRegistry 的 load/save/增删改/启停/选择/重探测核心直接返回 Status，删除英文消息反推；旧 bool/string 方法仅转换 Status 错误消息。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `080895E38C5FAAC5CC09F1CCE5F7FCB1FCBFBC8F0A530F87172E0153AAE93465`。

R3 有界任务历史推进：TaskScheduler 增加可配置终态历史上限（默认 256，最小 1）和未拉取事件队列上限（默认 4096，最小 1），完成时自动裁剪最旧终态任务及进度，支持显式 `prune_finished()` 与 `dropped_events()` 累计计数；事件缓冲改为 deque，满队列丢弃最旧事件为摊还 O(1)；`wait()` 增加完成事件发布和自动裁剪屏障。Debug/Release 9/9，Release 两次清洁构建 SHA-256 均为 `EE7F7CB409AAFF50A40D26CC24B4C9E4A1662553DCB2CF04678A9D57FFEA1C5F`。

GUI 应用契约推进：新增无链接依赖的 `crystal_application_contracts`、GUI 专用值 DTO、`ApplicationPort` 与运行时工厂；`crystal_application` 以 PRIVATE 链接领域实现，`SessionApplicationPort` 映射结果并随 TaskScheduler 裁剪同步清理跟踪任务。架构守卫新增契约隔离、非 GUI 禁止 Qt 和未来 `src/gui` 领域头/Win32 禁入检查。Debug/Release 11/11，Release 两次清洁构建 SHA-256 均为 `EE7F7CB409AAFF50A40D26CC24B4C9E4A1662553DCB2CF04678A9D57FFEA1C5F`；CLI 未引用新增端口符号，静态链接产物保持不变。

GDB SourceMap 验收推进：新增 `tools/verify-gdb-sourcemap.ps1` 并注册 `gdb_sourcemap` CTest；验证中文目录/文件名第 2 行断点、`CrystalFrame` 与 `main` 栈帧、编译目录及无 Crystal 暂存前缀。ADR-0010 固化 MinGW GDB 18.1 的 ASCII 可执行暂存、UTF-8 主机/目标字符集和 IDE 自有 Unicode 源码读取边界。Debug/Release 12/12，Release CLI 哈希保持 `EE7F7CB409AAFF50A40D26CC24B4C9E4A1662553DCB2CF04678A9D57FFEA1C5F`。

G4B 就绪复审收口：修复 TaskScheduler 析构自 join、pending 取消延迟、待执行队列无上限；修复 Debug DWARF 暂存前缀泄漏；将 ApplicationPort 改为跟踪表局部锁、1 MiB 有界增量输入和 4096 事件有界实时输出，补齐项目路径保真与工具链清空语义；拆分纯 `diagnostic.hpp` 并强化架构守卫。ADR-0011 记录线程与流边界。Debug/Release 12/12，Release 两次清洁构建 SHA-256 均为 `C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`。

调试端口契约推进：新增无链接依赖的 `crystal_debug_contracts`、`DebugPort`、会话/断点/栈帧/变量/事件值类型和独立 `debug_contract` 探针；ADR-0013 冻结 GDB/MI 端口、线程边界与 ADR-0010 暂存复用。Debug/Release 13/13，Release CLI 哈希保持 `C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`。
