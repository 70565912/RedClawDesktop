# RedClawDesktop Agent Guide

## 动手前必读（2026-11-06）

任何 Agent（包括 Codex 和按需评审）在修改代码或流程之前，必须先读完并遵守这三份事实来源：

- [SPEC.md](SPEC.md) — 目标与验收
- [PROGRESS.md](PROGRESS.md) — 当前进度与下一步
- [DECISIONS.md](DECISIONS.md) — 已做决定

没读完这三份，不得改代码，也不得改流程。事实变了就回写这三份。`PROGRESS.md` 只保留日期和摘要，正文在它链接的 `docs/progress/` 记录里。不要另写平行的状态文档。`README.md` 仍是唯一入门入口。下文是既有工程约束；与这三份冲突时，以这三份为准。下文工程约束对所有阅读者生效。

1. **单一主力。** 同一时间只有一个主力，就是当前被指定完成本次任务的会话。该会话自己读三份事实文件、自己修改、自己验收、自己回写。不要把任务转交给其他助手名字，也不要等待另一个 Agent 接手。
2. **评审按需。** 需要评审时交给独立的只读子任务。评审子任务只找问题、不修改代码，依据 diff、上述三份文件和验收标准评审。主导开发的会话核实评审意见。
3. **三份根文件是事实来源。** 更新 `SPEC.md`、`PROGRESS.md`、`DECISIONS.md`。不要另起状态文档。
4. **验收尽量可脚本化、可复现。** 能写成命令或测试的就写成。没跑过的检查不算通过。
5. **可回滚与验收。** 可在当前分支（含 `main`）开发，分支及 Pull Request 不是强制入口。向 `main` 发布仍须满足 `DECISIONS.md` 的 D11 验收门禁，不另设 Ryan 的逐次批准门禁。
6. **范围外。** `WCT` 和 `image_linux_rfevm` 不在本仓库的工作范围内。
7. **优先免费真 P2P。** 先走同一 Wi-Fi 或同一虚拟局域网的直连。TURN 只作回退，且由用户自行提供。

子目录 `AGENTS.md` 只补充该目录的规则，不得违反本节和本文件的安全约束。

## 既有工程约束

本文件其余部分是仓库已有的实现、构建和安全约束。

## AGENTS.md Structure

```text
AGENTS.md                  # 仓库全局约束
.github/AGENTS.md          # GitHub workflow、prompt、instruction 约束
src/AGENTS.md              # C++/CMake 模块实现约束
tests/AGENTS.md            # CTest、单元测试、集成测试约束
docs/AGENTS.md             # 文档树、看板、交接规则
scripts/AGENTS.md          # PowerShell 运维脚本规则
installer/AGENTS.md        # Windows installer/WiX 规则
clients/AGENTS.md          # 移动端和便携客户端规则
```

## Project Snapshot

RedClawDesktop 是面向开发者远程接入自己开发机的 Windows-first 桌面产品。当前主线是 C++20 + CMake + VS2022 + vcpkg，辅以可选 Qt6 Widgets GUI、Windows service、PowerShell 运维脚本、WiX 安装器，以及 Android-first 便携客户端规划。

当前最高优先级（2026-05-10 起）：

- 先打通双机桌面画面传输显示闭环：Host 采集桌面画面，经过编码/传输，Controller 解码并显示可见画面。
- 验收入口必须是桌面 UI：本机机器码、对方机器码、等待/连接按钮、控制端画面播放区域。用户流程不得要求输入 IP 地址。
- 必须使用在线 rendezvous 信令和 ICE/STUN/TURN 内网穿透。直连 IP/TCP、文件信令、本地双进程 smoke 只作为诊断手段。
- 必须保留真实编解码链路。preview-only/RGB 包不能作为 P0 通过证据。
- 模块边界服务于这条纵向链路。允许为了端到端闭环同时修改 `net`、`capture`、`render`、`session`、`protocol`、`service`、`helper`、`ui` 等相关代码。
- 暂停追求过细的模块级测试矩阵。新增测试只覆盖当前闭环的关键风险和回归点。
- 区分“链路 smoke”和“真实采集 gate”：`--stream-smoke` 可用于验证传输/渲染，`--stream-require-capture` 必须用于确认 Host 真实桌面帧已进入链路。

