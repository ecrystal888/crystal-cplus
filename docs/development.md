# 开发说明

## 环境

开发环境位于 `O:\environment`：

- GCC 16.2.0 + MinGW-w64 14.0.0 UCRT/POSIX/SEH：`O:\environment\mingw64`
- CMake 4.5.2：`O:\environment\cmake`
- Ninja 1.13.2：`O:\environment\ninja`
- Git 2.56.1.windows.2：`O:\environment\git`
- GitHub CLI 2.108.0：`O:\environment\gh`

这些版本、官方来源和内容哈希记录在 `config/components.lock.json`。

首次配置新机器时，可显式执行锁定版本引导脚本：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\bootstrap-environment.ps1 `
  -InstallRoot O:\environment `
  -DownloadRoot .\downloads
```

脚本会按清单校验 SHA-256 后安装 GCC/MinGW、CMake 和 Ninja，不在构建期间自动下载。

## 进入开发环境

在 PowerShell 中执行：

```powershell
Set-ExecutionPolicy -Scope Process Bypass
. .\scripts\env.ps1
```

`Set-ExecutionPolicy` 只影响当前 PowerShell 进程。脚本只修改当前 PowerShell 会话，不写用户环境变量。可用以下环境变量覆盖默认目录：

- `CRYSTAL_MINGW_ROOT`
- `CRYSTAL_CMAKE_ROOT`
- `CRYSTAL_NINJA_ROOT`
- `CRYSTAL_GIT_ROOT`
- `CRYSTAL_GH_ROOT`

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
.\build\windows-x64-debug\crystal-cpp-ide.exe toolchain --root O:\environment\mingw64
.\build\windows-x64-debug\crystal-cpp-ide.exe toolchain --root O:\environment\mingw64 --json

.\build\windows-x64-debug\crystal-cpp-ide.exe build samples\hello.cpp `
  --output out\hello.exe --config release --compiler O:\environment\mingw64\bin\g++.exe

.\build\windows-x64-debug\crystal-cpp-ide.exe run out\hello.exe

.\build\windows-x64-debug\crystal-cpp-ide.exe compile-run samples\hello.cpp `
  --output out\hello-atomic.exe --compiler O:\environment\mingw64\bin\g++.exe `
  --config release --run-arg Crystal
```

编译器参数中的 `--` 之后内容会作为独立参数传递，不经过 shell 拼接。

## 工具链注册表

```powershell
$config = '.crystal\toolchains.json'
.\build\windows-x64-debug\crystal-cpp-ide.exe toolchain add `
  --config $config --id bundled --name 'Bundled MinGW' `
  --root O:\environment\mingw64 --source bundled
.\build\windows-x64-debug\crystal-cpp-ide.exe toolchain list --config $config
.\build\windows-x64-debug\crystal-cpp-ide.exe toolchain discover --config $config
.\build\windows-x64-debug\crystal-cpp-ide.exe build samples\hello.cpp `
  --output out\registered.exe --toolchain-config $config --toolchain bundled `
  --config release
```

注册表区分 `bundled`、`user`、`discovered` 来源；发现项不能覆盖内置项，内置项只能停用不能删除。

## GDB SourceMap 验收

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\verify-gdb-sourcemap.ps1 `
  -CliPath .\build\windows-x64-debug\crystal-cpp-ide.exe `
  -CompilerPath O:\environment\mingw64\bin\g++.exe
```

脚本验证中文目录和中文源文件名下的 `break`、`bt`、源文件身份与编译目录，并按 ADR-0010 使用 ASCII 可执行暂存路径和 UTF-8 GDB 字符集。它也被注册为 CTest `gdb_sourcemap`。

## 项目构建

```powershell
.\.\build\windows-x64-debug\crystal-cpp-ide.exe project new `
  --template console-cpp --name Demo --root out\Demo
.\.\build\windows-x64-debug\crystal-cpp-ide.exe project build `
  out\Demo\project.crystal.json --toolchain-config $config `
  --toolchain bundled --config release
.\.\build\windows-x64-debug\crystal-cpp-ide.exe project list `
  out\Demo\project.crystal.json
.\.\build\windows-x64-debug\crystal-cpp-ide.exe project clean `
  out\Demo\project.crystal.json
```

项目中间文件位于项目根 `.crystal-build`。构建使用 `-MMD` 依赖内容、项目路径集合和目录级 path-index；修改工具链、编译集、宏、包含目录、源文件或已引用头文件会精确失效，新增/遮蔽候选文件触发保守失效；未变化时跳过单元和链接。

## Windows CI

`.github/workflows/ci.yml` 在 Windows runner 上执行锁定工具链引导、最新版检查、Debug/Release 构建与测试、Release 哈希复现、安装后 DLL 依赖检查和 Git 空白检查。

## 最新组件检查

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\check-components.ps1
```

检查脚本只读取官方发布信息并展示当前/最新状态，不自动修改环境或清单。发现新版后按 `AGENTS.md` 进行升级、迁移、测试和清单更新。
