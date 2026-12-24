# Crystal C++ IDE 产品需求文档

- 状态：Active
- 版本：0.4.0-preview
- 日期：2026-12-23
- 说明：本文是 Crystal C++ IDE 的产品需求源。`review-output/02-产品需求文档PRD.md` 保留为外部产品行为基线研究，不再替代本文件。

## 1. 产品定义

Crystal C++ IDE 是面向 Windows 个人开发者、C/C++ 学习者和算法练习者的离线桌面 IDE。产品强调工作站就绪、工具链可控、构建可复现、诊断准确，并把外部工具链与自研编译器统一为结构化适配器。

目标平台首发 Windows 10/11 x64。Linux/macOS 保留架构边界，但不在当前发布承诺中。

## 2. 用户目标

- 新用户解压工具链后无需配置 `PATH` 即完成 C/C++ 编译、运行和基础调试。
- 项目能够明确区分内置、用户和自动发现工具链，并避免 32/64 位或错误版本混淆。
- 编辑、项目、构建、运行、调试任务不阻塞 UI，取消后不遗留进程。
- 构建结果可复现，失败不执行旧产物，项目路径不能逃逸项目边界。
- 中文目录、中文文件名、诊断、宏路径和调试源身份保持一致。
- 教学问题集、代码导航、主题和 VCS 作为后续效率能力与核心构建解耦。

## 3. 产品边界

- Workbench 负责 IDE、进程、工具链、项目、运行和调试；计划位于 `src/workbench`。
- Compiler 研究负责自研语言前端、IR、优化和后端；计划位于 `src/compiler`。
- 二者通过版本化 `CompilerToolchain` 契约连接，独立版本化和验收。
- 产品不内置账号或强制网络；默认构建不下载依赖、不上传遥测。

## 4. 需求与当前状态

状态：`planned`、`prototype`、`verified`、`verified-windows`（Windows 范围验证）、`verified-local`（本地可复现/安装验证，不代表远端发布验证）、`verified-stage`（阶段性架构验收）、`verified-with-boundary`、`blocked`。

| ID | 需求 | 状态 | 验收摘要 |
|---|---|---|---|
| CR-PLAT-001 | Windows x64 原生进程与离线执行 | verified | 绝对工具路径、显式句柄白名单、Job Object、无 shell |
| CR-TASK-001 | 异步构建和原子编译运行 | verified | 取消 <=2 秒、实时流/输入、失败不运行旧产物 |
| CR-TOOL-001 | 工具链注册与编译集 | verified | 来源、增删改、启停、探测、Debug/Release profile、受信任 include 根可持久化 |
| CR-BUILD-001 | 单文件 C/C++ 构建运行 | verified | C/C++、中文目录/文件名、原始诊断和停止原因 |
| CR-MAP-001 | 统一源身份与 SourceMap | verified-windows | 诊断、`__FILE__`、Debug 文件身份映射，Crystal 临时前缀不外泄 |
| CR-PROJ-001 | 版本化项目模型 | verified | schema、安全相对路径、五类模板 |
| CR-PROJ-002 | 项目构建图与增量 | verified | 多单元、EXE/GUI/静态库/DLL、依赖捕获+受信任 SDK 根、有界并行与实时进度、安全 clean |
| CR-PROJ-003 | 项目边界和并发保护 | verified | 联接/符号链接拒绝、跨进程锁、JSON 大小/深度限制 |
| CR-REL-001 | 可复现、自包含构建 | verified-local | 两次 Release 哈希一致、无 MinGW DLL 依赖 |
| CR-ARCH-001 | 模块化单体与可执行依赖边界 | verified-stage | CMake 分层目标与 architecture CTest 生效 |
| CR-IDE-001 | 最小桌面工作台 | prototype | 可选 Qt 源码切片已存在；Qt 6.13 源码包校验与实际构建验收尚未完成 |
| CR-DBG-001 | GDB/MI 源码级调试 | prototype | 独立 adapter 与测试覆盖已实现；尚未接入 GUI/CLI，sidecar 和并发终止仍待发行硬化 |
| CR-EDU-001 | 问题集、代码理解与教学模板 | planned | 用例比较、超时、导航和模板实例化 |
| CR-ECO-001 | 主题、VCS、扩展和外部工具 | planned | 可配置、失败隔离、离线可用 |
| CR-REL-002 | 公开发行治理 | blocked | Core SBOM、许可证索引、可复现包、远端 CI、手动组件更新和自签测试预览已验证；可信 CA 正式签名、正式发行演练及完整安装/卸载交付物仍待完成 |
| CR-REL-003 | 组件版本检查与手动更新 | verified-local | 只读最新版检查；候选下载/哈希校验、隔离验证和显式清单提升 |

## 5. G4 进入条件

开始桌面工作台和调试器前必须满足：

1. G3-C 所有 P0/P1 硬化门通过。
2. CR-MAP-001 在中文目录、中文文件名、诊断、`__FILE__` 和 Debug 流中一致；G4 用 GDB 栈帧再验收一次。
3. Crystal 独立 PRD 与追踪矩阵生效。
4. ADR-0005 已冻结 GPL-3.0-or-later 与 Qt 动态/GPLv3 合规集成；Qt 版本基线由 ADR-0012 升级为官方最新 6.13.0，首次引入 Qt 时按 ADR 校验源码包来源、哈希和许可。
5. GUI 只依赖 `crystal_application_contracts` 中的 `ApplicationPort` 与值契约（含 `TaskEvent`/`TaskSnapshot`、诊断和任务结果），经 composition root 注入实现；不直接调用 compiler/project/toolchain/Win32、具体任务类或 `WorkbenchSession` 实现头。

## 6. 非功能目标

- 取消观察延迟目标 <=2 秒；状态必须明确进入 cancelled。
- Release 二进制清洁构建可逐字节复现。
- 项目和构建状态读取有界；所有项目成员与构建目录受 containment 约束。
- 默认产品网络流量为零。
- 错误模型返回结构化原因并保留原始工具输出。
- 公共 schema 变更必须提升版本并提供迁移或拒绝规则。

## 7. 交付阶段

- G0—G3-C：核心、任务、工具链、项目和边界硬化，已形成 v0.3 基线。
- G4A：PRD、SourceMap、Qt/许可证 ADR。
- G4B：最小桌面工作台与 GDB/MI。
- G5：教学效率能力；自研编译器按独立 Compiler 路线推进。
