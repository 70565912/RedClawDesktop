[返回进度索引](../../PROGRESS.md)

## 2026-12-10 — Static picture keeps nominal quality without restoring 30 FPS

A long idle used to freeze whatever frame was encoded while the submission rate was already depressed. The frame-rate controller will not raise cadence unless the source is active, and a settled desktop stops encoding, so that soft picture stayed on screen.

The submission target stays at the reduced cadence. When the desktop is static, RTT is clear, playback is running, and the native send queue is empty, the Host requests one IDR if the held picture is below the nominal interactive-desktop bitrate. A live rate change and a one-second open buffer still left that QuickSync CBR IDR near 20 KB, one 30 FPS slice. QuickSync's one-frame clock is not used until that path is verified, so a settled refresh is a normal IDR. If a one-frame clock is already open, one flush is the whole wait; then the 30 FPS session is restored and the next frame is a normal IDR. A one-frame rate override is restored before its context is freed. Recovery IDRs are not deferred and do not take the still budget. The publish thread only stores a refresh ticket that carries the generation and the reason together. The encode thread is the one that turns that ticket into an encoder request. While the one-frame clock stays off, that request is a normal IDR. The 30-second send deadline applies only after a verified still budget is actually used. The held bitrate is recorded only when the Controller presents that exact keyframe in the same playback session and a non-zero matching capture generation. Other encoders keep the 30 FPS clock and raise the one-frame target. Live and ordinary recovery frames keep their shorter deadlines. After the IDR is submitted, the desktop returns to silence.

Motion scenes still have to show delivered playback before a cadence increase is confirmed. This change does not claim the 1 FPS to 12 FPS / 24 FPS timing gate. A refresh ticket publishes the generation and the reason together. Recovery replaces an outstanding quality repeat and uses the normal send deadline; only a quality frame that actually used a verified still budget takes the 30-second deadline. That budget stays off until a measured encoder and input path exists. A quality hold does not enter `kStaticPending`. A sharp result is recorded only after a matching presentation ack. Focused tests cover the still-bitrate helper, the refresh ticket, the send-deadline choice, the source-state hold, the exact presentation match, the rate-override release, and the rejected-payload IDR rearm.

### 第五轮整改

2026-12-10。Codex 第四轮与小码第五轮的意见与当时代码一致，按整改实施，没有保留异议。

- 发布线程只 CAS `stream_refresh_ticket`。它不再调用 `request_still_reference`，也不再写独立的代次镜像。
- 编码线程按票据调用 `request_still_reference` 或 `request_keyframe`。`still_budget_enabled` 仍为 false，所以当前请求都是普通 IDR。
- 恢复请求或 pacer 要求关键帧时，先丢弃队列中的可选画质帧，再判断能否接收新帧。
- 画质成功只在 `presented_keyframe_id` 等于候选帧、播放会话和修订一致、采集代次非零且相等时记录。
- 重新打开 QuickSync 时钟前，drain 把第一包交给调用方。关闭上下文时仍不保留包。临时时钟继续停用。

Windows Debug `redclaw_desktop` 通过 `build.ps1 -SkipConfigure -NoPublish`。`redclaw_capture_encoder_low_latency_profile_tests` 和六项 `redclaw_protocol*` 通过。`git diff --check` 通过。产物未发布，正在提供会话的 Host 未替换。双机静止画面和运动恢复门禁未复测。

对照第五轮意见再看当前代码，还有三处没有收干净，已继续改：

- Controller 周期 `ReceiverNetworkStats` 在播放身份仍有效时带上 `presented_keyframe_id` 和 `capture_generation`。这两项来自控制端界面已经呈现的那一帧。
- drain 保留关键帧，多张关键帧时保留最后一张，不再只留第一包。
- 恢复帧入队时，被挤掉的可选画质帧发出丢弃事件。主动让位同样发这个事件，并且不记成发送失败。回落到普通 IDR 的可选画质帧不再占用恢复槽，因此不会挡住下一张真正的恢复帧。

### 第六轮整改

2026-12-10。同意第六轮对 P2-3 和 P2-2 的判断。有一处没有照抄示例：预算关闭时的可选画质仍要能被恢复帧挤掉，所以它单独成为 `kEncodeOptionalQualityIdr`，而不是和 pacer 强制的恢复帧共用一个标签。

- 工作线程在第一次 `admit_encode` 时，若恢复票据未完成或 pacer 要求关键帧，先在同一把锁里丢掉待发的可选画质帧，再判断容量。已经开始发送的画质帧继续发完。
- 提交标签跟随这次编码决策。pacer 要求关键帧时，即使全局票据仍是画质，这一帧也不是可选画质。
- 候选帧、播放身份、采集代次和码率放在同一条记录里。确认时用 Host 当前采集代次对照提交时记下的代次；换代、换播放身份、丢弃和普通参考会清掉整条记录，包括已经记下的清晰结果。晚到的回调若发现记录已被替换，就不再写入。
- 关闭编码器时仍不保留包。重新打开时钟必须把最后一张关键帧交回调用方。`still_budget_enabled` 仍为 false。

Windows Debug `redclaw_desktop` 通过 `build.ps1 -SkipConfigure -NoPublish`。`redclaw_capture_encoder_low_latency_profile_tests` 和 `redclaw_media_pacer_wait_tests` 通过。产物未发布，正在提供会话的 Host 未替换。双机和运动恢复门禁未复测。

### 第七轮整改

2026-12-10，M06-T01。编码器按输出 PTS 回传对应输入的刷新票据、采集代次和区域身份。未知 PTS 的输出无法完成不相关的恢复票据。新的恢复票据在静止桌面仍可使用保留帧推进，旧的延迟 IDR 不会使新恢复提前完成。见 [编码提交记录](../../src/capture/src/submitted_encoder_frame.h) 和 [Host 输出关联](../../src/main.cpp)。

实际恢复 IDR 入队后，发送器唤醒在途的可选画质帧，在下一个分片边界让位，同时清掉待发的依赖帧。已交给传输的分片继续按原有反馈计入在途字节。模拟传输用例验证第一片发出后画质帧中止、传输重新可写后的恢复 IDR 实际发出，连续通过 10 次。见 [pacer 实现](../../src/net/src/desktop_media_send_pacer.cpp) 和 [回归用例](../../tests/net/media_pacer_wait_tests.cpp)。

画质候选和确认时使用采集代次、几何修订与播放身份。确认提交与采集几何切换在同一个 gate 下串行化，切换或丢弃清理过期记录。回归用例覆盖采集代次相同时切换区域、旧回执晚到的边界。见 [采集 gate](../../src/capture/include/redclaw/capture/capture_stream_gate.h) 和 [切区回归](../../tests/capture/capture_recovery_cursor_tests.cpp)。

Windows Debug `redclaw_desktop` 经 `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish` 构建通过。聚焦 CTest 6/6 通过，覆盖流适应、视频传输、采集恢复、编码配置、编码会话和 pacer。额外静止预算仍关闭。真实 QuickSync 驱动、混合版本和双机同会话恢复待验证。源码及测试差异通过 `git diff --check -- src tests`。

### 第三轮复审

2026-12-10，M06-T01。复审范围为工作区相对 `bd37971` 的静止 IDR 整改。审查时 `capture_module.cpp` 的 diff 目标为 `ed228aa`，`main.cpp` 为 `24b94ce`。**本地构建和聚焦测试通过，静止画质与恢复隔离暂不通过验收。**

#### 上轮问题核对

