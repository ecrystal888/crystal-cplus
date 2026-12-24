# ADR-0019：可选 Qt 工作台纵向切片

- 状态：Accepted
- 日期：2026-12-24
- 关联：ADR-0005、ADR-0006、ADR-0009、ADR-0011、ADR-0012

## 背景

Core preview 已形成稳定的 ApplicationPort，但完整 IDE 仍缺少桌面入口。Qt
6.13.0 源码包还必须取得官方 SHA-256 后才能进入发行依赖；在此之前不能让
GUI 构建阻塞已经验证的 Core preview。

## 决定

1. 增加默认关闭的 CRYSTAL_BUILD_GUI 选项。默认 Core preset 不查找 Qt。
2. crystal_gui 只依赖 crystal_application_contracts、Qt6 Widgets 和 Qt6
   Concurrent。具体晶体应用和工具链注册表只由 crystal-cpp-ide-gui 可执行文件
   的 composition root 注入。
3. 首个窗口只承担打开 C/C++ 文件、读取预览、选择已配置工具链、后台探测、
   编译运行、实时输出、诊断跳转和取消任务。编辑器在切片中保持只读。
4. 工具链探测等阻塞动作使用 QtConcurrent 工作线程；任务事件和输出只由 UI
   线程定时拉取。窗口关闭依赖 ApplicationPort/TaskScheduler 生命周期完成取消与
   清理。
5. GUI 默认不安装到 Core preview；Qt 源码包 SHA-256、OFF 配置下的源码审查和
   ON 配置下的实际构建/运行测试全部完成后，才更新 CR-IDE-001 状态。

## 后果

- Core preview 的构建和发行门不受尚未取得 Qt 源码包的影响。
- Qt 源码到位前，GUI 代码不得被报告为已构建或已验收。
- 后续调试 UI 只能注入 DebugPort 契约，不能直接包含 GDB/MI adapter 或 process 实现。

## 复审条件

- 取得并校验 Qt 6.13.0 官方源码包后执行 CRYSTAL_BUILD_GUI=ON 构建。
- 增加 Qt offscreen 冒烟测试和真实 Windows 用户流程后重新评审 CR-IDE-001。