核心原则：

- Direct-first: 优先 P2P 直连，中心化服务只作为可选路径或正式在线 rendezvous 信令路径。
- Security-by-default: 默认最小暴露面，高风险能力必须显式开启并 fail closed。
- Docs-as-runtime: 文档是执行协议。事实来源是根目录 `SPEC.md`、`PROGRESS.md`、`DECISIONS.md`。`docs/runtime/` 是长日志和模块账本，不另写平行状态。
- E2E-before-polish: 先拿到真实可运行链路，再补细节、清理和硬化。
- Performance-and-simplicity: 性能与简洁设计是全项目持续约束，不是 hardening 阶段才处理的收尾项。

## C/C++ 代码排版与注释

以下规范适用于本仓库新增和修改的手写 C/C++ 代码，包括头文件、实现、示例和测试。整理已有代码时，改动范围限于本次涉及的声明和逻辑。

- 使用四个空格缩进。每个枚举值独占一行，每个结构体或类的数据成员单独声明，相关字段相邻，不同用途的字段组用空行隔开。
- 简短函数签名可写在一行。长函数、回调声明和较长的调用在左括号后换行，每行一个参数，续行缩进四个空格。函数实现每行写一条语句，分支和循环体按层级展开。
- 接口声明为每个参数命名。名称应让调用者看出用途、单位和输入输出方向，例如 `timeout_ms`、`buffered_bytes`、`out_event`。相关的创建、使用、关闭和释放接口按生命周期就近排列。
- 使用说明放在对应声明上方。公开头文件开头说明适用场景和基本调用顺序；接口注释按实际需要说明初始化、参数单位、返回值及失败处理。涉及缓冲区、句柄或回调时，写明谁拥有资源、借用何时失效、回调在哪个线程执行，以及何时可以安全释放。
- 实现注释解释读者从代码中难以判断的原因，例如为什么要在销毁前排空回调。名称已表达清楚的操作无需逐行复述。修改接口行为时同步更新对应注释。

桌面端跨模块接口尤其要写清 Qt、工作线程和传输回调之间的数据生命周期。例如，帧回调若借用接收缓冲区，应说明渲染线程在回调返回后继续使用该帧需要持有哪种所有权。命名约定见 [C++ 编码规范](docs/setup/coding-conventions.md)。

## Performance and Simplicity Guardrails

- 禁止用重复分支、重复状态、重复协议层、长期并存的临时兼容路径或大段复制粘贴来“堆出”功能。新增实现前先确认现有抽象能否复用；替代路径达到兼容门槛后，应删除或明确限定旧路径，而不是无限叠加。
- 热路径（采集、编码、分片、传输、重组、解码、渲染、输入）必须优先减少整帧/整包复制、临时分配、锁竞争、轮询唤醒、同步磁盘 I/O 和无界队列。队列必须有容量上限，并为实时画面明确 latest-frame、drop/backpressure 语义。
- “硬件加速”“共享内存”“零拷贝”等结论必须以真实数据流为准。GPU -> CPU readback -> GPU upload 不能称为零拷贝；仅有硬件后端名称也不能替代阶段耗时、CPU/GPU、内存带宽和帧率证据。
- 性能优化不得默认牺牲画面尺寸、真实采集或编解码链路来掩盖瓶颈。继续保持 `stream_video_max_width=0` 的原生尺寸基线；弱网或诊断降档必须显式开启。
- 设计应保持最小充分复杂度。避免为假设中的未来需求提前引入多层抽象、缓存、线程或框架；优先选择可测量、可删除、边界清晰的最小实现。
- 不得继续扩大超大入口函数或集中式可变状态。涉及 `run_runtime_mode`、`launch_gui_shell` 等编排入口的新功能，应优先提取有明确所有权、生命周期和 typed contract 的组件，避免新增捕获大量引用的长 lambda 和跨线程共享布尔/计数器。
- 性能相关变更必须先记录基线，再给出同口径的前后对比；至少覆盖相关的 FPS/延迟/CPU/内存/复制或队列指标之一。无法运行实测时，必须明确标记为静态审计结论或待验证假设，不得声称性能已改善。
- 代码评审同时检查功能正确性、热路径成本和简洁性。若新增复杂度不能由当前验收目标、可复现性能数据或安全边界证明，应缩减设计。

