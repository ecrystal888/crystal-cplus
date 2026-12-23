# Crystal C++ IDE GUI 应用契约验证

- 父基线：`1e45c3b`
- 验证环境：Windows x64，GCC 16.2.0，MinGW-w64 14.0.0 UCRT/POSIX/SEH，CMake 4.5.2，Ninja 1.13.2
- 范围：ADR-0009/0011 的 GUI 应用契约、端口适配器、实时流边界、依赖守卫和自动化回归

## 交付物

- `include/crystal/ide/application_contracts.hpp`：纯值 DTO 与 `ApplicationPort`。
- `include/crystal/ide/application_runtime.hpp`：`create_workbench_application()` 工厂。
- `include/crystal/ide/diagnostic.hpp`：无编译器解析依赖的纯诊断值类型。
- `src/workbench/application_contract_mapping.cpp/.hpp`：领域 DTO 到 GUI 值类型的显式映射。
- `src/workbench/session_application_port.cpp`：`WorkbenchSession` 适配、任务提交跟踪与非阻塞结果查询。
- `tests/test_application.cpp`：端口正常、边界和错误路径集成测试。
- `tests/application_contract_probe.cpp`：只链接 `crystal_application_contracts` 的独立性探针。

## 架构结果

- `crystal_application_contracts` 为 INTERFACE 目标，无 `target_link_libraries`，不依赖任何领域库。
- `crystal_application` 以 PUBLIC 暴露契约、以 PRIVATE 链接 compiler/toolchain/project/platform。
- 契约头不包含 Qt、`<windows.h>`、GCC 解析函数、进程、编译器、工具链、项目、任务调度器或具体 Session 头；只允许包含纯契约头。
- 架构守卫使用正则覆盖尖括号、相对路径和空白 include，并扫描 `workbench/cli/compiler/debug/gui` 的相关 `.h/.hpp/.c/.cc/.cpp/.cxx` 文件。
- 任务启动与快照/事件/输出轮询不阻塞，可由 UI 线程调用；工具链检查/发现/重探测与清理等进程/磁盘操作明确要求 GUI 工作线程，适配器不再以端口全局锁阻塞任务轮询。
- 输出回调进入 4096 事件上限队列，满时丢弃最旧项并累计 `dropped_task_output_events()`；输入流支持 1 MiB 未消费字节上限与超限拒绝。
- `ApplicationToolchainUpdate` 使用 optional 列表区分“不修改”和“清空”；`open_project()` 返回真实规范化项目路径。
- 适配器维护的任务提交表随 `TaskScheduler` 自动或显式裁剪同步清理，保持长期会话的有界内存目标。
- `TaskScheduler` 待执行队列默认上限 1024；过载任务被拒绝并产生 cancelled 完成事件，端口在调度前返回 `ErrorCode::conflict`。

## 自动化证据

- `application` 测试覆盖：工具链目录/探测/增删改/启停/默认选择/重探测/发现与清空；项目创建、重复冲突、自定义文件名打开、当前项目、项目构建与清理；文件构建成功/失败、编译运行、单程序运行、运行前实时输出、标准错误输出、真实取消、增量输入与超限拒绝；未知任务、无项目和缺失工具链错误；结果裁剪。
- `contract` 探针只链接 `crystal_application_contracts` 即可编译、链接并运行，证明契约不依赖领域实现库。
- `architecture` 守卫通过，验证目标方向、契约隔离、无 Qt 泄漏及未来 GUI 禁入规则。
- Debug CTest：12/12 通过。
- Release CTest：12/12 通过。
- Release 连续两次清洁构建 CLI SHA-256 均为 `C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`。

## 当前边界

- 尚未下载或集成 Qt；仓库仍不包含 GUI 实现。
- 工具链管理仍是同步 API，Qt 层必须将其放到工作线程；实时输出满队列采用丢弃最旧块并计数，不向子进程施加背压。
- GDB 栈帧 SourceMap 验收已完成，见 `2026-12-23-gdb-sourcemap-acceptance.md`；GDB/MI 调试端口属于 G4B 实现工作。
