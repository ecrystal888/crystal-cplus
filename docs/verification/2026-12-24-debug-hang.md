# GDB 调试会话审查卡死修复

- 日期：2026-12-24
- 基线：`abe5086`，包含尚未提交的 GDB/MI adapter 工作树
- 环境：Windows x64；GCC/MinGW-w64 16.2.0 UCRT/POSIX/SEH；GDB 18.1；CMake 4.5.2；Ninja 1.13.2

## 原因

1. GDB/MI 解析器在异常分隔符、缺少结束符、嵌套过深和游标未前进时没有形成失败结果，部分路径会持续追加节点直至内存耗尽。`frames()` 在无效 MI 结构上触发 `std::bad_alloc`，测试清理阶段随后卡住。
2. 管道读取没有限制单条 MI 记录的总长度，异常或恶意输出可绕过解析器的有限结构约束并造成无界缓冲。
3. `resume()`/`step()` 等待 `^running` 时，目标可能已经产生较新的停止或退出事件；命令返回后无条件写回 `running` 会把 `exited` 状态倒退并丢失退出信息。
4. CTest 测试没有超时。调试进程一旦不再推进，审查命令会永久等待。

## 修复

- MI 解析器使用显式成功状态；元组和列表必须让游标前进，分隔符和结束符必须匹配，嵌套上限为 128。
- adapter 将无效、截断或超长的 MI 记录转换为 `failed` 事件和立即返回的内部错误；单条记录上限为 1 MiB。
- 命令状态提交使用停止事件代次检查，保留命令执行期间已经发生的更晚停止或退出事件。
- `exited-normally` 明确映射为退出码 0。
- 每个 CTest 增加显式超时；GDB 回归上限为 60 秒，其余调试相关检查为 60—120 秒。
- 调试回归先消费进入 `main` 时的停止事件，再验证用户断点；同时覆盖非法尾随分隔符和截断列表。

## 验证

```
cmake --build --preset windows-x64-debug
ctest --test-dir build\windows-x64-debug -j 2 --output-on-failure
```

结果：14/14 通过，总耗时 46.99 秒；其中 `debug` 1.33 秒、`gdb_sourcemap` 3.80 秒、`debug_contract` 0.08 秒、`architecture` 0.11 秒。

```
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release --target workbench-tests
```

`crystal_debug` Release 静态库编译并链接成功，但完整 `workbench-tests` 被既有
`tests/test_process.cpp:131` 在 GCC 16.2.0、`-O3 -Werror` 下的
`-Wdangling-pointer`/`-Wmaybe-uninitialized` 诊断阻断。因此 Release 的 `debug`
运行时用例尚未执行；该既有告警不属于本次调试会话修复。
