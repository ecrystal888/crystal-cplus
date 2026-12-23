# ADR-0014：调试器交互式进程端口

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0006（模块化单体）、ADR-0010（GDB Unicode 暂存）、ADR-0013（DebugPort）

## 背景

`ProcessRunner` 面向一次性构建、运行和探测任务：调用开始后持续等待进程退出，最后一个结果对象才返回。GDB/MI 要求长生命周期进程、持续写入命令并按行读取响应，现有端口无法支持继续、单步和变量查询等交互操作。

## 决策

1. 在 `crystal_platform` 增加 `InteractiveProcess`，拥有长生命周期子进程和独立的 stdin/stdout/stderr 管道；所有 Win32 句柄、管道继承白名单和 Job Object 细节留在平台层。
2. API 提供启动、非阻塞可用输出读取、stdin 写入/关闭、I/O 等待、运行状态、退出码和终止操作。调用方可从不同线程读写，平台对象负责同步。
3. 子进程加入 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` Job Object；`terminate()` 终止整个进程树并关闭 Job，析构时兜底清理，避免调试器或 GDB 派生子进程残留。
4. `wait_for_io()` 以短轮询等待 stdout/stderr 可用或进程退出，不引入伪终端或跨平台线程回调；GDB/MI adapter 负责把字节流解析为协议事件。
5. `crystal_debug` 后续只依赖 `crystal_debug_contracts` 和 `crystal_platform`，不直接包含 Win32 头或复制 Job Object 逻辑。

## 后果

- 可以启动 GDB 并持续发送 `-break-insert`、`-exec-continue`、`-stack-list-frames` 等命令。
- 调用方必须在协议循环中主动 drain 管道；平台类不承诺无限输出缓存，避免静默丢失 MI 字节。
- 当前只实现 Windows 原生路径；非 Windows 平台返回 unsupported，后续在平台适配层补齐。
- 伪终端、环境变量注入和项目工作目录 sidecar staging 仍由后续 debug adapter 需求决定。

## 复审条件

- GDB/MI adapter 首次接入时验证命令响应超时、并发 stop、中文路径输出和进程树清理。
- 若需要终端仿真、非阻塞 stdin 或任意环境变量，扩展本端口并新增兼容测试。
