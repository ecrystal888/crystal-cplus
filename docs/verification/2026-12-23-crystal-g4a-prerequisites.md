# Crystal C++ IDE 0.3.1：G4A 前置验证

- 日期：2026-12-23
- Debug CTest：7/7 通过
- Release CTest：7/7 通过
- Release 两次清洁构建 SHA-256：`7037FF153207F95C6613C6C387A287D569858E4B47B4EB2395FDFCCB2BEED28A`

## SourceMap

- 暂存源文件前置标准 `#line 1 "原始 Unicode 文件名"`。
- 编译器固定 `-finput-charset=UTF-8`。
- 调试物理路径使用无盘符 ASCII 相对参数和 `-fdebug-prefix-map`，不把 Crystal 暂存目录写入调试信息。
- 中文源文件名程序运行输出原始 `中文 调试.cpp`，不含 `crystal-cpp-ide-*`。
- Debug EXE 二进制扫描不含 Crystal 暂存目录字符串。
- 既有中文目录、自定义工作目录、本地头文件和诊断路径测试保持通过。

## 产品与治理

- `docs/prd/Crystal-Cpp-IDE-PRD.md` 成为 Crystal 独立产品需求源。
- `docs/prd/requirements-traceability.md` 建立需求—实现—测试证据链接。
- 外部 RedPanda 审查文档保留为历史基线，不再充当 Crystal 自身 PRD。
- 官方 Qt 最新系列/补丁核验为 Qt 6.13.0（2026-12-14 发布）。
- ADR-0005 已由仓库所有者确认并转为 Accepted：原创代码采用 GPL-3.0-or-later，Qt 动态或符合 GPLv3 的方式集成；版本基线由 ADR-0012 升级为 Qt 6.13.0。
- 顶层 `LICENSE` 保存 GNU 官方 GPL v3 文本（SHA-256 `3972DC9744F6499F0F9B2DBF76696F2AE7AD8AF9B23DDE66D6AF86C9DFB36986`），`NOTICE` 声明 `GPL-3.0-or-later` 与 Qt 发行义务。

## G4B 门禁

许可证、Qt 方案、GUI 专用 application contracts（ADR-0009）、终态任务历史保留策略和 GDB 栈帧 SourceMap 验收均已关闭，验证见 `2026-12-23-application-contracts.md`、`2026-12-23-architecture-r3-application.md` 和 `2026-12-23-gdb-sourcemap-acceptance.md`。Qt 官方最新版已核验为 6.13.0，包来源、元数据校验和工具链兼容策略见 ADR-0012；G4B 首次引入 Qt 时按该 ADR 记录源码包哈希与许可材料。当前仓库仍不包含 Qt 源码、二进制或 GUI 实现。
