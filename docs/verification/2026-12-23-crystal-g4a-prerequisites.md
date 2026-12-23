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
- 官方 Qt 最新系列/补丁核验为 Qt 6.12.1。
- ADR-0005 记录 GPL-3.0-or-later 推荐方案和 Qt 许可义务，但保持 Proposed，等待所有者确认。

## G4B 门禁

代码和技术前置已完成；G4B 桌面/GDB 开发仍等待仓库所有者确认项目与 Qt 许可证。未确认前不添加顶层 LICENSE、不下载 Qt、不开始 GUI 发布构建。
