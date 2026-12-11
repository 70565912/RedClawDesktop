# RedClawDesktop 静止画面 IDR / 帧率恢复 审核报告

- 评审日期：2026-12-10
- 项目路径：F:\RedClawDesktop（DESKTOP-O7HE3NL）
- 分支 / 提交：cursor/cloud-agent-1796806557052-06f09 @ bd37971（无新提交）
- 未提交改动：10 个文件，约 +682/−22（上次约 +390/−17）
- 评审方式：静态审查，未修改源码，本次未复跑测试

## 一、总体结论

**暂不通过。**

修整后在请求入口区分、码率覆盖释放、普通帧超限后重发 IDR 上有实质进步。但 P1 仍然存在：QuickSync 等待静止 IDR 时，如果编码器接受首帧后返回 EAGAIN，后续只重复取包，整条编码流程可能卡死，恢复 IDR 无法推进。在解决 P1 之前不能通过评审。

SPEC 运动场景恢复门禁（编码器降到 1 FPS 后解除限流，控制端 10 秒内呈现到 12 FPS，主机 30 秒内确认至少 24 的实际送达 FPS）本次没有触及，也没有新的物理复测数据，判断不变：部分能，尚未稳定达标。静止画质目标仍未闭环。

## 二、逐项核对

| 编号 | 问题 | 当前状态 | 证据位置 |
|---|---|---|---|
| P1 | QuickSync 等待静止 IDR 时，首帧后返回 EAGAIN，只重复取包，不送新帧、不排空、无超时；分支在处理新帧前返回，桌面重新活动或 Controller 再请求 IDR 都无法推进 | 仍存在（阻塞项） | capture_module.cpp 2357–2371、1898–1928；encoder_execution_requires_restart（capture_module.h 130–133）不含 kOutputNotReady；main.cpp 7328–7330 |
| P2-1 | 静止帧刚入队就被记为已保留的清晰画面；发送队列后续可丢弃；记录未绑定播放会话或画面代次 | 部分修复：已从“编码成功即记”改为 pacer 接受后记录，但仍非呈现确认，未绑定会话/代次 | main.cpp 7415–7426、9375–9379 |
| P2-2 | D3D11 原生纹理输入的 QuickSync 跳过 1 FPS 重开；AMF 只写运行时不读取的码率字段；NVENC 不设置 still_budget_applied，成功后可能重复发送大 IDR | 仍存在 | capture_module.cpp 2161–2164、2367、2247–2270 |
| P2-3 | 跳过可选刷新后，源状态可能停在 kStaticPending：先清空参考帧，节流分支只把请求标记为完成 | 仍存在 | main.cpp 6630–6639、9387–9399；session_module.cpp 105–110、141–157、217–224 |
| 上轮 ① | 上下文释放后写入 | 静态看已修复 | capture_module.cpp 2983–3007；测试约 192–211 |
| 上轮 ② | 普通帧超限后未请求 IDR | 静态看已修复 | capture_module.cpp 1458–1462、2673–2681；测试约 256–263 |

### P1 说明

送入首帧成功后，如果取包返回 kNeedInput，代码只再取包最多 3 次，然后返回失败，没有 avcodec_send_frame(nullptr) 排空，也没有超时。只要仍处于 quicksync_one_frame_clock_ 且 submitted_frames_ 中还有 still_reference，下次进入 encode_bgra_frame 时一开头就只循环取包（最多 4 次），失败后返回 OutputNotReady，走不到后面处理新帧和关键帧请求的逻辑。OutputNotReady 不会触发编码器重启。main.cpp 7328–7330 在 OutputNotReady 时还会更新 stream_last_encoded_capture_sequence，静止桌面没有新的采集序号，同一帧再试一次的机会也变差。

入口处新增的 resolve_settled_refresh_action 在 pacer 要求关键帧时返回 kForceRecoveryKeyframe，走普通 request_keyframe()，能避免新发起的恢复请求被标成静帧，但挡不住已经卡住的只取包路径。

## 三、新增发现

