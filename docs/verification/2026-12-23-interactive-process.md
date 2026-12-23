# Crystal C++ IDE 交互式进程验证

- 基线：`b7d4cdd`
- 环境：Windows x64，GCC 16.2.0，MinGW-w64 14.0.0 UCRT/POSIX/SEH，CMake 4.5.2，Ninja 1.13.2
- 范围：ADR-0014 `InteractiveProcess` 管道、非阻塞读取、stdin 关闭和 Job Object 进程树清理

## 实现

- `include/crystal/ide/process.hpp` 新增 `InteractiveProcessRequest` 与 `InteractiveProcess`。
- `src/workbench/process_win32.hpp` 收口 Win32 句柄 RAII、管道创建、UTF-8 参数转换和句柄白名单属性。
- `src/workbench/interactive_process.cpp` 实现进程启动、stdin/stdout/stderr、非阻塞 `wait_for_io()`、状态查询和进程树终止。
- 现有 `ProcessRunner` 复用同一 Win32 基础头，保持一次性执行语义。

## 自动化证据

- `process` 测试启动 `cmake -E cat`，分次写入 stdin、关闭 stdin，并验证 stdout 内容、退出码和终止接口。
- `process` 测试启动 `process-tree-probe tree-parent`，在父进程退出后通过 Job Object 清理仍存活的子进程，验证无残留进程。
- `process` CTest：通过。
- `architecture` CTest：通过。

## 当前边界

- 未实现伪终端、非阻塞 stdin 写入和环境变量映射；GDB/MI adapter 仍待接入。
- 非 Windows 平台当前返回 `ErrorCode::unsupported`。