## Mandatory Startup Flow

1. 先读 `README.md`，它是唯一强制入口。
2. 在任何代码或流程改动之前，必须读完并遵守根目录 `SPEC.md`、`PROGRESS.md`、`DECISIONS.md`。见上文「动手前必读」。
3. 按任务需要再读：
   - `docs/runtime/PROJECT_STATE.md`
   - `docs/runtime/MODULE_KANBAN.md`
   - `docs/runtime/MODULE_PLAYBOOKS/<module>.md`
   - `docs/runtime/AGENT_EXECUTION_PROTOCOL.md`
   - `docs/setup/coding-conventions.md`
4. 工作选择以这三份文件为准。`PROJECT_STATE.md` 里的优先队列只在与它们不冲突时使用。只有当用户明确给出 `module: Mxx`，才按模块任务选择。
5. 不要回滚用户已有改动。开始编辑前检查工作区状态，编辑范围必须和任务相关。

## 远程终端和远程 Agent

这是两条通道。远程终端不是远程 Agent，不要把远程 Agent 的回执约束套到远程终端上。

**远程终端**是已经连上的桌面会话里的对端 PowerShell，界面标题是「对端 PowerShell」。它用来在对端直接执行操作。本机 Agent 通过当前用户的命名管道 `RedClawDesktop.WorkspaceControl.v1` 调用已连接 Controller 的 `terminal.exec` 等操作，由这条终端在对端执行。按当次用户授权直接给出要执行的操作。不要改写成只问结果、不指定方法，也不要套用下面的远程 Agent 回执。接口和示例见 [本地工作台调用](docs/architecture/workspace-control-v1.md)。

**远程 Agent** 是对端机器上单独运行的 Agent。只有把任务交给那个 Agent 时，才读取并遵守 [remote-agent-result-contract](.agents/skills/remote-agent-result-contract/SKILL.md)。若技能未出现在选择器中，直接读取此仓库文件。控制端只约定目标、已授权范围和验收结果，不获取远端权限或进程等原始信息，不指定远端命令，也不接管执行。远端 Agent 自己选择方法，在本机判断权限并执行，只返回脱敏结果。缺少授权时在本机请求合法批准，不通过委托绕过限制。一个阶段受阻不得阻塞其他已授权且无依赖的阶段。远程终端处于连接状态，并不表示对端 Agent 正在执行这项任务。

替换正在提供会话的 Host 时，先完成新程序构建，并准备好不依赖该会话、失败时能拉起替换前程序的恢复任务。确认对端已经重新发布会话后，才结束旧进程。远程终端和工作台通道随该 Host 一起消失；只重启 Controller 不会让 Host 上线。`connected=false` 且 `remote_revision=0`、`fetch_hits=0` 表示 Host 没有发布会话。详见技能中的「替换正在提供会话的 Host」。

## Work Selection

- 当前默认不是“按模块扫 todo”，而是按双机桌面画面闭环优先队列推进。
- 首选能让链路更接近可见画面的任务：启动路径、信令/连接、捕获、编码、传输、解码、渲染、联调脚本、日志证据。
- 暂缓与闭环无直接关系的细分任务，例如大规模断言迁移、格式化基线、移动端、剪贴板/文件传输、长跑稳定性、过细的模块单测补全。
- 需要跨模块接口变化时，在 `docs/logs/DEVLOG.md` 记录接口变化摘要。
- 完成任务时更新：
  - `docs/runtime/MODULE_KANBAN.md` 的任务状态和模块 Updated 日期。
  - `docs/logs/DEVLOG.md` 的阶段级摘要，避免逐文件流水账。
