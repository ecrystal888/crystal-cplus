# Crystal C++ IDE G4B 就绪度专家复审报告

- 审查基线：`cc459f6`
- 团队方向：系统架构、质量/可靠性与产品/交付治理
- 审查对象：TaskScheduler、GUI application contracts、GDB SourceMap 验收与 G4B 进入条件

## 初始裁决

三位专家确认 G4A 文档和 SourceMap 验收已具备，但**初始基线不能直接进入 G4B 实现或验收**。核心架构方向正确，仍需先关闭任务生命周期、Debug 暂存路径和 GUI 端口边界问题。

## 问题与关闭证据

| 方向 | 初始问题 | 关闭结果 |
|---|---|---|
| 架构/质量 P1 | `TaskScheduler` 在活动/排队任务存在时析构，worker 线程内释放最后一个 State 并自 join，且未先取消任务 | **已关闭**：所有者线程 `shutdown()` 取消任务、清空队列、join worker；Work 和 ProjectBuild 回调不再强持有 State；待执行队列默认上限 1024；析构、pending 取消、过载拒绝和 0 值钳制回归通过 |
| 架构 P1 | pending 取消后仍可能发布 running 事件，`wait()` 需等 worker 弹出已取消任务 | **已关闭**：pending 取消立即发布 cancelled 完成事件并唤醒等待；worker 后到时不执行任务也不发 running；裁剪仅处理完成事件已发布的条目 |
| 质量 P1 | Debug EXE 仍含 `crystal-cpp-ide-*` 暂存路径，原 Compiler/GDB 验收存在读取失败和 `info source` 单数形式假阳性 | **已关闭**：编译器改用绝对 ASCII 暂存源/目录前缀映射；`read_file` 强制打开且非空；测试扫描 EXE 字节，GDB 脚本执行 `info sources` 并扫描输出，双重验证零暂存前缀 |
| 架构/产品 P1–P2 | `ApplicationPort` 用单一互斥量包住全部调用，同步工具链探测阻塞任务轮询；缺少实时输出与增量输入 | **已关闭**：ADR-0011 明确 UI/工作线程边界；端口只锁跟踪表；输出队列上限 4096 事件并计丢弃数；输入缓冲上限 1 MiB；实时输出、stderr、输入超限和真实取消通过回归 |
| 产品/质量 P2 | 自定义项目文件名被固定 `project.crystal.json` 覆盖；工具链参数/受信任目录无法清空；契约头仍暴露 GCC 解析声明 | **已关闭**：`open_project()` 返回会话保存的真实规范路径；更新 DTO 用 optional 区分不修改/清空；纯 `Diagnostic` 拆至 `diagnostic.hpp` |
| 架构/质量 P2 | 架构守卫仅搜索带引号的精确 include 和有限扩展名；待执行队列无上限 | **已关闭**：守卫使用正则覆盖尖括号/相对/空白 include，扫描全部契约头和更多扩展名；待执行队列满时拒绝并发布明确完成事件 |
| 质量/安全 P2 | GDB 暂存脚本假定 `%TEMP%` 为 ASCII，超时只杀 GDB；ADR-0010 对直接加载论证不完整 | **已关闭**：脚本按需使用 8.3 ASCII 短路径；超时使用进程树终止；ADR-0010 补充 CP936 两阶段证据并说明 staging 的跨代码页稳健性选择 |

## 验证证据

- 环境：Windows x64，GCC 16.2.0，MinGW-w64 14.0.0 UCRT/POSIX/SEH，CMake 4.5.2，Ninja 1.13.2，GDB 18.1。
- Debug CTest：13/13 通过。
- Release CTest：13/13 通过。
- Release 连续两次清洁构建 CLI SHA-256：`C00AC040574E34E216DE551C8239F39CAB0BB2302D6AE12564AC9D3A57CE9163`。
- 关键定向回归：`task`、`project`、`session`、`application`、`contract`、`architecture`、`gdb_sourcemap` 均通过。
- `ApplicationPort` 实时测试确认首块输出在程序结束前已进入队列；Compiler/GDB 测试确认产物与 `info sources` 不含 Crystal 暂存前缀。

## 最终裁决

**当前修复批次关闭全部已知 P0/P1，P2 架构与交付风险也已收口，允许进入 G4B 原型开发。**

G4B 首次引入 Qt 时按 ADR-0012 使用 Qt 6.13.0 源码构建路径，并记录源码包来源、SHA-256 和许可材料。GDB/MI 协议端口、依赖 DLL/资源文件暂存与调试会话清理仍需在 G4B 中实现和验收。

## 演进顺序

1. 按 ADR-0012 获取 Qt 6.13.0 源码、校验 SHA-256 与许可材料，并只放入忽略目录，不提交二进制品。
2. 已冻结独立 GDB/MI debug port（ADR-0013）；下一步实现 adapter、sidecar staging 与进程树清理。
3. 实现最小 Qt 工作台纵向切片：`ApplicationPort` 注入、后台管理调用工作线程、任务事件/输出轮询和错误跳转。
4. 接入 GDB/MI adapter，并完成中文路径、变量、单步、取消与无残留进程验收。
5. 继续治理 SBOM、第三方许可证索引、安装包合规和远端 CI。

## 保留边界

- 工具链管理 API 仍为同步调用，Qt 层必须使用工作线程。
- 任务输出队列满时丢弃最旧块，不向被构建/运行进程施加背压。
- 当前只完成 SourceMap 与契约验收，尚未实现 GUI、GDB/MI adapter 或 Qt 集成。
