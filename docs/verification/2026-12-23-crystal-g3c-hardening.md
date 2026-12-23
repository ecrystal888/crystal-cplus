# Crystal C++ IDE G3-C 正确性与边界硬化验证

- 日期：2026-12-23
- 对应复审：`docs/reviews/2026-12-23-g3-expert-acceptance-review.md`
- Debug CTest：7/7 通过
- Release CTest：7/7 通过
- Release 清洁重建两次 SHA-256：`5FD4F1C9CB1B85D65A61660C51E31633C72D59A82869D077B52CB11A27B24EB6`

## 关闭的 P0

- 目标签名包含按顺序的完整源文件集合；删除或重排源文件会改变签名并重新处理全部对象与链接。
- 源单元状态由仅 mtime 改为 `timestamp + size + contentHash`；内容变化即使时间戳恢复也重建。
- 项目源文件和包含目录进行项目根 containment 检查，并拒绝任一路径组件为重解析点。
- `.crystal-build/<config>/<target>/obj` 逐级安全创建；预置联接会使构建失败且外部目录无对象写入。
- clean 递归检查构建树中的联接/符号链接，发现即拒绝；测试链接本身不会被跟随删除。

## 关闭的 P1

- 项目构建和 clean 使用 `.crystal-build.lock` 跨进程共享锁；冲突构建返回 already in progress。
- 项目文件限制 1 MiB / JSON 深度 64；构建状态限制 16 MiB；超限状态按无效缓存触发保守重建。
- 头文件时间戳、读取和非重解析扫描错误不再静默跳过；扫描失败会终止项目构建。
- `TargetBuildResult` 保留编译和链接原始 stdout/stderr；CLI 在无结构化诊断时输出原始链接错误。

## 回归证据

项目测试新增并实际验证：

- 删除 `src/greeting.cpp` 后不再返回旧二进制成功，链接因 `undefined reference` 失败，原始错误可见。
- 修改 C 源码并恢复原时间戳后 rebuilt=1，运行输出为新内容。
- `src/link` 联接指向项目外时构建拒绝，错误包含 junction。
- `obj` 为预置联接时构建拒绝，外部目录没有 `unit-0.o`，clean 同样拒绝。
- 外部持有构建锁时 build 返回 already in progress。
- 1 MiB+1 项目文件、70 层 JSON 和 16 MiB+1 状态文件均按上限处理。
- 原有五模板、多单元构建、头文件内容签名、零编译增量和 clean 行为保持通过。

## 验收状态

G3-C 复审判定的 P0 和本批次承诺的 P1 已关闭，G3 核心可从 blocked 更新为 **verified-with-boundary**。

仍不进入 G4 的前置项：

- 非 ASCII 源文件名的 `__FILE__`/调试 SourceMap；
- Crystal 独立 PRD、需求追踪矩阵和远端 CI 首次运行；
- 最新稳定 Qt 6 与许可证决策；
- Unicode 项目 include 目录的完整编译适配。
