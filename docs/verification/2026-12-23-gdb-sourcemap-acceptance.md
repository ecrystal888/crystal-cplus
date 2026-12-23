# Crystal C++ IDE GDB 栈帧 SourceMap 验收

- 父基线：`78ca4e6`
- 验证环境：Windows x64，GCC 16.2.0，GDB 18.1（MinGW-w64），Crystal CLI Debug/Release
- 范围：ADR-0004/ADR-0010 的中文目录、中文源文件名、断点、栈帧和编译目录验收

## 验收脚本

`tools/verify-gdb-sourcemap.ps1` 执行以下流程：

1. 在系统临时根下创建包含中文和空格的随机目录，并写入中文源文件名 `中文 栈帧.cpp`。
2. 通过 Crystal CLI 以 Debug 配置构建原始中文目录中的可执行文件，验证产品构建链路。
3. 把可执行文件复制到同一次运行的 ASCII `gdb-stage` 目录，保留 DWARF 中的原始 Unicode 源身份。
4. 启动 GDB 18.1，设置 `host-charset UTF-8`、`charset UTF-8` 和工具链 `PATH`。
5. 扫描 Debug EXE 字节，拒绝任何 `crystal-cpp-ide-*` 暂存路径前缀。
6. 按中文源文件名第 2 行设置断点，运行至命中并输出 `info sources`、`bt`、`info source`、`info frame`。
7. 精确检查断点位置、`CrystalFrame` 帧、`main` 帧、当前源文件、编译目录，以及 EXE 和 GDB 输出均不存在 Crystal 编译暂存目录前缀。

直接运行：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\verify-gdb-sourcemap.ps1 `
  -CliPath .\build\windows-x64-debug\crystal-cpp-ide.exe `
  -CompilerPath O:\environment\mingw64\bin\g++.exe
```

作为 CTest：

```powershell
ctest --preset windows-x64-debug -R "^gdb_sourcemap$" --output-on-failure
```

## 实测结果

- GDB 默认 CP936 会把 UTF-8 DWARF 中文路径显示为乱码，中文源文件名断点无法解析。
- 直接使用 UTF-8 字符集加载中文目录中的可执行文件会触发 GDB 窄字符路径失败。
- 按 ADR-0010 使用 ASCII 可执行暂存路径并设置 UTF-8 字符集后：
  - `break "中文 栈帧.cpp:2"` 解析到原始中文绝对路径第 2 行；
  - `CrystalFrame` 在第 2 行命中，参数 `value=21` 可见；
  - 调用栈显示 `CrystalFrame` 第 2 行、`main` 第 6 行；
  - `Current source file` 与 `Compilation directory` 均为原始中文路径；
  - 输出与路径中不包含 `crystal-cpp-ide-*` 暂存前缀。
- 复审曾发现相对 `-fdebug-prefix-map` 未覆盖 GCC 规范化路径，导致 Debug EXE 和 `info sources` 泄漏暂存前缀；修复为绝对 ASCII 暂存源/目录映射后，EXE 字节扫描和 `info sources` 均已通过。
- 在 CP936 系统上采用“先默认字符集加载中文可执行文件、再切换 UTF-8”的两阶段方式也可命中；该方式依赖本机 ANSI 代码页，验收脚本和产品方案仍采用跨代码页稳健的 ASCII 暂存路径。
- 系统临时目录含非 ASCII 时脚本使用 8.3 ASCII 短路径；GDB 超时时终止整个进程树，避免残留被调试进程。
- GDB 可能对自身打开中文源码文件发出非致命警告；IDE 将使用 GDB 返回的 `file:line` 身份和自身 Unicode 路径读取层，不依赖 GDB `list`。
- `gdb_sourcemap` CTest 通过。
- Debug CTest：12/12 通过。
- Release CTest：12/12 通过。
- Release CLI SHA-256 保持 `EE7F7CB409AAFF50A40D26CC24B4C9E4A1662553DCB2CF04678A9D57FFEA1C5F`；本变更仅新增验收脚本和测试注册，不改变 CLI 对象。

## 当前边界

- 本验收不实现 GDB/MI adapter，也不覆盖变量查看、继续、单步、停止和进程树清理的 GUI 端到端流程。
- 仅复制主可执行文件；依赖 DLL、资源文件和相对工作目录的调试暂存策略需在 G4B adapter 中完成。
