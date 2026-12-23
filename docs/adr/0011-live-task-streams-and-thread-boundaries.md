# ADR-0011：实时任务流与 GUI 线程边界

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0009（GUI application contracts）、ADR-0010（GDB Unicode 暂存）
- 触发：G4B 就绪复审发现的端口阻塞、实时输出、项目路径与配置清空问题

## 背景

ADR-0009 的首版 `ApplicationPort` 只返回终态标准流，要求调用方在 UI/控制线程串行调用，并由适配器使用单一互斥量保护全部操作。复审确认：

- 工具链检查、发现和重探测会同步启动多个进程，放在 UI 线程会冻结界面；放在后台线程时，单一端口锁又会阻塞任务事件轮询。
- G4B 交付包含运行输出，终态才返回输出无法支持长运行程序控制台。
- `ApplicationToolchainUpdate` 以空 vector 表示“不修改”，GUI 无法清空编译参数或受信任目录。
- 打开自定义文件名项目时，端口固定返回 `project.crystal.json`，与实际路径不符。
- `application_contracts.hpp` 通过 `diagnostics.hpp` 间接暴露 GCC 解析函数声明。
- 终态历史和事件队列已有上限，但待执行任务队列仍可被批量调度无限占用内存。

## 决策

1. 任务启动和任务监控/轮询保持非阻塞，可由 UI 线程调用。工具链检查、发现、重探测和项目清理等可能执行进程或磁盘工作的管理调用必须由 GUI 工作线程执行；适配器不得以端口级全局锁串行所有会话操作。
2. `SessionApplicationPort` 只对内部任务提交表和输入流表使用 `tracked_mutex_`；底层 `WorkbenchSession`、工具链注册表和 `TaskScheduler` 继续使用各自同步。
3. 新增 `ApplicationOutputEvent` 与有界输出队列：任务输出回调可从 worker/管道线程写入，队列上限 4096 个事件，满时丢弃最旧事件并累计 `dropped_task_output_events()`；UI 使用 `drain_task_output()` 拉取。完整终态输出仍保留在 `ApplicationTaskOutcome`。
4. 新增增量输入通道：当命令的 `standard_input` 为空时，端口为运行任务创建 `ProcessInputBuffer`，支持 `send_task_input()` 和 `close_task_input()`。缓冲区最多积压 1 MiB 未消费字节，超限写入返回 false；静态 `standard_input` 模式不启用增量输入。
5. `ApplicationToolchainUpdate` 的编译参数与受信任目录改为 `optional<vector<...>>`：`nullopt` 表示不修改，显式空 vector 表示清空。领域 `ToolchainUpdate` 增加默认关闭的替换标志，保持 CLI 和现有调用兼容。
6. `open_project()` 返回 `WorkbenchSession` 保存的规范化绝对项目路径，不再假设固定文件名。
7. 新增纯值头 `diagnostic.hpp`，只包含 `DiagnosticSeverity/Diagnostic`；`diagnostics.hpp` 保留 GCC 解析和格式化函数，application contracts 只包含纯诊断值头。
8. 架构守卫改为正则匹配尖括号、相对路径和空白 include；契约头只允许包含纯契约头，扫描范围扩展到更多源码扩展名，并禁止 Qt 进入 GUI 之外的 `workbench/cli/compiler/debug` 源码。
9. `TaskScheduler` 新增待执行队列上限，默认 1024、最小 1；队列满时新任务不进入队列，任务进入 cancelled 并发布 `pending task queue limit exceeded` 完成事件。`ApplicationPort` 在调度前检查容量，满队列返回 `ErrorCode::conflict`；调度器暴露当前 pending 数与上限供监控。

## 兼容性

- `ApplicationToolchainUpdate` 字段类型和 `ApplicationPort` 新增纯虚方法会影响尚未接入的 GUI 契约实现；当前唯一实现 `SessionApplicationPort` 已同步更新。
- `ToolchainUpdate` 新增布尔替换标志默认 false；旧 CLI/测试赋值非空 vector 的行为不变，并可显式清空。
- `ProcessInputBuffer::write` 增加 1 MiB 未消费字节上限；现有测试输入远低于上限。
- `diagnostics.hpp` 继续包含并重新导出纯诊断类型，现有包含者无需修改。

## 后果与边界

- 长时间运行任务可在完成前把标准输出/错误流式送入 GUI 队列，但队列满时丢弃最旧块，不提供对调试目标/编译器的背压。
- 工具链管理操作仍是同步 API，Qt 层必须把它们调度到工作线程；任务快照、事件和输出轮询不会被端口全局锁阻塞。
- 输出队列事件是文本块，不包含时间戳或序号；GDB/MI 结构化事件仍使用独立 debug port。
- 增量输入缓冲区有界，但单个输入块受该上限约束；静态输入继续使用现有一次性写入语义。

## 复审条件

- 首个 Qt 控制台接入后测量输出轮询延迟、事件丢弃率和 UI 线程阻塞。
- 若工具链管理需要取消/进度 UI，新增异步管理任务契约与独立 ADR，不把同步端口改造成隐式线程模型。
- GDB/MI port 必须独立定义断点、栈帧、变量、继续/单步、停止和进程清理事件，不复用任务文本流作为协议层。