- QuickSync 的 1 FPS 临时编码器已从当前 Host 请求入口停用。静止画质刷新和恢复请求在 QuickSync 上都请求普通 IDR。临时路径也增加了一次排空和退出逻辑，`OutputNotReady` 保留待编码的采集序号。上轮的无限取包风险由当前入口规避，临时编码器的实机启用仍待验证。见 [Host 后端选择](../../src/main.cpp#L7259)、[排空及恢复](../../src/capture/src/capture_module.cpp#L2401) 和 [待取包处理](../../src/main.cpp#L7336)。
- 上下文释放后写入和普通编码包超限后漏请求 IDR 的修复仍在。普通超限包保留 IDR 恢复行为。见 [上下文清理](../../src/capture/src/capture_module.cpp#L3045) 和 [超限处理](../../src/capture/src/capture_module.cpp#L2736)。

#### 审核问题和整改意见

1. **[P2] 恢复 IDR 仍可能继承画质请求的状态。** Host 发布代次并唤醒编码线程后才标记它属于画质刷新，编码线程可能先按普通 IDR 消耗它。反过来，画质帧送入编码器失败或输出超限后会重新设置 `still_reference_requested_`，随后到达的 `request_keyframe()` 只设置另一个标志，下一张恢复 IDR 仍可能沿用静止预算。用一条带代次和原因的请求同时发布类型与代次，编码、重试和出包都继承对应请求，恢复请求可替换较早的画质请求。保留普通输出超限后的普通 IDR 请求。见 [Host 发布顺序](../../src/main.cpp#L9403)、[编码器请求状态](../../src/capture/src/capture_module.cpp#L2538) 和 [超限重试](../../src/capture/src/capture_module.cpp#L2736)。
2. **[P2] 恢复 IDR 仍可能使用静止帧的发送期限。** 发送队列目前根据非零 `keyframe_refresh_generation` 选择静止帧的最长 30 秒发送预算，普通恢复 IDR 也会带上该代次。已有画质请求处于 `kStaticPending` 时，Controller 的新恢复请求还可能被原来的重试合并条件吸收。保留代次用于关联结果，按明确的刷新原因选择发送期限。仍在等待发送的可选画质帧应让位于当前代次的恢复 IDR。见 [Controller 请求合并](../../src/main.cpp#L5267)、[提交的刷新代次](../../src/main.cpp#L7389) 和 [发送预算分类](../../src/net/src/desktop_media_send_pacer.cpp#L331)。
3. **[P2] 当前 Host 无法记录已完成的画质刷新。** `still_budget_applied` 的成功标记只来自 QuickSync 临时时钟，而正常 Host 入口已停用该路径。其他后端即使实际消耗了额外预算也无法确认，AMF 等未验证后端仍会进入预算覆盖。后续打开成功标记时，现有代码在帧入队就写入全局画质记录，队列丢弃帧、切屏或播放代次更新均可能使记录过期。按编码器、编解码格式和输入模式启用经过实测的预算。入队时记录候选帧，用当前播放及采集代次下匹配的呈现确认更新状态。丢弃、换源和会话切换时清理候选及失效记录，以同场景的呈现效果验收画质。见 [后端入口](../../src/main.cpp#L7262)、[预算成功标记](../../src/capture/src/capture_module.cpp#L2421) 和 [入队后的画质记录](../../src/main.cpp#L7425)。
4. **[P2] 恢复画质节流前须补齐源状态转换。** 当前逻辑先进入 `kStaticPending` 并清空参考帧，稍后跳过画质刷新时只把代次标记为完成。启用成功标记后，一旦命中节流且没有新帧，源状态会留下空的参考帧，显示确认和重试都无法推进。把节流判断移到请求发布和源状态切换之前。见 [节流处理](../../src/main.cpp#L6630)、[静止刷新入口](../../src/main.cpp#L9393) 和 [参考帧确认及重试](../../src/session/src/session_module.cpp#L141)。
5. **[P3] 无 FFmpeg 头文件的分支新增编译错误。** 本机 MSVC 语法检查确认两处新增 QuickSync 方法在条件编译块外引用 FFmpeg API 和 `context_`。基线同口径检查已有 `has_any_encoder_named` 和 `hardware_input_plan_` 错误，新版增加了这两处问题。把依赖 FFmpeg 的实现移入既有条件编译块，并单独修复该构建分支的基线错误。见 [新增方法](../../src/capture/src/capture_module.cpp#L1907) 和 [条件依赖](../../src/capture/CMakeLists.txt#L15)。

#### 验证及验收

- Windows Debug 主程序通过 `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish` 构建。三项聚焦 CTest 通过，分别为 `redclaw_capture_encoder_low_latency_profile_tests`、`redclaw_capture_encoder_execution_session_tests` 和 `redclaw_stream_adaptation_regression_tests`。`git diff --check` 通过。
- 自动化补齐两种请求交错顺序、普通恢复与可选画质的不同发送期限、丢弃或跨代次确认后清理候选帧，以及跳过画质刷新后源状态保持静止。启用 QuickSync 临时时钟前，用真实后端复测延迟出包、排空失败、恢复名义编码后的首帧 IDR。
- 双机在同一会话内复测静止时暂停后恢复、弱网丢包后恢复、切屏和恢复活动后的首帧呈现，确认远控无需重新点 Start。画质以同一场景的实际呈现验证。此前的运动恢复目标仍需独立实测，解除限速后 10 秒内实际呈现 12 FPS，30 秒内确认至少 24 FPS。本轮未操作或替换运行中的端点。

## 小码评审意见（2026-12-10）

- 评审范围：工作区相对 `bd37971` 的静止 IDR / 画质刷新整改；对照本文「第三轮复审」（Codex）与 `F:\RedClawDesktop\RedClawDesktop_静止IDR整改_审核报告_2026-12-10.md`（上一轮小码报告）。
- 分支 / HEAD：`cursor/cloud-agent-1796806557052-06f09` @ `bd37971`（无新提交）。未提交文件仍为文档 + `capture_module` / `main.cpp` / 聚焦测试等；相对上一轮继续增补了 Host 入口停用 QSV 临时时钟、有界排空、`OutputNotReady` 不提前消化采集序号等。
- 方式：静态对照当前源码。本次**未复跑**构建与 CTest；Codex 报告中的三项聚焦测试通过，此处仅作引用，不作独立确认。

### 结论

**暂不通过（与 Codex 第三轮结论一致：本地聚焦通过 ≠ 静止画质与恢复隔离验收通过）。**

上一轮小码报告中的 **P1 硬卡死**，在当前 Host 入口已被实质规避，残留临时时钟路径也改为「一次取包 + 一次排空 + 必恢复 30 FPS」，不再构成「只重复取包、恢复 IDR 完全进不去」的阻塞项。但仍有多条 **P2**（请求类型与代次竞态、恢复 IDR 误用 30 秒静帧发送期限、画质成功标记与呈现确认缺失、节流前进入 `kStaticPending`）以及 **P3**（无 FFmpeg 头文件分支的条件编译），静止画质闭环与恢复/画质隔离尚未验收通过。

| 目标 | 判断 |
|---|---|
| 恢复 IDR 可用性（当前 Host / QSV） | **基本可用（入口规避）**；临时时钟实机启用前不得再打开 QSV still 预算 |
| 静止画质 | **未闭环**；QSV 走普通 IDR，成功标记路径与呈现确认仍缺 |
| SPEC 运动恢复门禁（10s→12 / 30s→24 delivered） | **不变：部分能 / 未稳定证明**；本轮未触及恢复控制器，亦无新的物理复测 |

### 与 Codex 报告的异同

- **同意** Codex：上轮无限取包风险已由 Host 停用 QSV 临时时钟规避；上下文释放后写入、普通超限后必请求 IDR 仍在；五项待办（请求原子化、发送期限按原因分类、呈现确认记画质、先节流再进 pending、无 FFmpeg 条件编译）成立；验收应补交错请求、发送期限、候选帧清理与双机恢复。
- **相对上一轮小码报告的修正**：彼时判定 P1「仍存在（阻塞）」。对照**当前**代码，Host 对 `h264_qsv` / `hevc_qsv` / `av1_qsv` 将 `still_budget_enabled=false`（`main.cpp` 约 7259–7278），静止与恢复在 QSV 上均走普通 IDR；`pull_open_still_clock` / `next_still_clock_step`（`capture_module.cpp` 约 1454–1467、1907–1932、1971–1986、2406–2433）在残留路径上限制为一次 flush 后 `leave_still_clock`，并在恢复请求时放弃临时时钟。故将 P1 从「仍存在」改为 **「部分修复 / 入口规避」**，与 Codex「上轮问题核对」对齐。分歧原因是评审基线不同：上一轮看到的是仍会主动打开 1 FPS 时钟的版本。
- **补充**：`drain_encoder_before_close`（约 3236–3252）在 reopen 前仍直接 `av_packet_unref` 冲刷包，临时时钟若将来重新启用，仍须改为把包交给调用方或先取尽再释放。

### 逐项核对（当前代码）

| 项 | 判定 | 当前证据 |
|---|---|---|
| 原 P1：EAGAIN 只取包卡住编码 | **部分修复 / 入口规避** | Host 停用 QSV still 预算：`main.cpp` 7259–7278；有界步骤：`capture_module.cpp` 1454–1467、1907–1932、1971–1986、2406–2433；`leave_still_clock` 约 1935–1948 恢复后强制普通关键帧 |
| `OutputNotReady` 提前消化采集序号 | **已修复** | `main.cpp` 7336–7341：不再写入 `stream_last_encoded_capture_sequence` |
| 上轮① 释放后写入 | **已修复（静态）** | `release_rate_override` 于 reopen/stop 前：约 3045、3069、3117 |
| 上轮② 普通超限未请求 IDR | **已修复（静态）** | `rearm_after_rejected_payload`：约 1480–1484、2742–2743 |
| 恢复 IDR 误抬升静帧码率 | **已修复** | 仅 `kEncodeStillReference` 时 `update_rate_control`：`main.cpp` 7285–7298 |
| 1 FPS 打开失败仍带 `still_reference` | **已修复** | 失败时 `still_reference=false`：`capture_module.cpp` 2217–2220 |
| Codex P2-1：恢复继承画质请求状态 | **仍存在** | 先 `apply_source_activity_update` 再标 `stream_quality_still_generation`：`main.cpp` 9403–9408；失败重试 `rearm_unsent_keyframe(..., still_reference)`：约 2548–2554、2742–2743 |
| Codex P2-2：恢复 IDR 用 30s 静帧发送期限 | **仍存在** | `keyframe_refresh_generation != 0` 即当 still：`desktop_media_send_pacer.cpp` 331–375；提交端凡 `static_keyframe_refresh` 都带代次：`main.cpp` 7389–7391；Controller 合并：约 5267–5279 |
| Codex P2-3：无法可靠记录画质成功 / 入队即记 | **仍存在** | `still_budget_applied` 主要来自临时时钟交付：约 1982–1983、2421–2426；Host 已停用该路径；入队成功即写 held/sharp：`main.cpp` 7425–7436，非呈现确认 |
| Codex P2-4：先 pending 后节流 | **仍存在** | 心跳先 `on_keyframe_request`→`kStaticPending`：`main.cpp` 9393–9409；编码侧才跳过代次：6630–6639；`reference_retry_due` 要非零 reference：`session_module.cpp` 141–157、217–224 |
| Codex P3：无 FFmpeg 头文件编译 | **仍存在（静态同意）** | `pull_open_still_clock` / `leave_still_clock`（约 1907–1948）位于前一方法 `#endif`（1898）之后、`encode_bgra_frame` 内 `#if REDCLAW_CAPTURE_HAS_LIBAVCODEC`（1963）之前，直引 `avcodec_send_frame` / `AVERROR` / `context_`。本次未跑无 FFmpeg 配置编译 |
| `drain_encoder_before_close` 丢包 | **仍存在（残留）** | 约 3236–3252 |

### 整改与验收建议

1. **保持 QSV 临时时钟关闭**，直至真实后端验证「延迟出包 / 排空失败 / 恢复后首帧 IDR」。
2. **按 Codex**：原子化「代次 + 原因」请求；pacer 按原因选发送期限；呈现确认后再记画质；节流判断先于 `kStaticPending`；FFmpeg 依赖移入条件编译；drain 不丢包。
3. **自动化**：交错请求、恢复 vs 画质发送期限、入队后丢弃/跨代次清理、跳过刷新后源状态仍为 `kStatic`、`next_still_clock_step` 已有纯函数覆盖可保留并加集成用例。
4. **双机**：同会话静止暂停恢复、弱网丢包、切屏、活动后首帧，无需再点 Start。SPEC 运动门禁单独复测。

### 一句话

Codex 第三轮判断成立：P1 级卡死已在当前 Host 入口规避并加上有界排空，但恢复与画质隔离、画质记账、源状态机和条件编译仍未验收通过，故**暂不通过**；SPEC 运动恢复门禁判断不变。

## 第四轮复审（2026-12-10）

复审基线为 `bd37971`。受审工作区的 `main.cpp`、`capture_module.cpp` 和 `desktop_media_send_pacer.cpp` 分别为 `4ed75b0`、`0c2e166` 和 `1a9b510`。**结论暂不通过，共 1 项 P1、3 项 P2。** 新版已按画质标志区分发送期限，主要节流判断已移到进入 `kStaticPending` 之前。

### P1 — 画质请求可绕过后端预算停用开关

**触发顺序**

1. Host 发布可选画质请求，将票据及代次写入共享状态。发布线程在调用 `request_still_reference()` 前暂停。
2. 编码线程读到画质票据，因 `still_budget_enabled=false` 调用 `request_keyframe()`，清除静止预算标志。此时编码线程尚未从编码器读取请求标志。
3. 发布线程继续执行并调用 `request_still_reference()`，再次设置静止预算标志。编码器随后按静止预算处理这张帧。满足 CPU 像素输入等条件的 QuickSync 还可能进入当前禁止启用的 1 FPS 临时时钟。

**整改意见**　发布线程只提交带代次和原因的票据。由编码线程在提交具体帧时统一应用后端能力、请求原因和恢复优先级，再把确定的请求类型传给编码器。自动化固定上述交错顺序，确认预算停用时全程使用普通 IDR，QuickSync 保持名义编码时钟。[请求发布](../../src/main.cpp#L3638) · [编码预算决策](../../src/main.cpp#L7334) · [编码器取请求](../../src/capture/src/capture_module.cpp#L2210)

### P2-1 — 旧发布者可覆盖较新的恢复代次

**触发顺序**

1. 画质发布线程成功写入代次 `g` 的原子票据，在更新独立的 `stream_keyframe_refresh_request_generation` 前暂停。
2. 恢复发布线程写入代次 `g+1` 的恢复票据，并把独立代次更新为 `g+1`。
3. 画质发布线程恢复执行，将独立代次写回 `g`。票据仍是恢复请求 `g+1`，编码调度却读到 `g`。如果 `g` 已完成、pacer 未单独要求关键帧且桌面静止没有新采集帧，编码线程可能跳过待处理的恢复 IDR。

**整改意见**　删除独立的请求代次镜像。调度、编码和发送回执均使用同一张不可变的票据，将完成代次与实际提交的帧关联。用受控线程交错验证恢复票据仍是 `g+1`，无需新采集帧即可处理，旧帧的发送确认只能完成旧代次。[票据发布](../../src/main.cpp#L3638) · [调度读取](../../src/main.cpp#L6694) · [按帧记录代次](../../src/main.cpp#L7463)

### P2-2 — 当前 Controller 反馈无法确认画质候选帧

**触发顺序**

1. 启用画质预算并通过发送队列准入后，Host 记录候选帧 ID、播放会话和版本，以及非零的采集代次。
2. Controller 发出 `ReceiverNetworkStats`，其中有可显示关键帧 ID 和实际呈现帧 ID，采集代次仍为默认值。
3. Host 要求反馈的采集代次与候选匹配，因而无法确认这张帧。如果只补齐采集代次，目前的 `latest_displayable_keyframe_id >= candidate` 仍可能用稍后的关键帧误确认候选帧。

**整改意见**　让确认消息携带同一播放会话、播放版本和采集代次下、确已呈现的候选帧身份。用一个同步更新的候选记录关联提交、丢弃和确认，切屏、重连或普通帧替换时清除过期记录。覆盖候选帧从未呈现、后续 IDR 已呈现、跨代次反馈和候选帧正常呈现四种用例。[候选帧记录](../../src/main.cpp#L7505) · [Host 确认条件](../../src/main.cpp#L5210) · [Controller 反馈字段](../../src/main.cpp#L9258)

### P2-3 — 可选画质帧占满发送队列时，恢复帧无法及时取得容量

**触发顺序**

1. 可选画质帧进入 pacer 并占满待发帧数或字节预算。
2. Controller 随后请求恢复 IDR。Host 在编码前调用 `can_accept_frame()`，pacer 因队列已满返回等待容量，恢复帧无法预留编码槽。
3. 移除待发画质帧的代码位于 `submit_reserved()`，需要恢复帧已经取得容量并完成编码才能执行。画质帧因此继续占用恢复请求所需的空间。

**整改意见**　在恢复票据优先处理或申请编码容量时完成让位，先取消待发的可选画质帧及受影响的依赖帧，并发出对应丢弃事件，再给恢复 IDR 预留容量。分别传递可选刷新原因与实际预算结果，确保回落到普通 IDR 的可选刷新仍可以让位。验证队列满时无需等画质帧送完即可发送恢复 IDR，后续预测帧以恢复 IDR 为参考。[Host 编码准入](../../src/main.cpp#L6679) · [pacer 容量判断](../../src/net/src/desktop_media_send_pacer.cpp#L165) · [提交后清理](../../src/net/src/desktop_media_send_pacer.cpp#L1084)

本轮审查时 Windows Debug 主程序构建通过，聚焦 CTest 4/4 通过，`git diff --check` 通过。上述触发顺序来自代码审查，线程交错、画质呈现确认与双机恢复仍待专项验证。
## 小码评审意见（2026-12-10 第五轮）

评审基线：`bd37971` 工作区脏树（相对 HEAD 约 +1185/−52；含 `main.cpp`、`capture_module.*`、`desktop_media_send_pacer.cpp`、`video_frame_transport.h`、`encoder_low_latency_profile_tests.cpp` 与本进度文档）。对照文档内 Codex「第四轮复审」与上一节「小码评审意见（2026-12-10）」。方式：静态阅读当前源码与 `git diff`；**本次未复跑**构建、CTest 或双机验收。

### 结论

**暂不通过**（与 Codex 第四轮一致）。

| 维度 | 判断 |
|---|---|
| 恢复 IDR 可用性 | **有条件可用 / 仍有竞态**：Host 对 QSV 仍硬编码 `still_budget_enabled=false`（`main.cpp` 7337），编码侧多数走普通 IDR；但发布线程仍可对画质票据调用 `request_still_reference()`（3622–3651），与编码侧 `request_keyframe()`（7350–7351）交错后可短暂重开静止预算标志，甚至触达 QSV 1 FPS 临时时钟入口（`capture_module.cpp` 2210–2235）。独立代次镜像仍可回拨（见 P2-1），静止桌面无新采集帧时可能跳过待处理恢复。 |
| 静止画质 | **未真正交付**：预算入口关闭时，`quality_still_refresh` 要求 `still_budget_applied`（7468–7471），候选/呈现记账路径基本休眠；启用预算前必须先消掉 Codex P1/P2-1/P2-2/P2-3。 |
| SPEC 运动恢复门禁 | **本次未测**（未跑物理机/双机 12 FPS/10s 与 24 delivered/30s）。 |

### Codex 第四轮要点（核对后同意）

1. **P1** 发布线程 `request_still_reference()` 可绕过 Host「预算停用」：票据 CAS 成功后发布侧写静止标志（3640–3641），编码侧因 `still_budget_enabled=false` 调 `request_keyframe()` 清标志（7350–7351），两者无统一发生点。
2. **P2-1** `stream_keyframe_refresh_request_generation` 独立于打包票据（3639）；调度同时读镜像代次与票据（6696–6717），旧发布者可把镜像写回较小代次。
3. **P2-2** 画质成功依赖呈现确认，但条件为 `latest_displayable_keyframe_id >= candidate`，且允许 `candidate_capture_generation==0` 时忽略采集代次（5210–5223）；无法证明「就是该候选帧」。
4. **P2-3** 编码前 `can_accept_frame()`（6683–6685）在队列满时直接 return；让位逻辑在 `submit_reserved()`（1087–1096），恢复帧拿不到预留就永远到不了让位。

### 相对上一轮小码遗留项的落实

| 项 | 本轮判定 | 当前证据 |
|---|---|---|
| 原 P1 EAGAIN 只取包 | **部分修复 / 入口规避（不变）** | `still_budget_enabled=false`：7337；`pull_open_still_clock` 一次 flush：1911–1936 |
| 旧 P2-1 恢复继承画质状态 | **仍存在（演变为 Codex P1 + 编码标志竞态）** | 发布侧 `request_still_reference`：3640–3641；`request_keyframe` 清 still：2543–2547；编码取标志：2210–2211 |
| 旧 P2-2 恢复误用 30s 静帧期限 | **已修复** | 期限只看 `quality_still_refresh`：`desktop_media_send_pacer.cpp` 331、371–375；提交端仅当 QualityStill 票据且 `still_budget_applied`：7468–7471；`frame_uses_still_send_deadline` 单测存在 |
| 旧 P2-3 入队即记画质成功 | **部分修复** | 入队记候选（7514–7523），ack 后写 `stream_sharp_still_accepted_ms`（5218–5223）；确认条件仍过宽 → 见 Codex P2-2 |
| 旧 P2-4 先 pending 后节流 | **部分修复** | hold 时 `optional_quality_refresh_changes_source_state` 不进 pending（9486–9490）；首次 quality 仍 `on_keyframe_request`→pending 再 publish（9491–9504）。与 Codex「主要节流已前移」一致；首次确认参考进 pending 可接受，但应保证失败/跳过能回到 `kStatic` |
| Codex P3 无 FFmpeg 分支 | **已修复（静态）** | `pull_open_still_clock` / `leave_still_clock` 位于 `#if REDCLAW_CAPTURE_HAS_LIBAVCODEC`：1904–1954。**未跑**无头文件配置编译 |
| `drain_encoder_before_close` 丢包 | **仍存在** | 3259–3264 直接 `av_packet_unref` |
| OutputNotReady / 释放后写入 / 普通超限必 IDR / 恢复误抬码率 / 1FPS 打开失败清 still | **仍视为已修复** | 与上轮一致；本轮抽查未发现回退 |

### 新整改实际落地（相对第四轮小码之后）

- **有**：`EncoderRefreshTicket` / `publish_encoder_refresh_ticket` / `optional_quality_refresh_changes_source_state` / `frame_uses_still_send_deadline`（`capture_module.h`）；Host 打包票据 + 调度跳过 hold 中的可选画质（6696–6714）；pacer `quality_still_refresh` 期限与 recovery 置换（pacer 331+、1085–1096）；候选帧 + 呈现 ack 骨架；聚焦单测扩展票据纯函数。
- **声称但未闭环**：预算停用下发布侧仍写 `request_still_reference`；完成代次仍双轨（票据 + `stream_keyframe_refresh_request_generation`）；ack 无精确帧身份；恢复让位不在预留前。

### 与 Codex 的异同

- **同意** Codex 第四轮全部 P1/P2-1/P2-2/P2-3 及触发顺序；行号与当前代码一致（发布 3638–3648，编码决策 7333–7352，调度 6696–6717，ack 5210–5223，准入 6683，submit 让位 1087–1096）。
- **补充**：旧「30s 期限误用于恢复」与「无 FFmpeg 编译」在本基线已明显改善，不宜再按第三轮原文当作未动项；`drain` 与 QSV 入口规避仍是重新启用 still 预算的前置。
- **无原则分歧**。Codex 称本轮构建与 4/4 CTest 通过——此处仅引用，**未独立复跑**。

### 具体整改建议（可直接改）

#### 1. P1 — 发布线程禁止碰编码器请求标志

**文件**：`src/main.cpp` `publish_refresh`（约 3622–3651）；编码决策（约 7333–7352）。

**改法**：发布侧只 CAS 票据；**删除** 3640–3647 的 `request_still_reference` / 事后 `request_keyframe`。恢复路径若需唤醒编码器，仅保留 `reason==kRecovery` 时的 `request_keyframe()`（3625–3627），或一并改为「只投递票据，由编码线程统一 `request_*`」。

```cpp
// publish_refresh: CAS ticket only; do not call request_still_reference here.
if (stream_refresh_ticket.compare_exchange_weak(current, packed)) {
    stream_keyframe_refresh_request_generation.store(published.generation); // 见建议 2，最终应删除本行
    return published;
}
```

编码线程在 `resolve_settled_refresh_action` 之后唯一调用：

```cpp
if (refresh_action == SettledRefreshAction::kEncodeStillReference) {
    stream_encoder_session.request_still_reference();
} else if (refresh_action == SettledRefreshAction::kForceRecoveryKeyframe
           || refresh_action == SettledRefreshAction::kForceOrdinaryKeyframe) {
    stream_encoder_session.request_keyframe();
}
```

自动化：固定「发布 CAS 后暂停 → 编码读票并 request_keyframe → 发布再 request_still」旧序，断言 `still_budget_enabled=false` 时编码器从未以 `still_reference=true` 开 1 FPS。

#### 2. P2-1 — 删除独立代次镜像，调度只认票据

**文件**：`src/main.cpp`（3639、6696–6717、7465–7471 等所有 `stream_keyframe_refresh_request_generation` 读写）。

**改法**：

```cpp
// schedule:
const auto ticket = unpack_encoder_refresh_ticket(stream_refresh_ticket.load());
const auto completed = stream_keyframe_refresh_completed_generation.load();
const bool pending = ticket.generation > completed && ticket.reason != EncoderRefreshReason::kNone;
keyframe_refresh_generation = pending ? ticket.generation : 0;
static_keyframe_refresh = pacer_keyframe_required || pending;
// 可选画质跳过：ticket.reason==kQualityStill && sharp_still_hold_is_active(...) → CAS 完成代次到 ticket.generation
```

提交完成时用**本帧实际使用的** `keyframe_refresh_generation` 推进 `completed`，禁止用过期发布者回写。单测：交错 Quality(g) 与 Recovery(g+1)，断言调度始终看到 Recovery(g+1)。

#### 3. P2-2 — 精确候选身份确认

**文件**：`src/main.cpp` 候选记录（7505–7527）、ack（5210–5228）；Controller 反馈字段（约 9258 一带）。

**改法**：

```cpp
// ack: exact match only
if (candidate_frame != 0
    && control.playback_feedback_version == 1
    && control.presented_keyframe_id == candidate_frame  // 不要用 >=
    && control.playback_session == candidate_session
    && control.playback_revision == candidate_revision
    && control.capture_generation == candidate_capture_generation  // 禁止 generation==0 放行
    && candidate_capture_generation != 0) {
    // mark sharp / held
}
```

丢弃、切屏、普通 IDR 置换、跨代次反馈时清零候选。Controller 必须回传同一 `capture_generation` 与**已呈现**的关键帧 ID（若目前只有 `latest_displayable_keyframe_id`，需区分「可显示」与「已呈现候选」或改为精确等于）。

#### 4. P2-3 — 预留/调度前为恢复让位

**文件**：`src/net/src/desktop_media_send_pacer.cpp`（`can_accept_frame`/`admission`/`reserve_encode`/`submit_reserved`）；`src/main.cpp` 6683 前。

**改法**（思路）：

```cpp
// DesktopMediaSendPacer::prepare_for_recovery_or_admit():
// if pending recovery ticket / keyframe_required:
//   erase all pending frames with quality_still_refresh==true (recycle + drop event)
//   optionally drop non-recovery dependency tails
// then admission/reserve as today
```

Host：当票据为 `kRecovery` 或 `pacer_keyframe_required` 时先调 `discard_optional_quality_pending()`，再 `can_accept_frame()`。回落到普通 IDR 的「可选刷新」（`quality_still_refresh==false`）也应可被更高优先级恢复挤掉——按「原因 + 是否仍占 still 预算」分别标记，避免 Codex 说的「回落 IDR 无法让位」。

#### 5. 残留：drain 与重新启用预算的门禁

**文件**：`capture_module.cpp` `drain_encoder_before_close`（3249–3265）。

**改法**：drain 到调用方队列或在 reopen 前 `try_receive` 直至 EAGAIN/EOF 且把最后一包交给上层；禁止沉默 `av_packet_unref` 丢已编码 IDR。**在 P1–P2-3 与 drain 未验收前，保持 `still_budget_enabled=false`。**

#### 6. 验收清单（补测，本轮未跑）

1. 线程交错：画质发布 vs 编码 `request_keyframe`；旧发布者 vs 新恢复代次。  
2. 期限：恢复帧 deadline ≠ 30s still；仅 `quality_still_refresh` 走 still。  
3. 候选：未呈现 / 后续 IDR 已呈现 / 跨代次 / 精确呈现 四种。  
4. 队列满：恢复 IDR 在画质未发完时即可预留并置换。  
5. hold 跳过刷新后源状态保持 `kStatic`；首次 quality 失败能退出 `kStaticPending`。  
6. 无 FFmpeg 头文件配置编译；双机静止暂停恢复与 SPEC 运动门禁。

### 一句话

第四轮之后期限分类、pending 前 hold 节流、候选/ack 骨架和条件编译已落地，但 Codex 新列的发布侧静止标志竞态、代次镜像回拨、ack 身份不精确、恢复让位时机错误仍在，故**第五次仍暂不通过**；具体改法见上，优先打掉 P1 与 P2-1 后再考虑打开 still 预算。

## 第六轮复审（2026-12-10）

对照第五轮的 1 项 P1、3 项 P2 复审。基线为 `bd37971`，当前工作区的 `main.cpp`、`capture_module.cpp`、`desktop_media_send_pacer.cpp` 分别为 `44cbda7`、`ce04911`、`2ab73b4`。**P1 和 P2-1 已关闭，P2-2 部分关闭，P2-3 未关闭。整体验收暂不通过。**

### P1 — 发布线程绕过后端预算开关 · 已关闭

发布线程只对 `stream_refresh_ticket` 执行 CAS。它不再写编码器的静止标志。Host 对 `request_still_reference()` 的唯一调用位于编码线程的 `kEncodeStillReference` 分支。当前 `still_budget_enabled=false`，发布线程即使在编码线程选择普通 IDR 后继续执行，也无法把同一帧改成额外预算或触发 QuickSync 临时时钟。后续启用预算时，继续用线程交错用例锁定这个调用边界。见 [票据发布](../../src/main.cpp#L3623) 和 [编码线程的预算判断](../../src/main.cpp#L7337)。

### P2-1 — 旧发布者回写较新的恢复代次 · 已关闭

独立的 `stream_keyframe_refresh_request_generation` 已删除。发布者更换原子票据，调度从票据读取代次，发送完成按该帧携带的代次单调推进。画质发布者在成功写入 `g` 后暂停，恢复发布者写入 `g+1` 后，前者没有第二个写入点可以回拨。后续测试应补真实工作线程的交错和延迟出包，确认旧 IDR 的发送确认不会提前完成新票据。见 [编码调度](../../src/main.cpp#L6698)、[发送帧的代次](../../src/main.cpp#L7468) 和 [发送完成处理](../../src/main.cpp#L3779)。

### P2-2 — 候选画质帧的呈现确认 · 部分关闭

GUI 在实际绘制回调记录关键帧 ID，Controller 的周期反馈携带该 ID。Host 改用精确帧 ID，加上播放会话、播放版本和非零采集代次匹配。原先缺字段和 `>=` 误匹配的路径已修正。见 [GUI 绘制记录](../../src/ui/gui_shell.cpp#L3790)、[Controller 周期反馈](../../src/main.cpp#L9276) 和 [Host 精确匹配](../../src/main.cpp#L5198)。

**剩余触发顺序**

1. 画质候选帧入队，Host 依次写入帧 ID、播放身份、采集代次和码率。确认及丢弃回调分别读取这些原子字段，可能在新旧候选交替时读到不同帧的字段，或清除刚写入的新候选。
2. GUI 的采集代次取自最近收到的 `SourceActivity`，绘制回调没有携带本帧采集代次。若画面与源状态通知交错，有效呈现可能被盖上另一代次，Host 随后拒绝该反馈。
3. 切屏时如果旧候选仍在，旧代次反馈可能在新 IDR 入队前到达。当前确认只与旧候选比较，未复核 Host 当前采集代次，可能将旧画面登记为新的保留状态。后续普通 IDR 只清候选帧 ID，已确认的画质记录仍可能存留。

**整改建议**　把候选帧 ID、播放身份、采集代次及码率作为一条同步更新的记录。反馈使用实际呈现帧的采集代次，或由 Host 根据精确帧 ID 查回提交时绑定的代次，并校验当前采集和播放身份。候选确认、丢弃和切屏对同一记录操作，在画面换代或被普通帧替换时使旧记录失效。测试覆盖旧确认晚到、不同代次通知交错、丢弃与确认并发，以及新候选入队时旧回调到达。见 [候选写入](../../src/main.cpp#L7510)、[GUI 代次缓存](../../src/ui/gui_shell.cpp#L4400)、[GUI 反馈取值](../../src/ui/gui_shell.cpp#L2389) 和 [切屏后的普通参考帧处理](../../src/main.cpp#L7530)。

协议新增可选 Protobuf 字段 `presented_keyframe_id=101`。旧端缺省时为 0，当前 Host 不会把它当作画质确认。新版与仍受支持旧版的双向互通和重连仍待实测。见 [Protobuf 定义](../../src/protocol/schema/redclaw_wire.proto#L319)。

### P2-3 — 满队列时恢复 IDR 取得编码容量 · 未关闭

组件层已能在分配编码容量前移除待发画质帧及依赖帧，且回落到普通 IDR 的可选帧已经有独立标签。新增单测直接调用清理方法，验证队列释放。实际 Host 工作线程仍会在调用清理方法之前被容量判断挡住。见 [pacer 清理](../../src/net/src/desktop_media_send_pacer.cpp#L1069) 和 [满队列组件测试](../../tests/net/media_pacer_wait_tests.cpp#L140)。

**剩余触发顺序**

1. 待发队列被可选画质帧占满，恢复票据发布并唤醒编码线程。
2. 编码线程先调用 `admission()`，得到等待容量。空闲判断据此进入等待并跳过编码 tick。
3. `discard_optional_quality_pending()` 位于被跳过的 tick 内。画质帧因此继续占用队列，恢复 IDR 只能等容量变化。已开始发送的画质帧也已从待发队列移出，当前清理不会结束在途发送。
4. 若 pacer 自己要求关键帧而全局仍是画质票据，编码线程会选择恢复 IDR，但提交端仍按全局票据给帧打上可选画质标签。该帧可能失去恢复槽，还可能被后续让位逻辑丢弃。

**整改建议**　在工作线程第一次检查容量前处理恢复优先级，或由 pacer 提供带恢复原因的原子准入。恢复 IDR 的发送标签继承本帧实际编码决策。对已开始发送的画质帧，定义可中止的分片边界，并把依赖链切换到恢复 IDR。测试从 Host 工作线程入口触发满队列恢复，断言可选帧让位、恢复 IDR 实际发出，并覆盖 pacer 要求关键帧时全局仍保留画质票据的顺序。见 [工作线程首次准入及等待](../../src/main.cpp#L7693)、[tick 内清理](../../src/main.cpp#L6674)、[提交标签](../../src/main.cpp#L7471) 和 [pacer 不可行路径](../../src/net/src/desktop_media_send_pacer.cpp#L404)。

### 本轮验证

- Windows Debug 主程序通过 `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`。聚焦 CTest **6/6 通过**，覆盖静止预算策略、编码会话、流自适应、视频传输、pacer 等待和控制协议。
- 原文档第五轮验收清单保留了五处 Markdown 行尾硬换行，原工作区的全量 `git diff --check` 会报告这些位置。当前源码差异及本节新增内容另行检查。
- 本轮未执行混合版本或双机联调。实际呈现闭环和同一会话的恢复优先级仍待专项验证。
## 小码评审意见（2026-12-10 第六轮）

评审基线：`bd37971` 工作区脏树（相对 HEAD 约 +1627/−73；较第五轮新增 protocol / GUI / pacer 等待单测等）。对照文档「### 第五轮整改」与 Codex「## 第六轮复审（2026-12-10）」，以及上一节「小码评审意见（2026-12-10 第五轮）」。方式：静态阅读当前源码与 `git diff`；**本次未复跑**构建、CTest 或双机验收。Codex 称主程序构建与聚焦 CTest 6/6 通过——此处仅引用，不作独立确认。

### 结论

**暂不通过**（与 Codex 第六轮一致）。

| 维度 | 判断 |
|---|---|
| 恢复 IDR 可用性 | **仍有结构性阻塞**：组件层 `discard_optional_quality_pending` 已能腾队列，但 Host 工作线程在 encode tick **之前**用 `admission()` 判容量（`main.cpp` 7693–7717）；`host_stream_encode_wait` 在 `!capacity_available` 时直接长等（`session_module.cpp` 238–241），tick 内的让位（6674–6688）进不去。另：编码决策已是恢复，提交标签仍可能按全局画质票据打成 `optional_quality_refresh`（7471–7475），该帧既占不了恢复槽，还可能被后续让位丢掉。 |
| 静止画质 | **仍未真正交付**：`still_budget_enabled=false`（7340）保留正确；呈现匹配骨架已精确化，但候选记录非原子聚合、GUI 采集代次与绘制帧解耦，启用预算前会误确认/漏确认。 |
| SPEC 运动恢复门禁 | **本次未测**。 |

### Codex 第六轮要点（核对后同意）

1. **P1 已关闭**：`publish_refresh`（3623–3639）只 CAS `stream_refresh_ticket`，不再 `request_still_reference`；Host 唯一 `request_still_reference` 在编码侧 `kEncodeStillReference`（7351–7352）。
2. **P2-1 已关闭**：`stream_keyframe_refresh_request_generation` 已删除（全文 0 命中）；调度用 `scheduled_refresh_generation(ticket, completed)`（6698–6702）；发送完成按帧代次单调推进（3779–3787）。
3. **P2-2 部分关闭**：`quality_candidate_was_presented` 要求精确帧 ID + 非零且相等的 `capture_generation`（`capture_module.h`）；协议/GUI 已带 `presented_keyframe_id`。残留：多原子字段撕裂、GUI `observed_capture_generation` 来自 `SourceActivity` 而非绘制帧（`gui_shell.cpp` 2390、4400–4401）、切屏后普通参考只清 `candidate_frame_id`（7530–7531）不清 held/sharp。
4. **P2-3 未关闭**：工作线程首次 `admission()` 早于 tick 内 `discard_optional_quality_pending`；在途已出队的画质帧当前清理碰不到；提交标签与真实编码决策可能不一致。

### 相对第五轮遗留项的落实

| 项 | 本轮判定 | 当前证据 |
|---|---|---|
| P1 发布线程 `request_still_reference` | **已修复** | `publish_refresh` 3623–3639 仅 CAS；对比第五轮 3640–3641 已删除 |
| P2-1 独立代次镜像回拨 | **已修复** | 镜像符号 0 命中；调度 6698–6720 |
| P2-2 ack `>=` / generation==0 放行 | **部分修复** | 精确匹配 helper + Host 5198–5208；残留见上 |
| P2-3 预留前让位 | **部分修复 / Host 路径未闭环** | pacer API 1069–1077 + 单测 `DiscardBeforeAdmissionFreesTheQueue`；tick 内 6683–6688 在 worker 容量等待之后，满队列恢复仍可能进不了 tick |
| `drain_encoder_before_close` 丢包 | **部分修复** | 带 `salvage` 时保留最后一张关键帧（3254–3280，调用约 3149）；无 salvage 关闭路径仍丢包（约 3084）。临时时钟仍停用 |
| `still_budget_enabled=false` 门禁 | **保持** | 7340 |
| 旧 P2-2 三十秒期限误用 | **仍视为已修复** | 期限看 `quality_still_refresh`（pacer ~367+） |
| 无 FFmpeg 条件编译 | **仍视为已修复（静态）** | 第五轮后未发现回退；**未跑**无头编译 |

### 新整改实际落地（相对小码第五轮之后）

文档「### 第五轮整改」声称项与代码对照：

- **属实**：发布只 CAS；编码线程统一 `request_*`；`discard_optional_quality_pending`；精确 `presented_keyframe_id` 匹配；Controller 周期反馈携带呈现关键帧与 `capture_generation`（约 9276–9280）；drain salvage 保最后关键帧；`optional_quality_refresh` 与 `quality_still_refresh` 分离，回落普通 IDR 不占恢复槽（submit_reserved 1132–1142）。
- **未闭环**：Host 工作线程容量门禁顺序；提交标签继承全局票据而非本帧 `refresh_action`；候选多字段非单一记录；GUI 代次与帧绑定。

### 与 Codex 的异同

- **同意** Codex 第六轮全部判定与触发顺序；行号与当前代码一致（发布 3623、调度 6698、ack 5198、worker 准入 7693、tick 清理 6674/6684、提交标签 7471、pacer discard 1069）。
- **补充**：第五轮建议的「发布禁止碰编码器标志 / 删镜像 / 精确 ack 骨架 / drain salvage」大部分已落地，评审焦点应收缩到 **P2-3 工作线程顺序 + 提交标签** 与 **P2-2 记录原子性/代次来源**；不宜再把已关闭的 P1/P2-1 当未改项。
- **无原则分歧**。

### 具体整改建议（可直接改）

#### 1. P2-3 — 容量等待前先为恢复让位

**文件**：`src/main.cpp` 工作线程循环（约 7693–7719）；可选增强 `DesktopMediaSendPacer::admission` / 新 API。

**改法 A（最小侵入）** — 在第一次 `admission()` 前，若恢复票据未完成或 `keyframe_required`，先 discard：

```cpp
// before: const auto admission = stream_media_pacer.admission();
const auto ticket = unpack_encoder_refresh_ticket(stream_refresh_ticket.load());
const bool recovery_needs_capacity =
    stream_media_pacer.telemetry().keyframe_required
    || (ticket.reason == EncoderRefreshReason::kRecovery
        && ticket.generation > stream_keyframe_refresh_completed_generation.load());
if (recovery_needs_capacity) {
    stream_media_pacer.discard_optional_quality_pending();
}
const auto admission = stream_media_pacer.admission();
```

**改法 B（更稳）** — pacer 提供 `admission_for_encode(PreferRecovery)`：锁内先 `take_optional_quality_pending_locked()`，再 `admission_locked`，并 `notify_capacity`；Host 只调这一入口。

单测：不要只调 `discard` API；从「worker 先 admission 再决定是否 tick」的顺序断言——满队列 + 恢复票据时，第一次等待前队列已让位且随后 encode tick 可跑。

在途发送：短期可接受「已出队画质发完」；中期在分片边界定义 abort，并把依赖切到恢复 IDR（Codex 建议保留）。

#### 2. P2-3 / 标签 — 提交标签继承本帧编码决策

**文件**：`src/main.cpp` 约 7335–7355（记下 `refresh_action`），约 7466–7475（打标签）。

```cpp
// at encode decision:
const auto refresh_action = resolve_settled_refresh_action(...);
const bool encoded_as_optional_quality =
    refresh_action == SettledRefreshAction::kEncodeStillReference;
// ... encode ...
// at submit:
paced_frame.optional_quality_refresh = encoded_as_optional_quality;
paced_frame.quality_still_refresh =
    encoded_as_optional_quality && diagnostics.still_budget_applied;
// recovery_frame path already requires !optional_quality_refresh
```

禁止在 `pacer_keyframe_required` 已迫使 `kForceRecoveryKeyframe` 时，仍因全局 `kQualityStill` 票据打上 `optional_quality_refresh=true`。

#### 3. P2-2 — 单一候选记录 + 帧绑定代次

**文件**：`src/main.cpp` 候选写入/确认/丢弃（7510–7531、5198–5220、3793–3797）；`gui_shell.cpp` 绘制与反馈；必要时媒体帧携带 `capture_generation`。

```cpp
struct QualityCandidate {
    uint64_t frame_id = 0;
    uint64_t playback_session = 0;
    uint64_t playback_revision = 0;
    uint64_t capture_generation = 0;
    uint32_t bitrate_kbps = 0;
};
// 单原子 packed 或 mutex 保护整条记录；ack/drop/clear 读写同一快照
```

- 反馈优先：用呈现帧自身的 `capture_generation`；或 Host 只按 `presented_keyframe_id` 查提交时绑定的代次，并与**当前** Host 采集代次/播放身份交叉校验。
- 普通参考 / 切屏 / 丢弃：整条记录清零，并清 `stream_sharp_still_accepted_ms` / `stream_held_still_bitrate_kbps`（今日 7530–7531 只清 frame_id 不够）。
- 单测：旧确认晚到、代次交错、丢弃与确认并发、新候选写入时旧回调到达。

#### 4. drain 与预算门禁

- 保持 `still_budget_enabled=false`，直至 P2-3/P2-2 残留与 reopen/close drain 策略验收。
- 无 salvage 的 close 路径若仍可能丢掉已编码 IDR，启用临时时钟前必须与 reopen salvage 行为对齐或明确「close 允许丢、reopen 必须救」。

#### 5. 验收清单（本轮未跑）

1. Host 工作线程：满队列 + 恢复票据 → 第一次 `admission` 前已让位 → 恢复 IDR 发出。  
2. `pacer_keyframe_required` + 全局仍为 QualityStill 票据 → 提交帧 **不是** `optional_quality_refresh`。  
3. 呈现确认四用例 + 候选字段撕裂/并发。  
4. 新旧协议缺省 `presented_keyframe_id=0` 不会误确认。  
5. 双机静止暂停恢复；SPEC 运动门禁单独复测。

### 一句话

第五轮后 P1/P2-1 与精确呈现匹配骨架已关掉，但 Codex 指出的 **工作线程容量门禁早于让位** 与 **提交标签不跟编码决策** 仍卡住恢复路径，P2-2 记录原子性也未收完，故**第六次仍暂不通过**；优先改 worker 顺序与提交标签，再收候选记录，最后才考虑打开 still 预算。

## 小码评审意见（2026-12-10 第七轮）

评审基线：`bd37971` 工作区脏树（相对 HEAD 约 +2265/−130，含新文件 `src/capture/src/submitted_encoder_frame.h`）。对照文档顶部「### 第六轮整改」「### 第七轮整改」、Codex「## 第六轮复审」与上一节「小码评审意见（2026-12-10 第六轮）」。本轮文档中没有单独的 Codex 复审意见，因此以 Codex 的第七轮整改说明和当前代码为准。方式：静态阅读当前源码与差异，行号按当前文件核实。**本次未复跑**构建、CTest 或双机验收；Codex 称 Windows Debug `redclaw_desktop` 构建通过、聚焦 CTest 6/6 通过，此处仅引用。

### 结论

**代码层面，第六轮列出的阻塞项已闭环；仍暂不通过验收。** 原因有两个：一是第七轮新增的 PTS 关联在「未匹配输出」上会弹出队头挂起项，属于应修的防御缺陷（P2，触发条件较窄）；二是双机静止暂停后恢复和 SPEC 运动门禁都没有实测。

| 维度 | 判断 |
|---|---|
| 恢复 IDR 可用性 | **第六轮的结构性阻塞已关闭。** 工作线程首次准入改为 `admit_encode(recovery_needs_capacity)`，在同一把锁里先移除待发的可选画质帧，再判断容量（`main.cpp` 7755–7760，`desktop_media_send_pacer.cpp` 1100–1116）。提交标签跟随本帧编码决策（`main.cpp` 7419–7425、7531–7533）。恢复 IDR 入队会要求在途的可选画质帧在下一个分片边界停止（`desktop_media_send_pacer.cpp` 1191–1196、448–468）。**新风险：** `take_submitted_encoder_frame` 在输出 PTS 对不上任何挂起输入时，仍弹出队头并清空其 submission（`submitted_encoder_frame.h` 41–47），见下文 P2。 |
| 静止画质 | **确认结构已收拢，仍未实际交付。** 候选帧合并为一条 `QualityCandidateRecord`（`capture_module.h` 546–553），写入和确认都在 `with_picture(generation, geometry_revision)` 下进行（`main.cpp` 7554–7571、5225–5236）。`still_budget_enabled=false`（`main.cpp` 7366）保持正确。 |
| SPEC 运动恢复门禁 | **本次未测。** |

### Codex 第七轮整改说明逐项核对

1. **编码器按输出 PTS 回传输入的刷新票据、采集代次和区域身份** — **属实，未匹配分支没收干净。** 命中路径（`submitted_encoder_frame.h` 27–38）把该 PTS 对应输入的 submission 交回，并删掉它之前被编码器跳过的挂起项；对之前各项的 `force_keyframe` 做 OR，保留了 HEVC 强制 IDR 缺失的检查。未知或未命中的输出会清空 submission，Host 看到 `capture_generation==0` 时重新发布恢复票据并丢弃这包（`main.cpp` 7475–7479）；若已有更新的恢复票据未完成，更旧或非恢复的输出也会被丢弃（7484–7491）。方向正确。问题在于未命中时仍 `pop_front`。单测 `test_delayed_output_returns_its_original_refresh_ticket`（`encoder_low_latency_profile_tests.cpp` 392–435）验证了延迟命中和未识别 PTS 返回空票据，但**没有**检查未识别之后队列里剩下什么。
2. **恢复 IDR 入队后中止在途可选画质帧** — **属实。** 恢复帧入队时，若当前正在发送的是可选画质帧，就置 `cancel_active_optional_quality`，并清掉待发的可选画质帧及其后续依赖帧（1191–1196、170–202）。发送循环在每轮开头检查该标志并返回（448–468），等待条件也包含它（638）。已经交给传输的分片不回滚在途字节，仍按原有反馈释放，与说明一致。边界：容量判断通过后（586 行 break）到真正调用发送之间没有再查这个标志，所以取消到达时，当前这一片仍可能发出。影响只是多发一片画质数据，不阻塞恢复帧，记为观察项。
3. **画质候选和确认使用采集代次、几何修订与播放身份，确认与几何切换在同一 gate 下串行化** — **属实。** `CaptureStreamGate::with_picture` 在锁内同时校验采集代次和几何修订（`capture_stream_gate.h`）。确认时把候选快照与当前记录比较（`quality_candidate_snapshot_unchanged`，`capture_module.h` 605–614），切区或换代会清掉整条记录（`main.cpp` 6119、6314、6347）。
4. **构建、测试、预算** — 仅引用 Codex 的说法；`still_budget_enabled=false` 在代码中确认（7366）；双机未测。

### 相对第六轮遗留项的落实

| 项 | 本轮判定 | 当前证据 |
|---|---|---|
| P2-3 工作线程先判容量再让位 | **已修复** | `main.cpp` 7755–7760 调 `admit_encode`；`desktop_media_send_pacer.cpp` 1105–1108 同锁先移除可选画质帧再算容量 |
| P2-3 提交标签按全局画质票据 | **已修复** | `main.cpp` 7419–7425 按 `encoded_refresh_action` 写 `submission.refresh`；7531–7533 按 `output.refresh.reason` 打标签 |
| 在途可选画质帧无法中止 | **已修复**（边界见上文第 2 点观察项） | `desktop_media_send_pacer.cpp` 1191–1196、448–468 |
| P2-2 候选多原子字段撕裂 | **已修复** | 单一 `QualityCandidateRecord`，整条记录在 `stream_quality_record_mutex` 下读写 |
| P2-2 GUI 采集代次来自 SourceActivity | **确认路径已规避** | Host 用自己当前的采集代次 `stream_capture_gate.snapshot().generation` 做判断（`main.cpp` 5217–5223），不用反馈里的代次。GUI 仍把 `SourceActivity` 的代次写进反馈（`gui_shell.cpp` 2390、4400–4401），对当前确认无影响 |
| P2-2 切屏只清候选帧 ID | **已修复** | 切区、换代和非画质参考关键帧入队都会 `clear_quality_refresh_record()`（`main.cpp` 6119、6314、6347、7590） |
| drain 无 salvage 的关闭路径丢包 | **保持原状，已有注释说明** | `capture_module.cpp` 3069–3072：关闭时丢掉编码器内的包，重新打开时必须交回最后一张关键帧；临时时钟仍停用 |
| `still_budget_enabled=false` | **保持** | `main.cpp` 7366 |
| P1 / P2-1 | **仍关闭** | 未发现回退 |

### 新发现的问题

#### [P2] 未匹配的输出 PTS 会弹出队头挂起项，可能连带丢掉后面恢复帧的关联

**文件**：`src/capture/src/submitted_encoder_frame.h` 41–47；调用点 `capture_module.cpp` 2723–2724；Host 兜底 `main.cpp` 7475–7479。

```cpp
    auto unmatched = pending.front();
    if (has_packet_pts || pending.size() != 1) {
        // A missing PTS is unambiguous only with one outstanding input.
        unmatched.submission = {};
    }
    pending.pop_front();
    return unmatched;
```

**触发顺序**

1. 编码器延迟出包，`submitted_frames_` 里挂起两项：先画质 PTS=11，后恢复 PTS=12。
2. 来了一包带 PTS、但不等于任何挂起项的输出（例如 PTS=99）。循环没命中，走到 41 行：清空队头画质项的 submission，`pop_front` 把它弹出。恢复项 12 还在。
3. 随后画质帧真正的输出 PTS=11 到达。队头已经是恢复项 12，仍不命中，于是把**恢复项**弹出并清空。
4. 恢复帧 PTS=12 出包时队列已空，得到空 submission。Host 看到 `capture_generation==0`，丢弃这张已经编好的恢复 IDR，再发布一次恢复票据。

**前提与严重度**：这条链要求编码器吐出一包 PTS 对不上任何挂起输入，而且之后还会吐出被提前弹出的那一帧。当前配置是无 B 帧、低延迟，QSV 设了 `async_depth=1`（`capture_module.cpp` 1634–1637、2910–2911），所以多挂起和 PTS 不一致都不是常态。另一路是输出没有 PTS 且挂起多于一项：此时弹出队头符合先进先出，只是队头的关联被清空，不会错位到后面的项。因此这是防御性缺陷，不是第六轮那种恢复主路径上的结构性阻塞；但第七轮的契约就是「未知 PTS 的输出不能完成不相关的恢复票据」，这个分支应当做到不破坏其他挂起项。

#### [P3] `kInvalidate` 没有被处理

`decide_quality_candidate` 在播放身份或 Host 采集代次变化时返回 `kInvalidate`（`capture_module.h` 580–587），但 `main.cpp` 5224 只处理 `kConfirm`。这些切换点大多已经先调用 `clear_quality_refresh_record()`，而且确认本身还要经过 `with_picture` 和快照比较，所以不会误确认；残留的是一条过期候选继续占着记录，直到下一次清理或覆盖。

### 具体整改建议（可直接改）

#### 1. P2 — 未匹配的输出不要动挂起队列

```cpp
    if (has_packet_pts) {
        bool force_keyframe = false;
        for (auto frame = pending.begin(); frame != pending.end(); ++frame) {
            force_keyframe |= frame->force_keyframe;
            if (frame->pts == packet_pts) {
                auto matched = *frame;
                matched.force_keyframe = force_keyframe;
                pending.erase(pending.begin(), ++frame);
                return matched;
            }
        }
        // PTS 明确但不属于任何挂起输入：不归属任何票据，也不弹出任何挂起项。
        return {packet_pts, fallback_timestamp_ms};
    }
    // 没有 PTS 时，只有唯一挂起项才能归属；否则放弃归属，保留队列等后续带 PTS 的输出。
    if (pending.size() == 1) {
        auto only = pending.front();
        pending.pop_front();
        return only;
    }
    return {packet_pts, fallback_timestamp_ms};
```

注意一点：如果编码器从此不再给输出带 PTS，而挂起项一直多于一项，这些挂起项不会被弹出，队列会增长。可以给挂起队列设上限，超出时丢弃最旧的一项并记日志；或者确认各后端输出都带 PTS。补测：`pending={quality:11, recovery:12}`，先取 PTS=99，断言返回空 submission 且队列仍是两项；再取 PTS=12，断言拿回恢复票据 generation 8。再补一条没有 PTS 且挂起两项时队列不变。

#### 2. P3 — 处理 `kInvalidate`

```cpp
if (quality_decision.update == redclaw::capture::QualityCandidateUpdate::kInvalidate) {
    std::lock_guard lock(stream_quality_record_mutex);
    if (redclaw::capture::quality_candidate_snapshot_unchanged(
            quality_before.candidate, stream_quality_record.candidate)) {
        stream_quality_record.candidate = {};
    }
}
```

只清候选，不动已确认的清晰记录；后者仍由切区、换代时的 `clear_quality_refresh_record()` 负责。

#### 3. 预算门禁

在上面的 P2 修完并补测之前，继续保持 `still_budget_enabled=false`。

### 验收清单（本轮未跑）

1. 未匹配 PTS 和「无 PTS 且多挂起」都不弹出后续挂起项，后续恢复输出仍能拿回自己的票据。
2. 工作线程满队列加恢复票据：第一次 `admit_encode` 后即可编码，恢复帧不被标成 `optional_quality_refresh`。
3. 在途可选画质帧：首片之后中止，传输可写后恢复 IDR 发出。
4. 同代次切区：旧确认被 `with_picture` 拒绝，晚到确认不写入。
5. 新旧协议缺省 `presented_keyframe_id=0` 不确认画质。
6. 双机同一会话静止暂停后恢复；SPEC 运动门禁单独实测：解除限速后 10 秒内呈现 12 FPS，30 秒内确认至少 24 FPS。

### 一句话

第六轮指出的工作线程让位顺序、提交标签、候选整条记录和在途画质中止都已落地；第七轮按 PTS 关联输出与输入的方向正确，但未匹配输出仍会弹出队头挂起项，窄条件下可能丢掉已编好的恢复 IDR 的关联，加上双机和运动门禁未测，所以**第七次仍暂不通过**。先修 `take_submitted_encoder_frame` 的未匹配分支并补测，再考虑打开 still 预算。

## 第七轮审核复核及整改（2026-12-10）

同意 P2 和 P3 的判定。在途画质帧从下一分片边界让位。已被传输层接收的一片沿用现有在途字节和反馈处理。

- **P2 已整改。** 明确但未匹配的 PTS，以及有多个挂起输入时缺失的 PTS，均返回无归属的输出，保留全部挂起输入。只在无 PTS 且唯一挂起时按原规则归属。连续异常时最多保留 128 条输入记录，达到上限后释放当前编码器上下文，通过现有恢复路径重建编码器。这样后续输出不会依赖已经被单独移除的输入记录。见 [PTS 关联](../../src/capture/src/submitted_encoder_frame.h) 和 [上限处理](../../src/capture/src/capture_module.cpp#L1979)。
- **补充修复 Host 侧的票据升级。** 单修队列仍会让已经编好的恢复帧被淘汰。原路径遇到无归属输出就发布更新的恢复代次，后续正常出包会因原代次较旧而被丢弃。现在编码器返回同一采集和几何代次下仍等待输出的恢复票据。Host 只复用与该票据完全相同且尚未完成的当前请求，其余情况重新请求 IDR。见 [Host 的无归属输出处理](../../src/main.cpp#L7479)。
- **P3 已整改。** `kInvalidate` 在记录锁内清除仍与快照一致的候选。被后续帧替换的候选不会被旧回调清掉，已确认画质仍由现有的换代和画面替换逻辑失效。见 [候选失效处理](../../src/main.cpp#L5225)。

Windows Debug `redclaw_desktop` 通过 `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`，聚焦 CTest **6/6 通过**，源码与测试的差异检查通过。新增断言覆盖未知 PTS 及无 PTS 多挂起后两张真实输出仍保留原票据、同代次挂起恢复不会被升级、已完成或其他画面的票据需要重新请求，以及迟到的失效回调保留新候选。静止额外预算仍停用。真实 QuickSync、混合版本和双机同会话恢复尚待实测。见 [回归断言](../../tests/capture/encoder_low_latency_profile_tests.cpp#L348)。

## 小码评审意见（2026-12-11 第7轮整改审核）

评审基线：`cursor/cloud-agent-1796806557052-06f09` @ `bd37971`，工作区有未提交改动。本轮 23:54–23:55（北京时间）改动的文件是 `src/capture/src/submitted_encoder_frame.h`（未跟踪的新文件）、`src/capture/src/capture_module.cpp`、`src/main.cpp`、`src/capture/include/redclaw/capture/capture_module.h` 和 `tests/capture/encoder_low_latency_profile_tests.cpp`。pacer 文件最后修改于 22:14，本轮没有动。对照的是文档里的「## 第七轮审核复核及整改（2026-12-10）」（616–624 行）和上一节「小码评审意见（2026-12-10 第七轮）」（491–614 行）。方式：静态阅读当前源码，行号按当前文件核实。**本次未复跑**构建、CTest 或双机验收。

### 结论

**代码层面，上一轮的 P2 和 P3 都已按建议修好。但新增的 128 条上限有一个 P2 问题：达到上限时释放编码器上下文，走的是通用重启路径；如果当前是 HEVC，这条路径会把 HEVC 记成“打开失败”，本进程之后都改用 H.264。** 双机静止暂停后恢复、SPEC 运动门禁也都还没有实测，所以**仍暂不通过验收**。

| 维度 | 判断 |
|---|---|
| 输出与输入的 PTS 关联 | **上一轮 P2 已修复。** 明确但未匹配的 PTS，以及无 PTS 且挂起多于一项时，都返回空关联，不弹出任何挂起项（`submitted_encoder_frame.h` 28–48）。匹配路径保留了“更早的 `force_keyframe` 做 OR、擦除更早被跳过的输入”（29–36）。 |
| Host 无归属输出处理 | **补充修复成立，有一处观察项。** 编码器在输出无归属时返回同一采集代次、同一几何修订下仍挂起的恢复票据（`capture_module.cpp` 3766–3768、2566–2570；`submitted_encoder_frame.h` 50–63）。Host 只在当前票据与它完全相同时复用（`main.cpp` 7480–7487；`capture_module.h` 478–491）。 |
| 128 条上限 | **新 P2。** 上限判断本身安全，但它触发的重启会让 HEVC 降级（`capture_module.cpp` 1979–1987；`main.cpp` 7441–7451；`video_codec_negotiation.cpp` 78）。 |
| 画质候选失效 | **上一轮 P3 已修复。** `kInvalidate` 在记录锁内只清与快照一致的候选（`main.cpp` 5225–5228；`capture_module.h` 621–627）。 |
| 静止画质 / SPEC 运动恢复门禁 | `still_budget_enabled=false`（`main.cpp` 7371）保持正确。双机和运动门禁**本次未测**。 |

### Codex「第七轮审核复核及整改」逐项核对

1. **同意上一轮 P2、P3；在途画质帧从下一分片边界让位** — **属实。** pacer 本轮未改：恢复帧入队时置 `cancel_active_optional_quality`（`desktop_media_send_pacer.cpp` 1191–1196），发送循环每轮开头检查它（448–468）。上一轮的观察项仍在：容量判断通过后（586 行 break）到真正发送之间没有再查 cancel，可能多发一片已准入的画质分片。它不阻塞恢复。
2. **P2 已整改：未匹配输出保留全部挂起输入；128 条上限后释放上下文并重建** — **关联部分属实，上限部分引入新问题。** `take_submitted_encoder_frame`（`submitted_encoder_frame.h` 23–48）：有 PTS 时逐项查找，命中就返回该项，并删掉它及它之前的项；没命中落到 46–47，返回 `{packet_pts, fallback_timestamp_ms}`，submission 为空。无 PTS 时只有挂起恰好一项才归属（40–43），否则同样落到 47。128 条上限在 `encode_bgra_frame` 入口、`is_running()` 检查之后判断（`capture_module.cpp` 1979–1987），调用 `stop_runtime_context_only()`，该函数会清掉账本（3093），然后返回 `kEncodeFailed`。问题见下文新发现第 1 条。
3. **补充修复 Host 侧票据升级** — **属实。** `EncoderExecutionSession::encode_bgra_frame` 在编码成功且输出 submission 的 `capture_generation==0` 时，用**本次调用的输入 submission** 的采集代次和几何修订去查挂起账本（3766–3768）。采集代次从 1 开始递增（5882 等处 `++generation_counter_`），所以用 0 判断“无归属”不会误伤正常输出。`latest_pending_recovery_generation` 从队尾往前找，要求 `force_keyframe` 且 `refresh.reason==kRecovery`，并且采集代次和几何修订都相等（50–63）。Host 在 `output.capture_generation==0` 时调用 `publish_refresh(kRecovery, encoded_packet.pending_recovery_generation)`，然后 post `kKeyframe` 并返回，丢弃这包（7480–7487），也不会更新 `stream_last_encoded_capture_sequence`。复用条件（`capture_module.h` 483–488）：当前票据是恢复、尚未完成（`generation > completed_generation`）、并且 `current.generation == pending_recovery_generation`。所以“票据完全相同、未完成”这两点成立；采集代次和几何修订的一致性由编码器那一侧的查找保证。其余情况发布 `generation+1` 的新恢复票据。**边界：** 查找用的是本次输入的画面身份，不是那包无归属输出的身份。如果本次输入已经属于新画面，旧画面挂起的恢复不会被返回，Host 会发布新票据；旧画面的输出之后本来也会被 gate 拒绝（7490–7491），所以这个边界可以接受。另外，Host 提交时只有 `static_keyframe_refresh` 为真才给 submission 写刷新票据（`main.cpp` 7424–7430）。编码器内部因采集代次变化而强制的关键帧，其 submission 的 reason 是 `kNone`，不会被当作挂起的恢复返回。结果是多发一次新恢复请求，不会丢恢复。
4. **P3 已整改：`kInvalidate` 锁内清除仍一致的候选** — **属实。** `main.cpp` 5225–5228 只把 `stream_quality_record.candidate` 传给 `invalidate_quality_candidate_if_current`，不碰 `confirmed` 和 `sharp_accepted_ms`。快照比较包含 `geometry_revision`（`capture_module.h` 610–619），所以被后续帧替换的候选不会被旧回调清掉（测试 366–372、383–386）。锁顺序：这条路径只拿 `stream_quality_record_mutex`；其他地方的顺序是 gate → 记录锁（5230–5234），或 `callback_mutex` → 记录锁（5184、7565），没有反向加锁，不存在死锁环。
5. **构建、测试、预算** — 构建通过、聚焦 CTest 6/6 通过，这是**引用 Codex 说法，本轮未复跑**。`still_budget_enabled=false` 在 `main.cpp` 7371 得到确认。新增断言的有效性见下文“测试覆盖”。

### 相对上一轮遗留项的落实

| 项 | 本轮判定 | 当前证据 |
|---|---|---|
| P2 未匹配输出 PTS 弹出队头挂起项 | **已修复** | `submitted_encoder_frame.h` 28–48；测试 430–434、456–458 断言队列仍为 `{11, 12}`，462–464 断言之后两张真实输出拿回原票据 |
| P3 `kInvalidate` 未处理 | **已修复** | `main.cpp` 5225–5228 |
| 分片容量判断与发送之间未复查 cancel（观察项） | **保持原状** | `desktop_media_send_pacer.cpp` 586；pacer 本轮未改 |
| P1 发布线程预算开关、P2-1 代次镜像 | **仍关闭** | `main.cpp` 3623–3641 发布只做 CAS |
| P2-3 准入顺序 `admit_encode(recovery_preferred)` | **未回归** | `main.cpp` 7764–7769；`desktop_media_send_pacer.cpp` 1105–1108 同一把锁内先移除可选画质帧再算容量 |
| 提交标签跟随本帧编码决策 | **未回归** | `main.cpp` 7424–7430、7540–7541 |
| 在途可选画质分片边界中止 | **未回归** | `desktop_media_send_pacer.cpp` 1191–1196、448–468 |
| 候选记录几何围栏 | **未回归** | 候选写入在 `with_picture(output.capture_generation, output.geometry_revision)` 内（7563–7580）；确认同样在 `with_picture` 内（5230–5241）；换代、切区时 `clear_quality_refresh_record()`（6124、6319、6352） |
| `still_budget_enabled=false` | **保持** | `main.cpp` 7371 |

### 测试覆盖

- `test_delayed_output_returns_its_original_refresh_ticket`（`encoder_low_latency_profile_tests.cpp` 399–467）：覆盖了未知 PTS=99、无 PTS 且挂起两项时队列不变，之后 11、12 两张真实输出各自拿回票据 7、8；也覆盖了无 PTS 且只有一项时的归属（446、465–466）。断言有效。
- 同一测试 435–442、459–461 覆盖了票据复用：同画面挂起的恢复 8 被复用；已完成（completed=8）时发布 9；几何修订不同（`other_geometry==0`）时发布 9。这些是对纯函数的测试，没有覆盖 `EncoderExecutionSession` 包装层（3766–3768）和 Host 调用点（7483–7485）。
- `test_quality_candidate_record_rejects_a_stale_picture`（348–387）：覆盖了迟到的失效回调保留新候选、同一候选被清除。
- **没有覆盖**：128 条上限的触发和之后的重启路径；HEVC 是否被降级；匹配路径上 `force_keyframe` 的 OR（本轮没有改动这条路径，但它仍缺少断言）。

### 新发现的问题

#### [P2] 128 条上限触发后，HEVC 会话会被记成“打开失败”，本进程之后改用 H.264

**文件**：`src/capture/src/capture_module.cpp` 1979–1987、3087–3093；`src/main.cpp` 7441–7451；`src/protocol/src/video_codec_negotiation.cpp` 78、174–180。

```cpp
// capture_module.cpp 1979
if (submitted_frames_.size() >= detail::kMaxPendingEncoderSubmissions) {
    stop_runtime_context_only();          // 释放上下文，submitted_frames_.clear()（3093）
    return fail(EncoderExecutionFailureCategory::kEncodeFailed,
                "encoder submission tracking limit exceeded", error_detail);
}
// main.cpp 7441
const bool restart_encoder = redclaw::capture::encoder_execution_requires_restart(
    failure, stream_encoder_session.is_running());   // !running 为真
if (restart_encoder) {
    if (stream_encoder_codec == redclaw::capture::EncoderCodec::kHevc) {
        video_codec_negotiator.record_hevc_encoder_open_failure();   // 7446
```

`stop_runtime_context_only()` 释放 `context_`、`frame_`、`packet_`，于是 `is_running()`（2540–2542）为假，Host 判定需要重启。重启分支不区分失败原因，只要是 HEVC 就调用 `record_hevc_encoder_open_failure()`。这个标志在本进程内不会清除，`select` 之后一律返回 H.264（`video_codec_negotiation.cpp` 78）。账本超限只说明输出与输入的 PTS 对不上，不代表 HEVC 编码器打不开。结果是一次关联异常就让会话永久降级为 H.264。

触发前提：挂起账本累积到 128 条，也就是编码器连续不吐出能对上的输出。当前是无 B 帧、低延迟，QSV 设了 `async_depth=1`（2930、3185），正常情况下挂起只有零到两项，所以触发概率很低。但它是本轮新加的路径，而且后果是进程级的编码格式降级，建议在验收前修掉。

其他方面核对如下：
- **线程与锁**：编码只在 Host 工作线程调用（`main.cpp` 7431），账本没有跨线程访问。
- **恢复票据**：Host 重启分支会调用 `on_keyframe_request()` 并经 `apply_source_activity_update` 发布恢复（7453–7458），账本被清掉后仍会有新的恢复 IDR。
- **循环重建**：如果后端一直不给能对上的 PTS，每 128 次提交就会重建一次编码器。这是兜底行为，可以接受，但应该有日志或计数，便于发现。
- **入口位置**：上限判断在入口，早于本次取包。如果这时编码器里已经有可取的输出，也会被 `drain_encoder_before_close()` 丢掉（3092）。影响只是多一次 IDR。

#### [观察] Host 把“无归属输出”和“编码器成功但没有输出包”当成同一种情况

`main.cpp` 7480 只看 `output.capture_generation==0`。正常路径上 `copy_received_packet` 取出的包一定有数据。但 `send_result == AVERROR(EAGAIN)` 分支里，取到包之后重试送入失败、并且硬件回退重开了上下文时（`capture_module.cpp` 2356–2379，回退会清账本 3093），仍返回 `true`。如果那一包本身无归属，`encoded_packet.payload` 可能为空，Host 会把它当成无归属输出去发布或复用恢复票据。这只影响是否多一次恢复请求，不影响正确性，记为观察项。

#### [观察] `kInvalidate` 没有判断 `playback_feedback_version`

`decide_quality_candidate` 在播放身份不同就返回 `kInvalidate`（`capture_module.h` 585–591），不看反馈版本。`main.cpp` 5186–5194 的同类清理只在 `playback_feedback_version == 1` 时执行。旧版对端的统计里播放身份为 0，如果 Host 已记下候选，这条旧反馈会把候选清掉。候选只在 `playback_feedback_version == 1` 时写入（7567），而且 `still_budget_enabled=false`，所以目前没有实际影响。

### 具体整改建议（可直接改）

#### 1. P2 — 账本超限不要记成 HEVC 打开失败

方案 A（改动小）：在 Host 重启分支排除这类错误。

```cpp
// src/main.cpp 7444 附近
const bool tracking_limit_exceeded =
    encode_error == "encoder submission tracking limit exceeded";
if (restart_encoder) {
    if (stream_encoder_codec == redclaw::capture::EncoderCodec::kHevc
        && !tracking_limit_exceeded) {
        video_codec_negotiator.record_hevc_encoder_open_failure();
        ...
    }
    ...
}
```

方案 B（更清晰）：新增失败类别 `kSubmissionTrackingLimit`，`encoder_execution_requires_restart` 对它返回真（需要重建），但 HEVC 记录只针对 `kEncoderInitFailed` 和 `kForcedIdrUnavailable`。

另外建议在 1979 行附近给上限触发加一条计数或日志（例如 diagnostics 里加 `submission_tracking_limit_count`），便于在双机日志里确认它有没有发生过。

补测：在 `encoder_execution_session_tests.cpp` 里构造 128 条无法匹配的挂起输入，再调用一次编码，断言返回失败、编码器 `is_running()==false`；Host 侧断言 HEVC 协商快照的 `hevc_encoder_open_failed` 仍为假。

#### 2. 观察 — 无归属判断加上“有输出数据”

```cpp
if (output.capture_generation == 0 && !encoded_packet.payload.empty()) {
```

空输出按原有的“无输出”路径处理，不要发布恢复票据。

#### 3. 观察 — `kInvalidate` 的播放身份判断限定在反馈版本 1

```cpp
const bool playback_changed = playback_feedback_version == 1
    && (feedback_playback_session != candidate.playback_session
        || feedback_playback_revision != candidate.playback_revision);
```

补测：`playback_feedback_version=0`、反馈播放身份为 0、候选播放身份为 3 时，断言返回 `kNone`。

#### 4. 预算门禁

继续保持 `still_budget_enabled=false`，直到双机静止暂停后恢复实测通过。

### 验收清单（本轮未跑）

1. 未匹配 PTS、无 PTS 且多挂起时，挂起队列不变，之后的真实输出拿回各自票据（单测已覆盖纯函数）。
2. 128 条上限触发后编码器重建，HEVC 不被记为打开失败，恢复 IDR 仍能发出。
3. 无归属输出时，同画面挂起的恢复票据不被升级；已完成或其他画面的票据会重新请求（纯函数已覆盖，Host 调用点未覆盖）。
4. 迟到的 `kInvalidate` 不清除新候选，不清已确认的清晰记录。
5. 工作线程满队列加恢复票据：第一次 `admit_encode` 后即可编码；在途可选画质帧在分片边界让位。
6. 双机同一会话静止暂停后恢复；SPEC 运动门禁单独实测：解除限速后 10 秒内呈现 12 FPS，30 秒内确认至少 24 FPS。文档中没有这两项的实测记录。

### 一句话

上一轮的未匹配 PTS 弹出挂起项和 `kInvalidate` 未处理都已修好，Host 复用同画面挂起恢复票据的补充修复也成立；但新增的 128 条上限触发后会让 HEVC 被记成打开失败、本进程降级为 H.264，加上双机和运动门禁没有实测，所以**第 7 轮整改审核仍暂不通过**。先修上限触发后的 HEVC 降级并补测，再做双机实测。

## 第八轮审核复核及整改（2026-12-11）

复核对象是上节 2026-12-11 的小码报告。确认账本上限误触发 HEVC 降级，以及旧版播放反馈处理的问题。对空包观察的触发原因有一处不同判断，已由独立只读复核核对。

- **P2 已整改。** 原路径达到 128 条后释放编码器，Host 将其按 HEVC 失败处理并锁存 H.264 降级。新版用独立的 `kSubmissionTrackingLimit`，Host 仍重建编码器并请求恢复 IDR，按原协商继续尝试 HEVC。真实启动失败、强制 IDR 失败及原来需要降级的运行时故障仍走原路径。回归覆盖 127 条与 128 条的分类、同编码重建，以及原有降级分支。见 [上限处理](../../src/capture/src/capture_module.cpp#L1979)、[Host 恢复分支](../../src/main.cpp#L7437) 和 [重建策略测试](../../tests/capture/encoder_execution_session_tests.cpp#L370)。
- **空码流观察的分歧及处理。** `EAGAIN` 分支在尝试 CPU 回退前已把取到的包复制给调用者。回退只重开内部上下文，输出是否有数据取决于回退前取到的包。FFmpeg 的编码接收实现允许仅含附加数据的包，因此将判断放在取包后、PTS 匹配前。没有视频数据时返回 `OutputNotReady`，保留挂起输入，并沿用 Host 无输出处理。见 [取包后的回退](../../src/capture/src/capture_module.cpp#L2356) 和 [视频数据检查](../../src/capture/src/capture_module.cpp#L2738)。
- **旧版反馈观察已整改。** 只有版本 1 的反馈可以用播放会话和修订差异使候选失效。Host 自己观察到的采集代次变化仍可清理旧候选。回归使用全零播放身份的旧反馈，分别验证采集代次相同和变化的情况。见 [候选确认](../../src/capture/include/redclaw/capture/capture_module.h#L596) 和 [反馈回归](../../tests/capture/encoder_low_latency_profile_tests.cpp#L348)。

Windows Debug 主程序通过 `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`，聚焦 CTest **7/7 通过**，含编码会话、码率配置、采集恢复、流适应、视频传输、pacer 与视频编码协商。首次协商测试链接了比当前协议头更早的对象文件，按当前头文件重编后通过。源码与测试的差异检查通过。128 条后的真实驱动重建、额外静止预算、混合版本互通和双机同会话验收仍待验证。

## 小码评审意见（2026-12-11 第8轮整改审核）

评审基线：`cursor/cloud-agent-1796806557052-06f09` @ `bd37971`，工作区有未提交改动。本轮 11:48–11:49（北京时间）改动的文件是 `src/main.cpp`、`src/capture/src/capture_module.cpp`、`src/capture/src/submitted_encoder_frame.h`、`src/capture/include/redclaw/capture/capture_module.h`、`tests/capture/encoder_execution_session_tests.cpp` 和 `tests/capture/encoder_low_latency_profile_tests.cpp`。pacer 文件最后修改于 12 月 10 日 22:14，本轮没有动。进度文档 779 行，对照的是末尾的「## 第八轮审核复核及整改（2026-12-11）」（771–779 行）和上一节「小码评审意见（2026-12-11 第7轮整改审核）」（626–769 行）。方式：静态阅读当前源码，行号按当前文件核实。**本次未复跑**构建、CTest 或双机验收。

### 结论

**代码层面：上一轮的 P2（128 条上限触发后 HEVC 被记成打开失败）已按建议修好，两个观察项（空码流、旧版反馈）也已处理，没有发现新的 P1/P2/P3 问题。验收层面：仍暂不通过。** 双机静止暂停后恢复、SPEC 运动门禁都还没有实测记录，`MODULE_KANBAN.md` 104 行也写明双机恢复仍待完成。

| 维度 | 判断 |
|---|---|
| 128 条上限后的 HEVC 降级 | **上一轮 P2 已修复。** 上限返回独立的 `kSubmissionTrackingLimit`（`capture_module.cpp` 1979–1984）；Host 仍重建编码器，但只有 `encoder_execution_requires_codec_fallback` 为真时才记录 HEVC 失败（`main.cpp` 7442–7453）。 |
| 原有降级条件 | **未改变。** 新函数等于“原重启条件 且 不是 `kSubmissionTrackingLimit`”（`capture_module.h` 140–145），其余情况与原来一致。 |
| 空码流 | **上一轮观察项已处理。** 没有编码数据的包在 PTS 匹配前被丢弃，返回 `OutputNotReady`，挂起输入保留（`capture_module.cpp` 2743–2748）。 |
| 旧版播放反馈 | **上一轮观察项已修复。** 播放身份差异只在 `playback_feedback_version == 1` 时使候选失效（`capture_module.h` 596–598）。 |
| 静止画质 / SPEC 运动恢复门禁 | `still_budget_enabled=false`（`main.cpp` 7371）保持正确。双机和运动门禁**本次未测**。 |

### Codex「第八轮审核复核及整改」逐项核对

1. **复核对象与问题确认** — **属实。** 上一轮小码指出的 P2 和两个观察项都在 771–779 行的范围内处理。空包观察的触发原因，Codex 的判断与代码一致：`EAGAIN` 分支在 2346–2349 取包，如果取包结果是 `kPacketReady`，这一包已经有编码数据；之后 2364–2373 重试送入失败并回退时仍在 2377 返回 `true`，但返回的是回退前取到的那一包，不会因此变成空包。所以“空包来自回退”的说法不成立；真正需要防的是 FFmpeg 返回只有附加数据、没有编码数据的包，新检查正好针对这种情况。
2. **P2 已整改：独立 `kSubmissionTrackingLimit`，同编码重建，原有降级分支不变** — **属实。**
   - 分类：`encoder_submission_tracking_failure` 在挂起数达到 128 时返回 `kSubmissionTrackingLimit`，否则 `kNone`（`submitted_encoder_frame.h` 19–26）。`encode_bgra_frame` 入口在 `is_running()` 检查之后调用它，触发时 `stop_runtime_context_only()` 并返回这一类别（`capture_module.cpp` 1979–1984）。`stop_runtime_context_only()` 会清账本（3099）并释放上下文（3100–3112），所以之后 `is_running()`（2538–2544）为假。
   - 重启：`encoder_execution_requires_restart` 对 `kSubmissionTrackingLimit` 返回真（`capture_module.h` 131–137），Host 进入重启分支，调用 `stream_encoder_session.stop()`、`stream_encoder_started = false`、`on_keyframe_request()` 和 `apply_source_activity_update`（`main.cpp` 7453–7460），重建和恢复 IDR 请求都还在。
   - 降级：记录 HEVC 失败的条件多了 `encoder_execution_requires_codec_fallback(failure, encoder_running)`（`main.cpp` 7446–7448），该函数排除 `kSubmissionTrackingLimit`（`capture_module.h` 143–144）。
   - 原有条件：进入 `if (restart_encoder)` 时 restart 必为真，所以新条件等价于 `failure != kSubmissionTrackingLimit`。除上限外，原来会降级的情况（`kEncoderInitFailed`、`kForcedIdrUnavailable`，以及上下文已释放的其他运行时错误，例如 `kEncodeFailed` 且 `!running`）现在仍会降级；`kOutputNotReady` 且上下文仍在运行时仍不重启（7464–7469）。
   - 其他路径：`kSubmissionTrackingLimit` 只在 1984 行产生。`main.cpp` 7161 的 `record_hevc_encoder_open_failure()` 在编码器启动路径上（7107–7166：启动失败且当前选的是 HEVC 时，记录并改用 H.264 重试），与上限无关，不受本次改动影响。
   - 诊断：失败后 timeline 仍会记录 `desktop video encode failed: encoder submission tracking limit exceeded`（`main.cpp` 7471–7477），可以在日志里看到触发。上轮建议的独立计数没有加，记为可选改进。
3. **空码流：取包后、PTS 匹配前检查** — **属实。** `copy_received_packet` 在开头判断 `packet_->data == nullptr || packet_->size <= 0`，满足时 `av_packet_unref`，返回 `kNeedInput`，失败类别为 `kOutputNotReady`（`capture_module.cpp` 2743–2748），早于 `take_submitted_encoder_frame`（2749–2750），所以不消费任何挂起输入。
   - 覆盖所有出口：普通取包（2421、2430）、`EAGAIN` 重试前取包（2346）、静止时钟取包（1929、1937）都经 `try_receive_encoded_packet` 走到 `copy_received_packet`（2734）。关闭前的排空在调用 `copy_received_packet` 前已自行检查 `data` 和 `size`（3283–3287）。
   - 判断依据：FFmpeg 的附加数据存在 `side_data` 里，不算在 `size` 中，所以用 `size` 判断“有没有编码数据”是对的；不需要检查 NAL。
   - Host 处理：`kOutputNotReady` 且上下文仍在运行时，Host 不计入已编码序列，直接返回（`main.cpp` 7464–7469），不重启、不降级。
   - 因此上一轮建议在 Host 7482 加 `!encoded_packet.payload.empty()` 已不再必要：编码成功返回的包都经过 `copy_received_packet` 的检查，`payload` 不会为空。7482 仍只看 `capture_generation == 0`，这在当前实现下没有问题。
4. **旧版反馈：只有版本 1 能按播放身份使候选失效** — **属实。** `playback_changed` 要求 `playback_feedback_version == 1`（`capture_module.h` 596–598）。版本 0 且采集代次相同：`playback_changed` 为假，`capture_changed` 为假，返回 `kNone`。版本 0 且采集代次变化：`capture_changed` 为真（599–600），仍返回 `kInvalidate`。版本 1 的行为与原来相同。确认分支本来就要求版本 1（605），不受影响。`main.cpp` 5186–5201 的同类清理也只在版本 1 时执行，两处一致。
5. **构建与测试** — Windows Debug 主程序构建通过、聚焦 CTest 7/7 通过，这是**引用 Codex 说法，本轮未复跑**。Codex 自己也写明 128 条后的真实驱动重建、混合版本互通和双机同会话验收仍待验证（779 行）。

### 相对上一轮遗留项的落实

| 项 | 本轮判定 | 当前证据 |
|---|---|---|
| P2 128 条上限触发后 HEVC 被记成打开失败 | **已修复** | `capture_module.cpp` 1979–1984；`capture_module.h` 128、131–145；`main.cpp` 7442–7453 |
| 上限触发的计数或日志（上轮建议） | **部分落实** | 没有独立计数；失败信息经 timeline 输出（`main.cpp` 7474–7477） |
| 观察：Host 无归属判断未排除空 payload | **已在编码器侧处理** | `capture_module.cpp` 2743–2748；Host 7482 未改，当前不需要 |
| 观察：`kInvalidate` 不看反馈版本 | **已修复** | `capture_module.h` 596–598；测试 365–366、382–385 |
| 观察：分片容量判断与发送之间未复查 cancel | **保持原状** | `desktop_media_send_pacer.cpp` 586；pacer 本轮未改 |
| 未匹配 PTS、无 PTS 且多挂起时保留挂起项 | **未回归** | `submitted_encoder_frame.h` 35–54；测试 433–437、459–461 |
| Host 复用同画面挂起恢复票据 | **未回归** | `capture_module.cpp` 3772–3774、2564–2568；`main.cpp` 7482–7489；`capture_module.h` 489–502 |
| P1 发布线程预算开关、P2-1 代次镜像 | **仍关闭** | `main.cpp` 3623–3641 发布只做 CAS |
| P2-3 准入顺序 `admit_encode(recovery_preferred)` | **未回归** | `main.cpp` 7766–7771；`desktop_media_send_pacer.cpp` 1105–1108 |
| 提交标签跟随本帧编码决策 | **未回归** | `main.cpp` 7425–7429 |
| 在途可选画质分片边界中止 | **未回归** | `desktop_media_send_pacer.cpp` 1191–1196、448–468 |
| 候选记录几何围栏、`kInvalidate` 锁内一致清除 | **未回归** | 候选写入 `main.cpp` 7565–7580；确认 5230–5241；失效 5225–5228；换代、切区清理 6124、6319、6352 |
| `still_budget_enabled=false` | **保持** | `main.cpp` 7371 |

### 测试覆盖

- `test_encoder_submission_tracking_limit_has_a_distinct_failure`（`encoder_low_latency_profile_tests.cpp` 472–484）：断言 127 条返回 `kNone`、128 条返回 `kSubmissionTrackingLimit`。断言有效，但只测纯函数。
- `test_encoder_execution_restart_after_encode_failure`（`encoder_execution_session_tests.cpp` 370–390）：断言上限类别需要重启、不需要降级（382–384），以及 `kEncoderInitFailed`、`kForcedIdrUnavailable`、`kEncodeFailed` 且上下文已释放时仍允许降级（385–388）。断言有效，同样只测纯函数；没有实际把账本堆到 128 条，也没有覆盖 Host 调用点（`main.cpp` 7442–7453）或协商快照里的 `hevc_encoder_open_failed`。
- `test_quality_candidate_record_rejects_a_stale_picture`（348–390）：新增 365–366、382–385，覆盖版本 0 全零播放身份时采集代次相同返回 `kNone`、采集代次变化返回 `kInvalidate`。断言有效。
- `test_delayed_output_returns_its_original_refresh_ticket`（402–470）：断言与上轮相同，未匹配和无 PTS 多挂起时队列保留。
- **没有覆盖**：空码流分支（2743–2748）；128 条上限在真实编码器上的触发和之后的重建；Host 重建后 HEVC 是否保持。

### 新发现的问题

**没有新的 P1、P2 或 P3 问题。** 以下是观察项，都不阻塞代码层面的结论：

1. **[观察] 上限和降级策略只测了纯函数。** 建议补一条会话级测试：用测试钩子或友元把 `submitted_frames_` 填到 128 条，再调用一次 `encode_bgra_frame`，断言返回假、`diagnostics().last_failure == kSubmissionTrackingLimit`、`is_running()==false`，重新 `start` 同一编码格式后能正常出包。Host 调用点如果不便单测，可在双机日志里确认上限触发后没有出现 `Runtime video codec renegotiation ... from=hevc`。
2. **[观察] 没有上限触发计数。** timeline 已有失败信息，足够排查；如需统计，可在 diagnostics 里加 `submission_tracking_limit_count`，在 1983 行附近递增。可选。
3. **[观察] 空码流分支没有测试。** 可以给 `copy_received_packet` 的判断抽成纯函数（例如 `packet_has_coded_video(data, size)`），断言 `size==0` 或 `data==nullptr` 时为假，并确认调用方返回 `kNeedInput` 且不弹出挂起项。可选。
4. **[观察] pacer 分片容量判断与发送之间未复查 cancel。** 与上轮相同，不阻塞恢复。

### 具体整改建议

代码层面没有必须修改的问题。可选改进见上面观察项 1–3。预算方面继续保持 `still_budget_enabled=false`，直到双机静止暂停后恢复实测通过。

### 验收清单（本轮未跑）

1. 未匹配 PTS、无 PTS 且多挂起时，挂起队列不变，之后的真实输出拿回各自票据（纯函数单测已覆盖）。
2. 128 条上限触发后编码器以同一编码格式重建，HEVC 不被记为打开失败，恢复 IDR 仍能发出（纯函数已覆盖分类，真实触发未覆盖）。
3. 只有附加数据的输出包返回 `OutputNotReady`，挂起输入保留（未覆盖）。
4. 版本 0 反馈不按播放身份清除候选；采集代次变化时仍清除（纯函数已覆盖）。
5. 无归属输出时，同画面挂起的恢复票据不被升级（纯函数已覆盖，Host 调用点未覆盖）。
6. 工作线程满队列加恢复票据：第一次 `admit_encode` 后即可编码；在途可选画质帧在分片边界让位。
7. 双机同一会话静止暂停后恢复；SPEC 运动门禁单独实测：解除限速后 10 秒内呈现 12 FPS，30 秒内确认至少 24 FPS。文档中没有这两项的实测记录。

### 一句话

上一轮的 P2（128 条上限后 HEVC 被记成打开失败）和两个观察项（空码流、旧版反馈）都已修好，之前关闭的各项没有回归；**代码层面可以通过，但双机静止恢复和 SPEC 运动门禁没有实测，所以第 8 轮整改审核在验收层面仍暂不通过**，下一步应做双机实测。
