# ADR-0017：受保护临时目录与可信回退根

- 状态：Accepted
- 日期：2026-12-24
- 关联：ADR-0010、ADR-0015

## 背景

ADR-0015 允许在用户临时目录不是 ASCII 时回退到 `PUBLIC` 或 `ProgramData`。发行审查确认这些目录可能具有可继承的 `Everyone`/`Users` 权限，而且环境变量可被调用方修改。编译器与 GDB 暂存包含源码、可执行文件和 sidecar，不能放入无保护共享目录。

## 决定

1. 非 ASCII 用户临时目录优先通过 `GetShortPathNameW` 转换为 ASCII 8.3 路径，保留用户临时目录原有 ACL。
2. 无法生成 ASCII 短路径时，使用 `SHGetKnownFolderPath(FOLDERID_ProgramData)` 获取真实系统 Known Folder；不再信任 `PUBLIC` 或 `ProgramData` 环境变量指向的位置。
3. 每个暂存目录使用受保护 DACL，阻止父目录继承，只给目录所有者、SYSTEM 和管理员完全控制。
4. GDB adapter 复用 `crystal_platform` 的统一临时目录创建器，不再维护独立回退逻辑。
5. 回归测试通过 Windows ACL API 验证 DACL protected、ACE 数量固定，且不包含 `Everyone` 或 `Builtin Users`。

## 后果

- 中文用户目录下编译和调试保持可用，同时不会把源码或调试产物暴露给共享目录用户。
- 若既无 ASCII 短路径又无法访问 Known Folder 或创建受保护目录，操作明确失败，不降级到共享位置。
- 平台目标在 Windows 上链接 `advapi32`、`shell32` 和 `ole32`，封装在 `crystal_platform` 内。

## 复审条件

- 引入新的跨平台临时目录接口时，必须提供与受保护 DACL 等价的访问约束和跨用户测试。
- 引入持久变更序号或新的 Windows Known Folder 策略时重新评估回退顺序。
