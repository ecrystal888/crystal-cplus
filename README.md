# Crystal C++ IDE

Crystal C++ IDE 是依据现有审查报告、PRD 和开发规则建立的 Windows x64 C/C++ 工作台实现。

当前版本为 `0.4.0-preview`，完成了专家验收路线中的 G0—G3 核心工作，并加入 GDB/MI 适配器与发行包基础：

- Windows 原生进程执行、三个标准流的显式句柄白名单、Job Object 进程树清理；
- 实时标准流回调、增量标准输入、协作取消、结构化停止原因；
- 异步 `BuildTask` 与原子 `CompileAndRunTask`，构建失败绝不执行旧产物；
- 源/输出文件 ID 判重，禁止硬链接和别名覆盖源文件；
- 有界源码暂存、随机排他临时目录和 GCC 诊断源位置回映；
- Debug/Release 单文件构建、`compile-run`、C/C++ 与中文路径；
- 结构化持久化工具链注册表、来源区分、启停、重新探测、默认选择和独立编译集；
- GCC/G++、GDB、GDB Server、Make、WinRes 的能力探测；
- 确定性 Release 链接和自包含 CLI，安装后不依赖 MinGW 运行库 DLL。
- 版本化 `project.crystal.json` 项目模型和五种构建模板；
- 多单元 C/C++ 控制台、GUI、静态库和共享库构建；CompilerAdapter `-MMD` 依赖捕获、目录索引/构建期 watcher、有界并行编译、实时进度、受信任 SDK include 根和受控 clean；
- `WorkbenchSession`/`TaskScheduler`/`RunTask`/`ProjectBuildTask` 统一应用入口，稳定 ErrorCode/Status 合同、固定 worker pool 与有界任务历史/事件队列；
- 独立 `crystal_application_contracts` 与 `ApplicationPort`，GUI 经 composition root 注入会话适配器，不暴露 compiler/project/toolchain/Win32 类型；
- GDB 18.1 Unicode 路径验收脚本，验证中文目录/文件名断点、栈帧和编译目录，并固化 ASCII 暂存与 UTF-8 字符集约束；
- GUI 应用端口具备有界实时输出/输入、任务过载拒绝、独立管理线程边界和真实项目路径语义；
- `crystal_debug_contracts`/`DebugPort` 与 `crystal_debug` GDB/MI 适配器已覆盖断点、栈帧、变量、求值、继续、单步、停止和事件轮询（ADR-0013/0014）；
- `crystal_platform::InteractiveProcess` 提供长生命周期 stdin/stdout/stderr、非阻塞读取、退出码和进程树清理（ADR-0014）；
- 规范化 Windows 路径、SourceMap、显式句柄白名单、Job Object 进程树清理和确定性/可复现 Release。
- 只读组件最新版检查，以及覆盖全部清单组件的手动候选更新、SHA-256 校验、隔离验证和显式清单提升入口。

这是核心命令行技术预览，尚不包含可发布 GUI、生产调试入口、公开可信签名和自研 C++ 编译器前端。源码包含默认关闭的 Qt 最小窗口切片，但在取得并校验 Qt 6.13.0 源码包并完成实际构建前不进入发行物。自签预览包仅用于本机测试，不构成公开正式发行。GDB/MI 适配器目前由自动化测试直接验证，尚未接入用户工作流。

## 许可证

Crystal C++ IDE 原创代码采用 **GPL-3.0-or-later**，官方 GPL v3 全文见 [LICENSE](LICENSE)，项目通知与 Qt 集成义务见 [NOTICE](NOTICE)。Qt 基线按 ADR-0012 升级为 6.13.0，将动态或符合 GPLv3 的方式集成；当前仓库尚未包含 Qt 源码或二进制。

文档：

- [开发说明](docs/development.md)
- [Crystal C++ IDE 独立 PRD](docs/prd/Crystal-Cpp-IDE-PRD.md)
- [需求追踪矩阵](docs/prd/requirements-traceability.md)
- [ADR-0001 核心纵向切片](docs/adr/0001-workbench-core-slice.md)
- [专家团队验收与演进报告](docs/reviews/2026-12-23-expert-acceptance-review.md)
- [0.3.0 G3 专家复审报告](docs/reviews/2026-12-23-g3-expert-acceptance-review.md)
- [Crystal 0.2.0 G0—G2 验证记录](docs/verification/2026-12-23-crystal-g0-g2.md)
- [Crystal 0.3.0 G3 验证记录](docs/verification/2026-12-23-crystal-g3.md)
- [G3-C 正确性与边界硬化验证](docs/verification/2026-12-23-crystal-g3c-hardening.md)
- [ADR-0004 Unicode SourceMap](docs/adr/0004-source-map-unicode.md)
- [ADR-0005 GPL-3.0-or-later 与 Qt 集成](docs/adr/0005-qt-and-project-license.md)
- [ADR-0012 Qt 6.13.0 与工具链兼容策略](docs/adr/0012-qt-6.13-and-toolchain-compatibility.md)
- [ADR-0013 独立 GDB/MI 调试端口契约](docs/adr/0013-debug-port-contracts.md)
- [ADR-0014 调试器交互式进程端口](docs/adr/0014-interactive-process-port.md)
- [交互式进程验证](docs/verification/2026-12-23-interactive-process.md)
- [ADR-0006 模块化单体与依赖规则](docs/adr/0006-modular-monolith-and-dependency-rules.md)
- [ADR-0007 依赖感知增量构建](docs/adr/0007-dependency-aware-incremental-build.md)
- [ADR-0008 受信任外部 Include 根](docs/adr/0008-trusted-external-include-roots.md)
- [ADR-0009 GUI 专用应用契约与端口注入](docs/adr/0009-gui-application-contracts.md)
- [ADR-0010 Windows GDB Unicode 路径暂存与字符集](docs/adr/0010-gdb-unicode-path-staging.md)
- [核心依赖增量验收报告](docs/reviews/2026-12-23-dependency-incremental-acceptance-review.md)
- [架构专家评审与演进记录](docs/reviews/2026-12-23-architecture-evolution-review.md)
- [G4A 前置验证记录](docs/verification/2026-12-23-crystal-g4a-prerequisites.md)
- [R1 平台适配层验证](docs/verification/2026-12-23-architecture-r1-platform.md)
- [R2/R3 架构演进验证](docs/verification/2026-12-23-architecture-r2-r3.md)
- [R3 应用层验证](docs/verification/2026-12-23-architecture-r3-application.md)
- [GUI 应用契约验证](docs/verification/2026-12-23-application-contracts.md)
- [GDB 栈帧 SourceMap 验收](docs/verification/2026-12-23-gdb-sourcemap-acceptance.md)
- [G4B 就绪度专家复审报告](docs/reviews/2026-12-23-g4b-readiness-expert-review.md)
- [原始行为审查与系统架构](review-output/01-审查报告与系统架构.md)
- [产品需求文档](review-output/02-产品需求文档PRD.md)
