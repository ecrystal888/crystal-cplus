# RedPanda Workbench

这是依据 [审查报告与系统架构](review-output/01-审查报告与系统架构.md)、[PRD](review-output/02-产品需求文档PRD.md) 和 [开发规则](AGENTS.md) 开始的本地实现。

当前纵向切片对应 PRD 的 FR-04 与 FR-05：

- 结构化探测 GCC/G++、GDB、Make、版本和目标架构；
- 不经过 shell，按参数列表启动编译器与用户程序；
- 独立捕获标准流，支持标准输入、超时、输出上限和进程树清理；
- 解析带 Windows 路径的 GCC 诊断并返回文件、行、列、级别和信息；
- 提供 `toolchain`、`build`、`run` CLI，支持 Debug/Release 的 C 与 C++ 单文件构建；
- 用真实 GCC 集成测试覆盖中文、空格路径和编译失败位置。

这是一条核心切片，不是桌面 GUI 的完成品。编辑器、项目模型、调试会话、问题集和发布包装将在后续 M1 切片接入同一核心服务。

开发命令见 [开发说明](docs/development.md)，首个边界决策见 [ADR-0001](docs/adr/0001-workbench-core-slice.md)，本次实际验证记录见 [核心切片验证](docs/verification/2026-12-23-core-slice.md)。

专家团队验收与演进路线见 [专家团队审查报告](docs/reviews/2026-12-23-expert-acceptance-review.md)。
