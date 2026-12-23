# ADR-0003：版本化项目模型与保守增量构建

- 状态：Accepted
- 日期：2026-12-23
- 关联：G3、FR-06

## 决策

- 项目文件使用 `schemaVersion` 为 1 的 `project.crystal.json`，只保存项目内相对路径。
- 项目模型描述目标类型、源文件、包含目录、预定义宏和输出名；构建目录不由项目文件任意外置。
- 构建中间目录固定在项目根 `.crystal-build/<configuration>/<target>`，clean 在确认非重解析点后只删除该目录。
- 目标支持 executable、gui_executable、static_library、shared_library；Windows 产物分别为 EXE、EXE、`lib*.a`、DLL。
- 每个源文件生成稳定编号对象；对象构建复用 `CompilerService` 和注册表中的编译集，链接复用 `ProcessRunner`。
- 增量状态记录源文件时间、目标配置签名和项目头文件集合的路径/数量/时间/内容 FNV-1a 签名。任一编译选项、工具链版本、源文件或头文件内容改变都触发保守重建。
- 对象生成、链接和状态保存失败均不将目标标记成功；项目构建不执行产物，运行由独立或原子 compile-run 任务负责。

## 后果

当前头文件失效检测是保守的全项目扫描，能避免快速写入造成 mtime 不变而漏建，但大型项目成本会随头文件总量增长。后续可在保持状态版本兼容的前提下替换为编译器依赖文件（`-MMD`）并按依赖图并行，不改变项目文件或上层任务接口。