1. **中：** static_keyframe_refresh 块内（main.cpp 7272–7289）无条件抬升静帧码率。即使本次被判定为恢复关键帧，恢复 IDR 也可能被套上静帧预算。
2. **中：** 1 FPS 打开失败、但 30 FPS 重建成功时（capture_module.cpp 3165–3169），仍带着 still_reference=true 继续，并对存活上下文写 1 FPS 码率字段（2247–2270），语义不清。
3. **中：** drain_encoder_before_close（capture_module.cpp 3174–3190）仍直接丢弃冲刷出来的包，与 P1 叠加时可能丢掉尚未交给调用方的静帧或恢复帧。
4. **低：** 测试仍停留在纯函数层面，未覆盖 QuickSync 延迟出包、跨后端静止刷新和双机恢复路径。

## 四、整改意见

分两批整改：先保证恢复 IDR 随时能发，再补齐静止画质。在 QuickSync 单帧流程通过验证前，会触发该问题的后端先走普通 IDR。

### 第一批：保证恢复 IDR 随时能发

1. **入口彻底拆开恢复 IDR 和可选画质刷新。** Controller 恢复呈现、丢包、切屏、发送队列（pacer）要求的 IDR 只走 request_keyframe()，不触发 request_still_reference()、静帧预算或 QuickSync 重开。只有链路稳定后的静止画质刷新才允许额外预算和节流。把 main.cpp 7272–7289 的静帧码率抬升限制在可选画质路径上。有恢复请求时，可选刷新让出执行权。
2. **给 QuickSync 单帧编码设置有界退出。** 送入一帧后按 FFmpeg 协议排空（avcodec_send_frame(nullptr)），遇到 EAGAIN 停止空转取包。拿到有效 IDR、排空结束、失败或超时，都退出临时流程，恢复 30 FPS 编码器，切回后的首帧发普通 IDR 重建参考链。修改 capture_module.cpp 1898–1928 的只取包分支：超时或恢复请求到达时放弃临时上下文，重建 30 FPS，并保留待处理的恢复请求。恢复正常上下文失败时立即走现有编码器回退。同时改掉 OutputNotReady 时写入 stream_last_encoded_capture_sequence 的逻辑（main.cpp 7328–7330）。
3. **未验证前降级。** QuickSync 单帧流程验证通过前，可选刷新在会触发该问题的 QuickSync 路径上先走普通 IDR。

### 第二批：补齐静止画质

4. **呈现确认后再记录清晰画面。** 入队时只保存候选帧 ID；收到与当前播放会话、画面代次匹配的呈现确认后，再更新清晰记录并启动 30 秒节流窗口。丢包、切屏、重连或后续普通帧替换画面时清理记录。48 KiB 只作诊断数据，画质验收看同一场景的实际呈现效果。
5. **先判断节流，再进入 kStaticPending。** 避免跳过可选刷新后留下一个没有参考帧、也达不到重试条件的待确认状态。
6. **按后端和输入模式启用额外预算。** 分别验证 QuickSync CPU 输入、QuickSync D3D11 原生纹理、NVENC、AMF。能证明预算生效的组合才启用额外预算，并正确置位 still_budget_applied。其余组合使用普通 IDR，每个静止周期最多尝试一次可选刷新。1 FPS 打开失败但 30 FPS 重建成功时，清除 still_reference，改走普通 IDR。
7. **冲刷不丢包。** drain_encoder_before_close 把待取的包交给调用方，不直接丢弃；或在静帧包真正取出后再恢复时钟。

## 五、验收建议

**自动化测试，优先覆盖上一轮漏掉的路径：**
- 首帧 EAGAIN 后只取包的卡死
- 可选刷新期间插入恢复 IDR
- 静帧 IDR 入队后被 pacer 丢弃
- 节流跳过后源状态仍为静止（不能是无参考帧的 kStaticPending）
- 普通帧超限后必有 IDR
- 释放码率覆盖后再释放上下文

**双机测试：** 同一会话内静止时暂停后恢复、弱网丢包后恢复、切屏后恢复、重新活动时首帧正常呈现，全程无需重新点 Start。

**门禁：** 静止画质与 SPEC 运动恢复门禁分开验收。SPEC 门禁仍需 Windows 物理双机复测。

## 六、一句话结论

修整方向正确，上轮两项已修复，入口也开始区分恢复与画质；但 P1 的 QuickSync EAGAIN 只取包卡死仍在，恢复 IDR 仍可能进不去，因此复审仍暂不通过。先完成第一批整改，再处理静止画质并做 SPEC 复测。
