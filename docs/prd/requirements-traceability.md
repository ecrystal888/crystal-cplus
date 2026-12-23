# Crystal C++ IDE 需求追踪矩阵

| 需求 ID | 实现 | 自动化/证据 | 状态 |
|---|---|---|---|
| CR-PLAT-001 | `process.cpp`、稳定 ProcessResult 分类、`directory_watcher.cpp` | `test_process` 路径/超时/取消/watcher、句柄与进程树探针 | verified |
| CR-TASK-001 | `ProcessInputBuffer`、Build/Run/CompileAndRunTask、固定池、富进度事件、有界历史/事件队列、稳定执行错误码 | `test_tasks` 取消/超时/非零退出、`test_session` 进度统计/历史裁剪/事件丢弃、`test_process` | verified |
| CR-TOOL-001 | `toolchain.cpp`、可选错误分类、原生 Status 注册表核心、有界存储、受信任 include 根、`WorkbenchSession` | `test_toolchain` 原生 Status/兼容外观/持久化、`test_session`、`test_cli` | verified |
| CR-BUILD-001 | `CompilerService`、链接适配器、结构化构建错误 | `test_compiler`/`test_tasks` 失败与取消分类、`test_cli` | verified |
| CR-MAP-001 | `#line` SourceMap、诊断回映、调试前缀映射、GDB Unicode 路径暂存（ADR-0010） | Unicode 文件名 `__FILE__`、二进制临时前缀检查、`gdb_sourcemap` 中文断点/栈帧/编译目录 | verified-windows |
| CR-PROJ-001 | `ProjectFile`、五种模板、结构化创建错误 | `test_project`、`test_session` 重复/非法项目回归、项目 CLI | verified |
| CR-PROJ-002 | `ProjectBuildService`、`project_dependencies`、`project_compile`、`project_progress`、受信任 SDK、CompilerAdapter `-MMD` 捕获 | `test_project` 增量/受信 SDK/并行/进度、`test_session` TaskEvent、`test_cli`、双构建哈希 | verified |
| CR-PROJ-003 | containment、reparse 检查、构建/注册表锁、路径索引、共享 JSON 限制 | 删除源、联接逃逸、锁冲突、索引损坏回退、状态/注册表超限 | verified |
| CR-REL-001 | 静态 CLI、确定性链接、bootstrap、CI YAML | 两次 Release 哈希、清除开发 PATH | verified-local |
| CR-ARCH-001 | CMake 分层目标、路径 platform、任务/注册表/模板拆分、`crystal_application_contracts` 与 `ApplicationPort` | `tools/check-architecture.cmake`、CTest architecture/contract/application | verified-stage |
| CR-IDE-001 | GUI application contracts 已冻结（ADR-0009）；桌面实现尚未开始 | `test_application` 端口正常/边界/错误路径、`contract` 独立链接探针 | planned |
| CR-DBG-001 | 尚未实现 | G4B | planned |
| CR-EDU-001 | 尚未实现 | G5 | planned |
| CR-ECO-001 | 尚未实现 | G5 | planned |
| CR-REL-002 | ADR-0005、LICENSE/NOTICE、SBOM、签名、远端 CI | 许可证决策已完成；SBOM/许可证索引、签名、安装包合规与远端 CI 待完成 | blocked |

本矩阵随功能提交更新；测试入口通过不等于需求完成，必须能够指出直接证据。
