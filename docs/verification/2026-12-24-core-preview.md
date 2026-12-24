# Crystal C++ IDE Core 0.4.0-preview 验证记录

- 日期：2026-12-24
- 环境：Windows x64；GCC/MinGW-w64 16.2.0 UCRT/POSIX/SEH；GDB 18.1；CMake 4.5.2；Ninja 1.13.2
- 范围：核心命令行预览、交互进程、中文临时目录和无生产入口的 GDB/MI adapter

## 交付结果

- 交互进程拆分 stdin/stdout/stderr 同步域，阻塞写不会阻止读、终止和进程树清理。
- 编译器为构建和链接提供独立 ASCII 暂存环境，不修改全局环境；中文 `TEMP/TMP` 可完成编译、链接和 GDB 调试。
- GDB adapter 支持独立 stdin、源码搜索路径、显式 runtime sidecar、总启动超时、命令 fail-closed、并发停止、会话历史上限和输出字节预算。
- 安装树携带 GPLv3、Qt 通知、nlohmann/json MIT、GCC Runtime Library Exception 3.1、SPDX 2.3 SBOM 和许可证索引。
- CPack External 生成固定时间戳、固定排序的 Windows ZIP 和 SHA-256 侧车文件。
- GitHub Actions checkout 固定到经过核验的完整提交；CI 构建两次并比较包哈希。

## 实际验证

```text
cmake --build --preset windows-x64-debug
ctest --test-dir build\windows-x64-debug -j 2 --output-on-failure
```

结果：15/15 通过，57.78 秒。

```text
cmake --build --preset windows-x64-release
ctest --test-dir build\windows-x64-release -j 2 --output-on-failure
```

结果：15/15 通过，48.50 秒。

定向回归覆盖：中文 `TEMP/TMP` 下编译与链接、交互管道 2 MiB stdin 背压、环境覆盖、并发停止、独立 stdin、源码搜索目录、DLL/资源 sidecar、超时终止、输出预算、会话裁剪、非法 MI 输入和 GDB Unicode 源身份。

组件更新回归离线覆盖候选准备、包哈希、候选清单、提升、未标记字段保护和错误哈希拒绝。项目增量回归会主动构造“旧索引时间戳等于当前目录时间戳但缺少新增头文件”的状态，Debug/Release 均确认重新编译和运行新值。

包验证执行了连续两次 CPack、ZIP 哈希比较和 `verify-release-package.ps1`；脚本验证许可证与 SBOM 所需文件、归档路径、文件大小/哈希、包校验和及 EXE `--version`。

## 发行边界

这是 Core technical preview，不是完整桌面 IDE：

- 仓库没有 Qt GUI，也没有从 CLI/GUI 到 `DebugPort` 的生产入口；
- 组件只提供自动检查和显式手动更新，不提供默认后台自动更新；
- Qt 不进入此包，正式 Qt 集成仍需记录官方源码包 SHA-256；
- 最终公开包仍需确认锁定 MinGW-w64 的完整运行库通知、配置生产签名并完成远端 Windows CI；
- 完整 IDE 的 `CR-IDE-001` 和 GUI 接线后的 `CR-DBG-001` 仍由独立纵向切片验收。
