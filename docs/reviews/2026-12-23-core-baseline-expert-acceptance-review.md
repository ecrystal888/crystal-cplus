# Crystal C++ IDE 核心基线专家验收报告

- 审查基线：`cd6c375`
- 验收收口提交：`87314b1`
- 团队方向：系统架构、质量/安全/可靠性、产品与研发治理
- 验收范围：0.3.1 核心工作台、工具链、构建系统、应用层和发布治理

## 最终裁决

**核心基线通过验收，可冻结为 G4A 之后的开发基线。仓库所有者已确认 ADR-0005：原创代码采用 GPL-3.0-or-later，Qt 动态或符合 GPLv3 的方式集成；许可证、任务历史、GUI contracts 和 GDB 栈帧 SourceMap 门禁均已关闭。Qt 官方最新版已按 ADR-0012 升级为 6.13.0，G4B 首次引入 Qt 时按该 ADR 记录源码包来源、哈希和许可材料。**

三位专家在初始审查中均给出“有条件通过”。验收收口提交 `87314b1` 已关闭 watcher P1 竞态与溢出、全局编译并发预算、索引写失败降级、相对受信任路径、架构守卫覆盖和治理文档冲突。

## 专家问题关闭情况

| 方向 | 问题 | 结论 |
|---|---|---|
| 架构/质量 P1 | watcher 启动未确认首次读请求 armed，changed 不能刷新待处理通知，零字节溢出被忽略 | **已关闭**：`DirectoryChangeWatcher` 增加 ready 握手、check/checked 同步屏障、零字节完成失败和 armed 回归 |
| 架构/质量 P2 | 多项目任务可各自创建 64 worker，跨任务过度订阅 | **已关闭**：单任务硬上限 16，进程级编译信号量限制为 min(hardware_concurrency, 16) |
| 质量 P2 | path-index 超限/写失败会阻断构建 | **已关闭**：索引写失败降级为本次全量扫描，不阻断构建 |
| 质量 P2 | 手写注册表可含相对 trusted include | **已关闭**：加载和 add/update 均拒绝相对受信任路径 |
| 架构 P2 | 架构守卫未覆盖全部新增 project 实现 | **已关闭**：project_build_plan/task、compile、dependencies、path_index、progress 均纳入 GCC/process 禁止检查 |
| 架构 P2 | TaskScheduler 历史任务和事件队列无上限，长期 GUI 会话会累积内存 | **已关闭**：默认保留 256 个终态快照/进度和 4096 条未拉取事件，完成时自动裁剪，支持 `prune_finished()` 与 `dropped_events()`；`wait()` 等待完成发布屏障 |
| 架构 P2 | GUI 缺少独立 application contracts，直接依赖 WorkbenchSession 会泄漏领域实现类型 | **已关闭**：ADR-0009 新增无链接依赖的 `crystal_application_contracts`、`ApplicationPort` 和会话适配器；独立 `contract` 探针与 `application` 回归通过，架构守卫阻止领域头进入 GUI |
| 架构 P1 | Unicode 源身份尚未由 GDB 断点/栈帧独立验收 | **已关闭**：新增 `gdb_sourcemap` CTest 与 ADR-0010；GDB 18.1 中文断点、栈帧、编译目录通过，ASCII 暂存与 UTF-8 字符集约束已固化 |
| 架构/质量 P1 | TaskScheduler 活动任务析构自 join/未取消，pending 取消延迟且可能错误发布 running | **已关闭**：所有者线程同步 shutdown、取消并 join、弱引用回调破环、pending 取消立即完成、完成事件发布后才可裁剪；析构/pending/队列上限回归通过 |
| 质量 P1 | Debug EXE 与 GDB `info sources` 仍泄漏 `crystal-cpp-ide-*` 暂存前缀，原验收为假阳性 | **已关闭**：绝对 ASCII 暂存源/目录映射，测试读取有效性校验，EXE 字节扫描和 `info sources` 双重检查通过 |
| 架构/产品 P2 | ApplicationPort 全局锁阻塞进度轮询，缺少实时输出/增量输入，路径与清空语义不完整 | **已关闭**：ADR-0011 拆分轮询/管理线程边界，新增 4096 输出事件队列、1 MiB 输入上限、真实项目路径和 optional 清空语义 |
| 架构/质量 P2 | 契约头间接暴露 GCC 解析、架构守卫可绕过、待执行队列无上限 | **已关闭**：拆分 `diagnostic.hpp`；正则守卫覆盖全部 include/扩展名；pending 队列默认上限 1024 并可拒绝过载任务 |
| 产品 P1 | PRD G4 合同仍指向旧任务类型 | **已关闭**：改为 WorkbenchSession/TaskScheduler/RunTask/ProjectBuildTask/TaskEvent/application ports |
| 产品 P1 | PRD 与追踪矩阵状态口径不一致 | **已关闭**：统一定义 verified-windows/local/stage，CR-REL-001 为 verified-local |
| 产品 P2 | README、development、R3 验证与验收报告陈旧 | **已关闭**：当前能力、watcher、path-index、并行、信任根和 Status 合同均已同步 |
| 产品 P2 | components.lock 检查时间陈旧 | **已关闭**：刷新 checkedAt，并记录检查基线 `cd6c375` |

