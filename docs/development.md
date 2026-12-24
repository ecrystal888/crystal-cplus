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

脚本会按清单校验 SHA-256 后安装 GCC/MinGW、CMake 和 Ninja，并核验锁定的父包捆绑版本与现有 Git 版本；不在构建期间自动下载，也不通过注册表或系统 PATH 安装 Git。Git 版本不一致时引导失败，需按手动更新流程放置清单指定版本。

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

检查脚本只读取官方发布信息并展示当前/最新、来源和检查时间，不自动修改环境或清单。`-Json` 输出可供自动化系统消费：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\check-components.ps1 -Json
```

## 手动组件更新

项目不启动后台自动下载，也不让默认构建自动覆盖工具环境。所有清单组件使用同一个显式更新入口；实际更新先进入 `out/component-updates/`，当前环境和活动清单保持不变。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\update-component.ps1 `
  -Name cmake `
  -Version 4.5.2 `
  -OfficialSource https://github.com/Kitware/CMake/releases/tag/v4.5.2 `
  -PackageSource https://cmake.org/files/v4.5/cmake-4.5.2-windows-x86_64.zip `
  -PackageSha256 146cb18047db605762c0ac1297fc52236d6d03ac0b866a40bbd680534d96d01d
```

命令下载并验证 SHA-256，生成带 `pending-validation` 标记的候选清单和包含旧版本、新版本、URL、哈希及本地包路径的 `update-record.json`。已有可信下载包时可增加 `-PackageFile <路径>`，更新器会复制到候选目录后按同一哈希校验。

默认要求版本与官方最新版检查一致，且来源主机必须已是该组件清单中的官方主机。只有兼容性或研究任务明确需要时才能使用 `-AllowNonLatest` 或 `-AllowCustomSource`。下载默认最多 2 GiB、总时限 10 分钟，并验证重定向终点；可用 `-MaxDownloadBytes` 调整上限。

随其他包捆绑的组件不单独下载。GCC 更新必须增加 `-IncludeBundled`，更新器会从已校验父包的 `mingw64/version_info.txt` 提取并证明 GDB、Make 和 MinGW-w64 的真实版本，再把这些条目与父包放入同一候选：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\update-component.ps1 `
  -Name gcc `
  -Version <官方最新归档版本> `
  -OfficialSource https://gcc.gnu.org/releases.html `
  -PackageSource <WinLibs 官方归档 URL> `
  -PackageSha256 <归档 SHA-256> `
  -IncludeBundled
```

单独修改捆绑组件的版本会被拒绝。`-BundledBy` 只允许修正既有捆绑关系和元数据，不能伪造新版本。Qt 或其他源码归档通过非捆绑形式更新，必须提供实际官方归档 URL 和 SHA-256，不能用仓库元数据的 SHA-1 代替内容哈希。

候选清单必须先在隔离环境验证：

```powershell
.\tools\bootstrap-environment.ps1 `
  -Manifest out\component-updates\<candidate>\components.lock.json `
  -InstallRoot O:\environment\candidate-<version>
```

将新环境的 `CRYSTAL_MINGW_ROOT`、`CRYSTAL_CMAKE_ROOT` 和 `CRYSTAL_NINJA_ROOT` 指向该隔离目录，运行 Debug/Release 全量 CTest 和相关验收。全部通过后才提升清单：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tools\update-component.ps1 `
  -Promote `
  -CandidateManifest out\component-updates\<candidate>\components.lock.json
```

提升操作只接受带 `pending-validation` 标记的组件，重新校验候选包哈希和父包版本证据，拒绝改动其他组件和缺少证据的条目，并以原子替换更新 `config/components.lock.json`。发现新版后仍按 `AGENTS.md` 完成迁移、测试和发布说明。
