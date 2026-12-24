# Crystal C++ IDE 2026-12-24 发行门整改验证

## 范围与环境

本记录覆盖 Core `0.4.0-preview` 的发行前整改、回归测试和剩余阻断项。

- 日期：2026-12-24
- 平台：Windows x64
- 工具链：GCC 16.2.0、MinGW-w64 14.0.0 UCRT/POSIX/SEH、CMake 4.5.2、Ninja 1.13.2
- 独立构建目录：`out/audit-root/build-debug2`、`out/audit-root/build-release`
- 自签预览运行：<https://github.com/ecrystal888/crystal-cplus/actions/runs/51594080486>
- 远端完整 CI：<https://github.com/ecrystal888/crystal-cplus/actions/runs/51592310946>

## 已完成的整改

1. 两个手工工作流的 `inputs.confirmation`、`inputs.version` 已通过 `env:`
   传入 PowerShell，并由 `$env:` 读取和校验；Checkout 不再持久化凭据。
   本地 `tools/test-workflow-safety.ps1` 验证工作流脚本中只允许环境变量映射
   出现 `${{ inputs.* }}`。
2. 交互进程背压测试不再把一次非阻塞空读取误判为读取完成。读取线程使用
   `wait_for_io()` 等待可读事件，并设置 5 秒读取上限和 6 秒主线程等待上限。
3. 新增 `parser-fuzz-probe` 与 `tools/run-parser-fuzz-smoke.ps1`，对项目 JSON、
   工具链注册表、通用 JSON 和 GDB/MI 解析执行 100 个隔离进程样本。每个样本
   受 1 MiB 文件、64 MiB 工作集和 2 秒超时限制；CTest 入口为
   `parser_fuzz_smoke`。
4. 一键自签预览脚本会先清理同类旧私钥证书，并在导出 PFX/根证书后立即从
   `Cert:\CurrentUser\My` 删除本次生成的私钥证书。新增
   `tools/cleanup-self-signed-preview.ps1` 用于只读报告剩余测试根并清理私钥库。
   本机原有 5 个自签预览私钥已全部清除，当前数量为 0。
5. 自签预览下载改为每次运行使用独立目录
   `out/self-signed-preview/download/<run-id>`，重复执行不会再因旧 ZIP 同名失败。
6. GUI 草稿及 Qt 依赖隔离已移动到独立分支
   `feat/optional-gui-preview`，主分支保持 Core CLI 可发布边界。

## 验证结果

- 本地 Debug：构建成功，CTest `16/16`，耗时 112.72 秒。
- 本地 Release：构建成功，`ctest -j 2` 为 `16/16`，耗时 59.73 秒。
- 背压回归：`workbench-tests.exe process` 连续执行 `100/100` 成功。
- 工作流输入安全脚本：本地修复后的两个工作流通过。
- 组件核验：`2026-12-24T13:29:32Z` 检查的 11 项组件均满足
  `latest-official-release`。
- 自签预览：GitHub 工作流全部成功；ZIP 大小 1,596,977 字节，SHA-256 为
  `aba910a130b5c44a909ed8399eb7834b9943aa80b5f1adc4b03044f81a2355a3`，
  与 `.sha256` 一致；EXE 为 Authenticode 签名，签名证书与包内根证书指纹一致，
  `crystal-cpp-ide.exe --version` 退出码 0。

## 剩余发行阻断

- 正式可信签名仍不可用：`release-public` 运行 `51577502503` 在 SignTool 阶段
  报 `No certificates were found that met all the given criteria`。必须使用
  Windows 信任 CA 颁发的 Code Signing 证书或云签名服务；自签预览不能替代。
- GitHub MCP 当前 OAuth 凭据没有 workflow 写入作用域，因此本地修复后的
  `.github/workflows/release-public.yml` 和 `self-signed-preview.yml` 尚未同步到
  远端 `main`。在正式发行前必须通过具备 workflow 作用域的凭据写入并复核远端
  文件；本地修复与安全检查脚本已经通过。
- 完整桌面 IDE 仍未达到发行门：Qt 6.13.0 官方源码 SHA-256、`CRYSTAL_BUILD_GUI=ON`
  实际构建、GUI 打包和用户流程验收未完成；GDB/MI 尚未接入生产入口，安装/卸载
  交付物也未验收。此前的自签包明确是 Core 命令行技术预览。
- 本机 Windows 信任库中仍有 2 个旧的测试根证书。它们没有对应本地私钥，会在
  30 天有效期后自动过期；删除信任根需要 Windows 交互确认，因此未在无人值守
  脚本中强制绕过。

结论：Core CLI 自签测试预览通过；公开正式发行和完整桌面 IDE 发行仍不放行。