- 需要交接时，按 `docs/agent-handoff/AGENT_HANDOFF_PROTOCOL.md` 追加 handoff block。

## Tech Stack Baseline

- Language: C++20。
- Compiler/build: MSVC via Visual Studio 2022, CMake >= 3.20。
- Dependency manager: vcpkg manifest mode, `vcpkg.json`, target triplet `x64-windows`。
- Main native deps: OpenSSL, boost-json, gtest, spdlog, fmt, libqrencode, ffmpeg, libdatachannel with `srtp`。
- GUI: optional Qt6 Widgets. CLI/runtime fallback must remain useful when Qt is unavailable.
- Tests: CTest targets under `tests/`, with unit and integration targets split by naming.
- Scripts: PowerShell with PSScriptAnalyzer settings in `PSScriptAnalyzerSettings.psd1`.
- Installer: WiX v4 scaffold under `installer/`.
- Portable client: Android-first, recommended Flutter. mac/web mini access are planning-only unless explicitly re-scoped.

## P2P SDK 路径

两台开发机使用同一布局。SDK 源码仓库是 `F:\RedClawP2P`。桌面工程不把源码树当作 CMake 包，只消费从该仓库安装出来的前缀。

- 安装前缀：`F:\RedClawP2P\out\install`。Debug 运行库在 `bin\Debug`，Release 运行库在 `bin`。
- 未跟踪的 `CMakeUserPresets.json` 里，`RedClawP2P_DIR` 指向 `F:/RedClawP2P/out/install/lib/cmake/RedClawP2P`。
- `REDCLAW_P2P_DOWNLOAD` 保持 `OFF`。版本锁仍是 [cmake/RedClawP2P.lock.cmake](cmake/RedClawP2P.lock.cmake) 里的 0.3.0。
- vcpkg 使用 `E:\SDK\vcpkg`。
- SDK 源码变化后，在 `F:\RedClawP2P` 把 Debug 和 Release 安装到同一个 `out\install`，再配置桌面工程。不要把 `RedClawDesktop\local` 下的旧 SDK 快照当作当前依赖。

安装命令和本机预设见 [本机配置](docs/setup/local-machine-config.md)。

## Build and Test Guardrails

Treat CMake configure/build as serialized in this workspace. Use one entrypoint at a time.

**Agent 强制规则：凡是需要编译主程序，必须使用 `.\build.ps1`，禁止直接调用裸 `cmake --build` 命令（测试目标除外）。**
直接调用 `cmake --build` 会跳过发布步骤，导致 `release\<Configuration>\` 目录里的二进制不是最新产物。

**标准本地开发工作流（构建 + 自动发布到 `release\<Configuration>\`）：**

```powershell
.\build.ps1                          # Debug 构建并发布到 release\Debug\
.\build.ps1 -Configuration Release   # Release 构建并发布到 release\Release\
.\build.ps1 -SkipConfigure           # 跳过 configure，重新编译并发布
.\build.ps1 -NoPublish               # 仅编译，不发布
```

`build.ps1` 等价于以下序列：
1. `cmake --preset vs2022-x64-local`（configure，除非 `-SkipConfigure`）
2. `cmake --build --preset debug-local`（或 `release-local`）
3. `publish.ps1 -Configuration <Config>`（复制产物 + windeployqt 到 `release\<Config>\`）

**例外：只运行测试目标时，允许直接调用 cmake 底层命令。**

```powershell
cmake --build --preset debug-local --target <focused_test_target>
```

如需手动补发布（例如仅运行了 cmake 底层命令后）：

```powershell
.\publish.ps1                        # 发布 Debug 到 release\Debug\
.\publish.ps1 -Configuration Release # 发布 Release 到 release\Release\
```

Run focused tests only when they directly cover touched code or the desktop-stream path:

```powershell
cmake --build --preset debug-local --target <focused_test_target>
ctest --test-dir build/vs2022-x64 -C Debug --output-on-failure -R "<focused_test_name>"
```

If using VS Code tasks, prefer the guarded wrapper:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/service/run-cmake-guarded.ps1 --build --preset debug-local --parallel 8
```