## 非阻断待演进项

- path-index 依赖目录时间戳，后续可用 USN/文件系统事件代次降低时间戳精度和快速重命名边界。
- `process.cpp`、`project_build.cpp`、`toolchain_registry.cpp` 等文件仍可继续拆分。

## 需求验收

| 需求 | 状态 | 证据摘要 |
|---|---|---|
| CR-PLAT-001 | verified | Win32 进程、句柄白名单、Job Object、watcher、ProcessResult error_code |
| CR-TASK-001 | verified | 固定池、Run/ProjectBuild、取消、富进度、终态事件/快照、有界历史与事件队列 |
| CR-TOOL-001 | verified | 原生 Status 核心、兼容外观、跨进程锁、有界 JSON、trusted include、增量跟踪 |
| CR-BUILD-001 | verified | C/C++、Unicode、SourceMap、四类产物、稳定构建/执行错误 |
| CR-MAP-001 | verified-windows | 中文路径、诊断、`__FILE__`、Debug 路径、GDB 18.1 中文断点/栈帧/编译目录 |
| CR-PROJ-001/002/003 | verified | 模型/模板、依赖捕获、路径索引、并行进度、SDK 信任、锁与 containment |
| CR-REL-001 | verified-local | 本地两次 Release 哈希一致；无远端 Actions 首次运行 |
| CR-ARCH-001 | verified-stage | CMake 分层、architecture CTest、无依赖 GUI contracts 与端口注入边界 |
| CR-IDE-001 / CR-DBG-001 | planned | GUI contracts、任务历史、GDB SourceMap 验收与 DebugPort 契约（ADR-0013）已冻结；G4B 实现尚未开始 |
| CR-EDU-001 / CR-ECO-001 | planned | G5 |
| CR-REL-002 | blocked | ADR-0005、LICENSE、NOTICE 已落地；无 SBOM/许可证索引、签名和远端 CI 首次运行 |

## 最终验证证据

- Debug CTest：13/13
- Release CTest：13/13
- Release 连续两次清洁构建 SHA-256：`C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`
- 组件检查：GCC/GDB/Make/CMake/Ninja/Git for Windows/GitHub MCP/GitHub CLI/nlohmann-json 均为 `current`
- 工作区：干净

## 下一步退出条件

1. G4B 首次引入 Qt 时按 ADR-0012 获取并校验 Qt 6.13.0 源码包来源、SHA-256 和许可材料。
2. 按 ADR-0005/0009/0010 开始 G4B 最小桌面工作台与 GDB/MI adapter 实现。
3. 增加 SBOM、第三方许可证索引、安装包许可检查和远端 CI。
4. 确认版本策略：继续 0.3.1 开发基线，或为验收提交创建新的语义化标签与发布记录。
