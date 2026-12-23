# ADR-0004：统一 Unicode 源身份与 SourceMap

- 状态：Accepted
- 日期：2026-12-23

## 决策

- 文件名为 ASCII 且父目录为 Unicode 时，直接以宽字符工作目录和 ASCII 文件名调用 GCC，不复制源码。
- 文件名本身含非 ASCII 时，生成 ASCII 暂存副本；副本首行使用标准 `#line 1 "原始文件名"`，让 GCC 在宏、诊断和调试行表中使用原 Unicode 文件名。
- 编译器固定使用 `-finput-charset=UTF-8`。
- 调试物理路径通过无盘符的 ASCII 相对参数及 `-fdebug-prefix-map` 映射到逻辑位置，不把 `crystal-cpp-ide-*` 暂存目录写入二进制。
- 主文件诊断继续映射为项目原始绝对路径；本地引号头文件由真实源码工作目录解析。

## 证据

- 中文源文件名程序运行时 `__FILE__` 输出 `中文 调试.cpp`。
- Debug EXE 不包含 Crystal 暂存目录字符串。
- 中文目录 + 自定义工作目录下本地头文件构建运行通过。

## 边界

- 当前只接管 GCC `#line` 与调试物理路径；GDB 18.1 的断点、栈帧和中文路径约束已验证，见 ADR-0010 与 `docs/verification/2026-12-23-gdb-sourcemap-acceptance.md`；GDB/MI 会话端到端仍属 G4B。
- 自研编译器未来在 SourceManager 中直接保存 UTF-8 逻辑路径，不依赖外部编译器暂存适配。

## 实施补正

- G4B 前复审发现相对 `-fdebug-prefix-map` 无法匹配 GCC 规范化后的绝对暂存源路径，导致 Debug EXE 仍含 `crystal-cpp-ide-*`。实现已改为传入绝对 ASCII 暂存源参数，并对 ASCII 绝对暂存源和目录同时建立映射；Compiler 测试检查产物字节，GDB 验收同时执行 `info sources` 并检查零暂存前缀。
