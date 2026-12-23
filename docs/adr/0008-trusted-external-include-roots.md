# ADR-0008：受信任外部 Include 根

- 状态：Accepted
- 日期：2026-12-23
- 关联：ADR-0007（扩展外部头文件策略）、ADR-0006

## 决策

1. 受信任外部 include 根保存在 `ToolchainDefinition::trusted_include_directories` 和工具链注册表，不写入项目文件。项目文件仍只保存项目内相对路径。
2. `WorkbenchSession` 注册/更新工具链时把信任目录规范化为绝对路径并去重；CLI 支持重复 `--trusted-include DIR`。直接加载或写入注册表时拒绝相对受信任路径。
3. 项目构建通过 CompilerAdapter 自动把受信任目录加入 `-I`，并将其纳入目标签名；目录缺失返回 `toolchain_unavailable`，非 ASCII 信任路径返回 `unsupported`。
4. 依赖捕获先检查项目 containment，再检查受信任根 containment。受信任根内已引用头文件以规范化绝对 UTF-8 路径存入唯一 `dependencyFiles` 表并正常用时间戳/大小/内容哈希失效。
5. 受信任根之外的外部头文件仍返回 `path_escape`。系统头文件继续由 `-MMD` 排除并受工具链身份/版本签名约束。

## 边界

- 受信任 SDK 被视为外部只读依赖树；项目路径集合签名不递归扫描外部 SDK。已引用头文件的内容变化可检测，SDK 内新增但尚未被引用的候选文件需由 SDK 版本/工具链签名变化或手动重探触发。
- 信任来自工具链注册表的所有者配置；项目不能自行声明外部信任路径。
- 非 ASCII 外部 include 路径当前稳定拒绝，避免把 Windows 命令行编码假设引入依赖缓存。

## 后果

- 标准 SDK/第三方库可以通过显式信任参与增量构建，默认项目 containment 不放松。
- 信任列表变化会改变目标签名并触发重建；移除信任后旧外部依赖不会继续复用。
- 后续可增加 SDK 版本字段或外部根清单签名，在不扫描整棵 SDK 的前提下增强候选头文件失效。
