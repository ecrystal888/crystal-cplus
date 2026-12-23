# 开发说明

## 环境

开发环境位于 `O:\environment`：

- GCC 16.2.0 + MinGW-w64 14.0.0 UCRT/POSIX/SEH：`O:\environment\mingw64`
- CMake 4.5.2：`O:\environment\cmake`
- Ninja 1.13.2：`O:\environment\ninja`
- Git 2.56.1.windows.2：`O:\environment\git`
- GitHub CLI 2.108.0：`O:\environment\gh`

这些版本、官方来源和内容哈希记录在 `config/components.lock.json`。

## 进入开发环境

在 PowerShell 中执行：

```powershell
Set-ExecutionPolicy -Scope Process Bypass
. .\scripts\env.ps1
```

`Set-ExecutionPolicy` 只影响当前 PowerShell 进程。脚本只修改当前 PowerShell 会话，不写用户环境变量。可用以下环境变量覆盖默认目录：

- `REDPANDA_MINGW_ROOT`
- `REDPANDA_CMAKE_ROOT`
- `REDPANDA_NINJA_ROOT`

## 配置、构建和测试

```powershell
Set-ExecutionPolicy -Scope Process Bypass
. .\scripts\env.ps1
cmake --preset windows-x64-debug
cmake --build --preset windows-x64-debug
ctest --preset windows-x64-debug
```

Release：

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
ctest --preset windows-x64-release
```

## 命令行

```powershell
.\build\windows-x64-debug\redpanda-workbench.exe toolchain --root O:\environment\mingw64
.\build\windows-x64-debug\redpanda-workbench.exe toolchain --root O:\environment\mingw64 --json

.\build\windows-x64-debug\redpanda-workbench.exe build samples\hello.cpp `
  --output out\hello.exe --config release --compiler O:\environment\mingw64\bin\g++.exe

.\build\windows-x64-debug\redpanda-workbench.exe run out\hello.exe
```

编译器参数中的 `--` 之后内容会作为独立参数传递，不经过 shell 拼接。

## 最新组件检查

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\check-components.ps1
```

检查脚本只读取官方发布信息并展示当前/最新状态，不自动修改环境或清单。发现新版后按 `AGENTS.md` 进行升级、迁移、测试和清单更新。