If configure/build reports active-operation or lock errors such as `another operation is already in progress`, `C1041`, `LNK1104`, or `MSB6003`, stop launching new builds and follow `docs/setup/cmake-tools-api-failure-troubleshooting.md`.

By default, compile the affected application and run only the tests that directly cover the change and its affected interfaces. A Debug build, candidate rollout, or PR does not require a full CTest sweep. Run a full sweep only when Ryan explicitly requests it or a separately agreed release acceptance requires it; record the actual focused scope and results.

For stream work, record both normal smoke evidence and strict capture evidence when possible. A run that only transmits synthetic preview frames is useful diagnostics, but it is not a real desktop proof.

## Local Files and Generated Artifacts

- Do not commit local machine paths or secrets.
- `CMakeUserPresets.json` is local-only. Use `CMakeUserPresets.example.json` as the template.
- `build/`, `vcpkg_installed/`, logs, temp files, `.env*`, and runtime signaling artifacts are generated/local.
- `runtime-signaling/` contains local signaling exchange artifacts unless a task explicitly says otherwise.
- Never print passphrases, tokens, private keys, fingerprints that are meant to remain private, or raw secret-bearing runtime configs in logs.

## Security and Runtime Rules

- Remote control and privileged input paths must fail closed on missing capability, lost lifecycle channel, invalid token, expired consent, or secure-desktop ambiguity.
- Keep Windows-specific code behind `_WIN32` and isolate platform code where practical.
- Prefer typed contracts and parser/validator functions over ad hoc string manipulation for protocol, config, and runtime profile data.
- 所有跨版本交换的线上协议和持久化协议，包括 DHT 信令、会话、媒体、控制、Agent 与 Debug Bridge，必须具备显式版本和能力协商，并在所有仍受支持的已发布版本之间保持前后兼容。新旧端必须按共同能力集互通，禁止把“相同 Git commit、相同程序版本或相同二进制”设为连接条件或产品验收前提。
- 协议演进应优先使用可选字段和增量能力；接收端必须容忍未知可选字段。确需不兼容语义时，必须引入新 schema、迁移路径和明确的 `protocol_version_incompatible` 诊断，不得以解析失败、无远端记录或无限等待代替版本错误，也不得静默降级安全门禁。
- 每次协议变更必须验证最新版本与仍受支持旧版本的双向混合版本连接、滚动升级和重连；同版本双端测试只能作为基线，不能替代兼容性门禁。
- Sealed-file signaling uses encrypted short text; external channels exchange ciphertext only. Shared passphrases must be treated as secrets.
- Structured logs and diagnostics must redact sensitive values.

## GitHub and Network Operations

- Announce GitHub-connected operations such as `git fetch`, `git pull`, `git push`, `gh`, or repository sync, then proceed within the authorized task scope without asking for per-operation confirmation.
- Do not create, rewrite, or force-push branches unless the user asked for that exact operation.
- 可按任务范围直接在当前分支工作及发布；向 `main` 发布（直接推送或合并）须满足 D11 验收门禁。禁止绕过权限或执行未经授权的破坏性 Git 操作。
- CI workflow edits must preserve the Windows/unit-test baseline unless the task explicitly changes the release gate.

## Completion Response Contract

When finishing a task, report:

- Completed task IDs, if any.
- Files changed.
- Checks run and result: at minimum build result; when possible include local loopback, dual-process, or dual-machine evidence such as logs, frame counters, screenshots, or observed controller display.
- Remaining risks or skipped validation.
- Next recommended task ID when it is useful.
