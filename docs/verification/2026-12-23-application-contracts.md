# Crystal C++ IDE GUI 应用契约验证

- 父基线：`1e45c3b`
- 验证环境：Windows x64，GCC 16.2.0，MinGW-w64 14.0.0 UCRT/POSIX/SEH，CMake 4.5.2，Ninja 1.13.2
- 范围：ADR-0009 的 GUI 应用契约、端口适配器、依赖边界和自动化回归

## 交付物

- `include/crystal/ide/application_contracts.hpp`：纯值 DTO 与 `ApplicationPort`。
- `include/crystal/ide/application_runtime.hpp`：`create_workbench_application()` 工厂。
- `src/workbench/application_contract_mapping.cpp/.hpp`：领域 DTO 到 GUI 值类型的显式映射。
- `src/workbench/session_application_port.cpp`：`WorkbenchSession` 适配、任务提交跟踪与非阻塞结果查询。
- `tests/test_application.cpp`：端口正常、边界和错误路径集成测试。
- `tests/application_contract_probe.cpp`：只链接 `crystal_application_contracts` 的独立性探针。

## 架构结果

- `crystal_application_contracts` 为 INTERFACE 目标，无 `target_link_libraries`，不依赖任何领域库。
- `crystal_application` 以 PUBLIC 暴露契约、以 PRIVATE 链接 compiler/toolchain/project/platform。
- 契约头不包含 Qt、`<windows.h>`、进程、编译器、工具链、项目、任务调度器或具体 Session 头。
- 架构守卫检查现有契约头、阻止 Qt 进入非 GUI 源码，并为未来 `src/gui` 源码预置领域头与 Win32 禁入规则。
- GUI 端口只提供非阻塞任务启动、快照、事件、取消、裁剪和终态结果查询；不暴露阻塞 `wait()`。
- 适配器维护的任务提交表随 `TaskScheduler` 自动或显式裁剪同步清理，保持长期会话的有界内存目标。

## 自动化证据

- `application` 测试覆盖：工具链目录/探测/增删改/启停/默认选择/重探测/发现；项目创建、重复冲突、打开、当前项目、项目构建与清理；文件构建成功/失败、编译运行、单程序运行、真实取消；未知任务、无项目和缺失工具链错误；结果裁剪。
- `contract` 探针只链接 `crystal_application_contracts` 即可编译、链接并运行，证明契约不依赖领域实现库。
- `architecture` 守卫通过，验证目标方向、契约隔离、无 Qt 泄漏及未来 GUI 禁入规则。
- Debug CTest：11/11 通过。
- Release CTest：11/11 通过。
- Release 连续两次清洁构建 CLI SHA-256 均为 `EE7F7CB409AAFF50A40D26CC24B4C9E4A1662553DCB2CF04678A9D57FFEA1C5F`。CLI 未引用新增端口对象中的符号，静态链接器未拉入未使用对象，因此该产物哈希与上一提交一致。

## 当前边界

- 尚未下载或集成 Qt；仓库仍不包含 GUI 实现。
- `ApplicationPort` v1 在任务终态提供完整输出和诊断，尚未提供逐块实时输出事件。
- GDB 栈帧 SourceMap 验收已完成，见 `2026-12-23-gdb-sourcemap-acceptance.md`；GDB/MI 调试端口属于 G4B 实现工作。
