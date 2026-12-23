# Crystal C++ IDE 依赖感知增量构建专家验收报告

- 评审对象：`CR-PROJ-002` 依赖感知增量构建演进
- 专家组方向：系统架构、质量与安全、产品与研发治理
- 评审方式：三位独立只读专家审查 + 修复后全套自动化复核

## 一致结论

`-MMD` 依赖捕获方向正确，但第一轮审查认定“仅保存已出现依赖”存在静默陈旧产物风险，不能直接验收。新增头文件、`__has_include`、相对 `../` include 和本地同名头文件遮蔽均可能改变编译语义。

修复后采用“编译器依赖内容 + 项目路径集合”组合，并完成状态去重、编译窗口复核、职责拆分和治理同步。当前判定为 **通过验收，`CR-PROJ-002` 可升级为 `verified`**。

## 第一轮问题与关闭情况

| 严重级别 | 问题 | 关闭证据 |
|---|---|---|
| P1 | 新增/遮蔽头文件可能复用旧对象 | `project_dependencies` 扫描项目根路径集合；`__has_include` 与遮蔽黑盒测试均已通过 |
| P1 | 编译后哈希依赖存在竞态 | 编译前后复核源文件，编译开始时间守卫依赖修改，链接/状态提交前复核源、依赖与路径集合；变化返回 `conflict` |
| P1 | 共享依赖按单元重复存储且重复哈希 | `dependencyFiles` 唯一文件表 + 单元路径引用；构建内签名缓存；状态读写 16 MiB 上限 |
| P1 | depfile 解析回退到通用编译文件和项目文件 | 独立 `compiler_dependencies.cpp` 与 `project_dependencies.cpp`；项目层由架构守卫禁止 GCC depfile 语法 |
| P2 | 用户参数可能覆盖 `-MMD/-MF` | 捕获参数移动到全部用户/profile 参数之后，并有 `-MF ignored.d -MD` 回归 |
| P2 | 项目外非系统头策略未说明 | 明确返回 `path_escape`，新增项目外依赖回归，写入 ADR-0007 |
| P2 | depfile 对抗输入测试不足 | 覆盖中文/空格路径、续行与转义、缺失规则/源、NUL、非法 UTF-8、2 MiB、131072 token 上限 |
| P2 | 状态缺少 schema 版本与迁移证据 | `schemaVersion: 2`，旧状态/未知版本拒绝，旧 `dependenciesTracked=false` 触发一次重建 |
| P3 | 文件规模重新膨胀 | `compiler.cpp` 465 行、`compiler_dependencies.cpp` 164 行、`project_build.cpp` 529 行、`project_dependencies.cpp` 243 行、`project_path_index.cpp` 357 行、`project_build_plan.cpp` 140 行 |

## 关键实现

- `compiler_dependencies.cpp`：GCC Make depfile 续行、转义、UTF-8、资源和 token 限制。
- `project_dependencies.cpp`：唯一文件签名缓存、受信任 SDK 解析、编译窗口与最终稳定性复核。
- `project_path_index.cpp`：目录时间戳/成员持久化、增量路径集合哈希和损坏回退。
- `project_state.cpp`：schema v2、依赖文件表、单元引用集合、旧格式兼容、有界写入。
- `project_build.cpp`：只保留目标循环、链接、状态提交和事件编排。
- `ADR-0007`：记录决策、兼容策略和残余边界；`ADR-0003` 已标注部分被替代。

## 验证证据

- Debug CTest：9/9 通过
- Release CTest：9/9 通过
- Release 连续两次清洁构建 SHA-256：`080895E38C5FAAC5CC09F1CCE5F7FCB1FCBFBC8F0A530F87172E0153AAE93465`
- `tests/test_project.cpp`：覆盖共享依赖选择性重建、传递依赖、内容/时间戳/大小冲突、`__has_include`、遮蔽、缺失恢复、旧状态迁移、项目外依赖和状态去重结构。
- `tests/test_compiler.cpp`：覆盖 depfile 解析成功/失败、资源上限、中文与空格路径、参数覆盖防护。
- 并行迭代：`project_compile` 有界编译池、`--jobs N`、共享取消、回调串行化和稳定结果合并已通过并发生成警告回归。
- 进度迭代：`project_progress` 实时统计完成/总数/重建/缓存与耗时，`TaskEvent` 富字段及旧 `on_event` 兼容已通过并行回调回归。
- 终态进度：任务终态事件和 `TaskSnapshot` 保留最终进度，GUI 轮询和完成通知得到一致数据。
- 受信任 SDK：工具链注册表持久化受信任 include 根，自动注入编译参数并跟踪外部已引用头文件，未登记外部头继续被拒绝。
- 错误模型：ProcessResult 与 ToolchainInfo 已增加稳定错误码并保留旧字段；进程/探测分类回归通过。
- 注册表合同：ToolchainRegistry 核心直接返回 Status，删除英文文本反推；Session、项目构建和旧 bool/string 外观共享同一结构化合同。
- 构建期监视：scoped DirectoryChangeWatcher 替代目标间重复全树扫描，忽略构建目录变化，失败时自动回退扫描。
- watcher 加固：首次读取 armed 握手、同步 changed 屏障、零字节缓冲溢出失败和 armed 初始化回归。
- 目录代次索引：path-index 按目录时间戳增量重扫并复用未变化成员，损坏索引自动全量回退。

## 已接受边界

- 新增项目文件会触发保守重建，以换取 `__has_include` 和遮蔽正确性。
- 系统头文件由 `-MMD` 排除，通过工具链路径、探测版本与 profile 签名约束。
- 构建使用 armed watcher 与同步 changed 屏障覆盖构建期路径变化；最终复核之后、状态提交之前的极短窗口仍需后续事件代次/原子快照进一步消除。

## 演进建议

1. 为目录索引增加 USN/文件系统事件代次，降低时间戳精度和快速重命名边界风险。
2. 建立跨项目任务共享编译并发额度，并优化基于耗时的调度策略。
3. 为核心构建增加 SDK/目录版本签名和更细粒度的失效范围。
4. **已完成**：GUI 专用 application contracts（ADR-0009）与终态任务历史/事件队列保留策略已冻结并通过回归。
5. 核心构建验收、ADR-0005、GUI contracts 与任务历史均已收口；G4B 剩余前置为 GDB 栈帧 SourceMap 验收和 Qt 引入前版本复核。
