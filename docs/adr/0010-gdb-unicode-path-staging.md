# ADR-0010：Windows GDB Unicode 路径暂存与字符集

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0004（Unicode SourceMap）、ADR-0005（Qt/GDB 集成边界）、ADR-0006、ADR-0009
- 验证脚本：`tools/verify-gdb-sourcemap.ps1`

## 背景

Crystal 生成的 DWARF 5 行表使用 UTF-8 保存原始中文目录和源文件名。Windows 上的 MinGW-w64 GDB 18.1 有两个实测约束：

1. 默认 `host-charset` 为 CP936，会把 DWARF 中的 UTF-8 中文路径显示为乱码，按中文源文件名设置断点失败。
2. 设置 `host-charset UTF-8` 后，GDB 能正确解析中文断点和栈帧，但其 Windows 文件接口仍通过窄字符路径打开可执行文件，因此直接加载位于中文目录的可执行文件会失败。

同一台机器上的 GCC 16.2.0、Crystal 编译器和 Windows 宽字符路径层均可正常处理中文路径，问题局限于 GDB 进程的路径与字符集边界。

## 选项

1. 保持 GDB 默认 CP936，直接传入中文路径。实测行表乱码且中文断点失败，拒绝。
2. 全局启用 Windows UTF-8 ANSI 代码页。会改变机器级行为并影响其他本地工具，不能作为产品默认，拒绝。
3. 把源码和 `#line` 全部改成 ASCII，再由 IDE 反向映射。会破坏统一源身份并让 `__FILE__`、断点与栈帧不一致，拒绝。
4. GDB 使用独立 ASCII 可执行暂存路径，同时设置 UTF-8 主机/目标字符集；原始 Unicode 源身份保留在 DWARF 中，IDE 负责源码文件读取。采用。

## 决策

1. 未来 GDB/MI adapter 在 Windows 上把待调试可执行文件发布到受控、唯一的 ASCII 暂存路径，再交给 GDB 加载；原构建产物和项目路径保持不变。
2. GDB 启动后、处理任何 Unicode 源路径前设置 `set host-charset UTF-8` 和 `set charset UTF-8`。
3. 调试进程环境必须显式包含工具链 `bin` 目录，避免 ASCII 暂存后丢失调试版运行库搜索路径。
4. DWARF 中的中文项目目录、源文件名、编译目录和行号继续表示原始源身份；不得通过 ASCII 重写源码路径来规避 GDB 限制。
5. 断点、栈帧和错误跳转以 GDB 返回的 `file:line` 与 IDE 的 Unicode 路径读取层组合使用。GDB 自身因窄字符文件接口产生的源码列表警告是非致命的，不作为 IDE 打开源码的前置条件。
6. 暂存区必须位于受控临时根内，使用唯一目录名，只复制常规文件，并在调试会话结束后清理；后续实现不得通过 shell 拼接路径或复制不相关项目内容。

## 后果

- GDB 18.1 可在中文目录和中文源文件名下解析断点、命中位置、栈帧和编译目录。
- ASCII 暂存增加一次可执行文件复制；同一卷后续可在完成身份与边界校验后使用硬链接优化，但必须保持 ASCII 路径和清理语义。
- 仅复制主可执行文件不足以覆盖依赖 DLL、资源文件或相对工作目录的复杂程序；G4B adapter 必须显式定义 sidecar/DLL 策略与工作目录映射。
- GDB 的源码列表警告可能在升级前持续存在；IDE 自有编辑器不需要依赖 GDB `list` 才能跳转。
- 当前验收脚本只验证 SourceMap、断点、栈帧和编译目录，不替代 GDB/MI 变量、单步、继续、停止与进程清理的端到端验收。

## 复审条件

- 升级 GDB 时重新运行 `tools/verify-gdb-sourcemap.ps1`。
- 若上游 GDB 修复 Windows Unicode 可执行路径和源码打开行为，可新增 ADR 简化暂存路径。
- GDB/MI adapter 实现前必须冻结暂存目录生命周期、依赖 DLL/资源映射、环境变量和取消清理方案。
