# 核心切片验证记录

- 日期：2026-12-23
- 范围：FR-04、FR-05 的首个 Windows x64 核心纵向切片
- 构建目录：`build/windows-x64-debug`、`build/windows-x64-release`
- 组件基线：`config/components.lock.json`

## 工具链

| 组件 | 实际版本 | 官方最新核验 |
|---|---|---|
| GCC/G++ | 16.2.0，`x86_64-w64-mingw32` | current |
| MinGW-w64 | 14.0.0 UCRT，POSIX/SEH | bundled with GCC package |
| GDB | 18.1 | current |
| GNU Make | 4.4.1 | current |
| CMake | 4.5.2 | current |
| Ninja | 1.13.2 | current |
| Git for Windows | 2.56.1.windows.2 | current |
| GitHub MCP Server | 2.4.2 | current |

`tools/check-components.ps1` 在交付时返回全部 `current`。

## 自动化验证

构建使用 `-std=c++23`、GNU 扩展关闭、`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror`。

| CTest | Debug | Release | 覆盖 |
|---|---|---|---|
| process | Passed | Passed | 参数引用、标准输入、标准流、超时、截断、Job Object 清理 |
| toolchain | Passed | Passed | GCC/G++/GDB/Make、16.2.0、x86_64、结构化 JSON、缺失工具 |
| diagnostics | Passed | Passed | Windows 盘符路径、行/列、error/warning/note |
| compiler | Passed | Passed | 真实 C/C++ GCC 构建、中文和空格路径、运行、错误行号 |
| cli | Passed | Passed | 版本、toolchain JSON、中文路径 build/run 往返 |

两个配置均为 5/5 通过。Release 安装产物位于 `out/install`，安装后的 `redpanda-workbench.exe --version` 返回 `0.1.0`。

## 手工验收

1. `toolchain --root O:\environment\mingw64` 返回 `Ready: yes`、`Complete: yes`。
2. GCC/G++ 为 16.2.0，GDB 为 18.1，Make 为 4.4.1，目标为 `x86_64-w64-mingw32`。
3. 位于 `P:\cplus\out\验收 中文`、名为 `主程序 中文.cpp` 的源文件构建成功，生成的 `程序 中文.exe` 运行退出码为 0。
4. 同目录错误源文件由 CLI 返回退出码 1，诊断为原始中文路径第 3 行，未返回成功状态。

## 当前边界

- 本切片是可复用核心和 CLI，不是 PRD 的完整桌面工作台。
- 仅实现 Windows 原生进程适配；项目模型、编辑器、调试会话、问题集和 GUI 尚未接入。
- GCC 16.2.0 的 ANSI 命令行限制通过 ASCII 临时源名规避；诊断已映射回原路径，但 `__FILE__` 和调试信息中的临时路径尚未解决，调试切片前必须处理。
- CLI 和用户程序标准流按原始字节保留，尚未加入控制台、文件或 UI 的字符集策略层。
- 尚未进行独立安全渗透、模糊测试和大规模持续运行；本次结论只覆盖表中测试与手工场景。
