# Crystal C++ IDE R1 平台适配层验证

- 日期：2026-12-23
- Debug CTest：8/8 通过
- Release CTest：8/8 通过
- Release 两次清洁构建 SHA-256：`E39A9F7D2B5AB99C418155065325D9B54ED7A3AB8074953B39D460E91FF46457`

## 已收口能力

- 宽字符到 UTF-8：`path_codec`
- 安全随机字节与私有临时目录：`platform_win32`
- 文件身份与硬链接判定：`platform_win32`
- 原子文件替换：`platform_win32`
- 路径 containment 与重解析点检查：`platform_win32`
- 安全目录逐级创建：`platform_win32`
- 构建树联接扫描：`platform_win32`
- 跨进程文件锁：`platform_win32`
- Win32 进程、管道、Job Object 与句柄白名单：`process.cpp`

## 架构结果

- compiler、compiler_tasks、toolchain、toolchain_registry、project 和 CLI 均不包含 `<windows.h>`。
- 除生成 GUI 模板代码的字符串外，直接 Win32 API 仅出现在 `crystal_platform` 目标。
- `bcrypt` 由 platform 私有链接，不再传播给 compiler/project/CLI。
- architecture CTest 同时检查目标依赖方向和业务源码的 Win32 include 泄漏。
- 全部行为、安全、取消、项目与可复现测试保持通过。

## 剩余演进

- R2：继续拆 project build/state/security 与 CLI commands。
- R3：WorkbenchSession、统一 TaskScheduler/TaskEvent、ProjectBuildTask、stop_token 和稳定 ErrorCode。
- R4：Qt GUI 与 GDB/MI adapter；仍需项目/Qt 许可证确认。
