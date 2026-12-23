# ADR-0002：Crystal C++ IDE 核心硬化与任务协议

- 状态：Accepted
- 日期：2026-12-23
- 关联：专家审查 P0/P1、G0—G2

## 决策

1. 产品与代码命名统一为 Crystal C++ IDE；工作台外部工具链编排位于 `src/workbench`，自研编译器保留在 `src/compiler` 边界。
2. 子进程只能使用绝对可执行路径；通过 `STARTUPINFOEXW` 的句柄白名单只继承三个标准流。
3. 进程任务返回结构化终止原因，并通过 `ProcessInputBuffer`、输出回调、协作取消和 Job Object 形成可组合任务。
4. `BuildTask` 和 `CompileAndRunTask` 是 GUI 与 CLI 的共同任务边界；GUI 不得直接调用同步函数或拼接命令。
5. 源文件不可成为输出文件别名；使用 Win32 文件身份判断硬链接和符号链接。
6. Unicode 目录且 ASCII 源名的场景直接进入原源码目录；其他场景使用随机排他暂存和诊断回映。非 ASCII 文件名的 `__FILE__`/调试路径仍是进入调试器前的 SourceMap 阻断项。
7. Release 产物使用确定性 PE 时间戳、稳定路径映射和静态运行库；CI 比较两次干净构建哈希。
8. 工具链定义使用版本化 JSON 注册表，来源分为 bundled/user/discovered；发现项不得覆盖内置项，内置项可停用不可删除。
9. nlohmann/json 作为受控第三方依赖固定在 3.12.0，纳入组件清单、哈希、许可证和最新版检查。

## 后果

核心服务可以在无 GUI 环境下验证取消、流、资源清理、数据保护和工具链持久化。新增的外部工具与调试器必须复用同一进程边界，不得重新引入 shell 拼接、裸路径解析或无限输出缓冲。
