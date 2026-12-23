# Progress

Dated index only. Each entry below is the date and a one-sentence summary. The record itself is linked and lives in [docs/progress](docs/progress/).

## 2026-12-23 — RTP transport audit fixes

[H1–H3, M1–M6, L3](docs/progress/2026-12-23--rtp-transport-audit-fixes.md) harden native RTP reorder, NACK/RTX, session path latching, and control-path lease budget without changing the SDK lock.

## 2026-12-22 — Windows release verification

The [v0.1.17 Windows comparison](docs/progress/2026-12-14--frame-rate-model.md#release-017-feedback) passed all nine scenarios on 2bfef04, including same-session video and input recovery.

## 2026-12-21 — Windows v0.1.17

The [v0.1.17 Windows preview](docs/releases/v0.1.17.md) packages SDK 0.3.1 and the RTP recovery changes covered by the [two-machine loss tests](docs/progress/2026-12-14--frame-rate-model.md#r35-cloud).

## 2026-12-21 — Continuous input during RTP loss

[M06-T01 · R35](docs/progress/2026-12-14--frame-rate-model.md#r35-cloud) verified all 962 continuous presses at the Host window, including 143 during video stalls, and resumed control after lease expiry with one Start.

## 2026-12-21 — Cloud RTP and application input

[M06-T01 · R34](docs/progress/2026-12-14--frame-rate-model.md#r34-cloud) passed on two Windows runners using SDK 0.3.1 with six visible recoveries and eight application key pairs across one Start and one lease expiry.

## 2026-12-21 — Paired RTP fault logs

[M06-T01 · R34](docs/progress/2026-12-14--frame-rate-model.md#rtp-r34) recovered six reordered frames and six single losses with continued presentation in the same session, and the [input review](docs/progress/2026-12-14--frame-rate-model.md#r34-input-review) traced the final rejected key to test shutdown.

## 2026-12-21 — Native video SDK

[M06-T01](docs/progress/2026-12-21--p2p-sdk-031.md) pins RedClawP2P 0.3.1 for local and cloud builds and removes the Desktop SDK patch.

## 2026-12-18 — Windows v0.1.16

[v0.1.16](docs/releases/v0.1.16.md) publishes the native SRTP default, reliable-control priority and single-frame sender admission that passed 9/9 on two Windows runners.

## 2026-12-18 — Desktop video defaults

[M06-T01](docs/progress/2026-12-14--frame-rate-model.md#native-default) requests native SRTP on capable builds and keeps reliable control priority enabled, with a paired check that removes the candidate overrides.

## 2026-12-18 — Natural backpressure at encode admission

[M06-T01](docs/progress/2026-12-14--frame-rate-model.md#natural-r33) passed all nine R33 communication checks on the archived Windows pair at `8a08087`, including recovery after all eleven valid-reception gaps and all eight cap releases.

## 2026-12-11 — Recover across the previous congestion ceiling

A fresh clear-path budget can open a higher trial, with the 1 FPS / 698 ms model passing both timing gates and the dual-machine motion baseline measured before the elevation request was canceled.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--恢复试档与旧拥塞上限整改)

## 2026-12-11 — afa16db cap still misses the recovery gate

The same-session 77/62/32 KiB/s cap reached a 1 FPS target, but 10-second presentation was 1.88 FPS and no Host transmit window reached 24 FPS within 30 seconds.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--afa16db-入站限速复测)

## 2026-12-11 — Connected idle picture stays soft

Before any inbound cap, the connected afa16db session held a 1584×990 still as 15–21 KB ordinary IDRs. One second of the 3010 kbps nominal rate is about 376 KB, and the Host kept requesting another ordinary IDR about every 5 seconds.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--已连接静止画面发糊)

## 2026-12-11 — New binaries reconnect, motion gate not measured

Commit `afa16db` is running on both machines and the session is streaming, but unrestricted presentation stayed near 0.5 FPS, so the inbound-cap recovery gate was not started.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--afa16db-双机已重连)

## 2026-12-11 — Motion recovery after Grok review

The Host now reapplies a tighter budget during sustained congestion and bounds each cadence probe, with a passing Debug build and focused regression awaiting physical dual-machine acceptance.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--grok-审核后的整改方案与验证)

## 2026-12-11 — Inbound cap misses the motion recovery gate

The same-session inbound cap test missed the 12 FPS presentation target at 10 seconds and the 24 FPS delivery confirmation at 30 seconds, with the 27 FPS trial rolling back for insufficient evidence and the full 1 FPS recovery gate still unverified.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#2026-12-11--双机入站限速实测)

## 2026-12-11 — Encoder tracking recovery retains the negotiated codec

The Debug desktop and seven focused suites passed after separating the tracking-limit reset from codec fallback and validating encoder output and playback feedback before consuming state.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md#第八轮审核复核及整改2026-12-11)

## 2026-12-10 — Static picture keeps nominal quality without restoring 30 FPS

The Debug desktop and six focused suites passed after preserving pending recovery across unidentified encoder output and invalidating only the matching quality candidate.

[记录](docs/progress/2026-12-10--static-still-quality-without-cadence-restore.md)

## 2026-12-10 — Continue on the cloud-agent branch

Local work now follows `cursor/cloud-agent-1796806557052-06f09` at `8991d47`, which contains the peer frame-rate WIP and the 30-second GOP change. Desktop finds RedClawP2P 0.3.0 installed from `F:\RedClawP2P`.

[记录](docs/progress/2026-12-10--continue-on-the-cloud-agent-branch.md)

## 2026-12-09 — Merge of peer frame-rate WIP into M06-T01 (handoff)

The local worktree at `F:\RedClawDesktop` was in an uncommitted merge.

[记录](docs/progress/2026-12-09--merge-of-peer-frame-rate-wip-into-m06-t01-handoff.md)

## 2026-12-09 — Shared media budget for cadence recovery (M06-T01)

The Host uses measured frame wire cost, the existing pacer, and matched packet feedback for cadence cuts and recovery probes.

[记录](docs/progress/2026-12-09--shared-media-budget-for-cadence-recovery-m06-t01.md)

## 2026-12-08 — Host full-frame capture budget (M01)

The Host uses a fixed 30 FPS capture budget before the backend can copy a texture or read it back.

[记录](docs/progress/2026-12-08--host-full-frame-capture-budget-m01.md)

## 2026-12-09 — Early cadence probe while the media queue drains (M06-T01)

The Host workspace applied the verified four-file R5 patch on top of R4. The Windows Debug application and six focused CTest suites passed.

[记录](docs/progress/2026-12-09--early-cadence-probe-while-the-media-queue-drains-m06-t01.md)

## 2026-12-08 — Observed-delivery confirmation for frame-rate trials (M06-T01)

The Controller retrieved the peer's five-file source patch over the authenticated terminal and verified its SHA-256. The patch applies on top of the existing local changes.

[记录](docs/progress/2026-12-08--observed-delivery-confirmation-for-frame-rate-trials-m06-t01.md)

## 2026-12-08 — Remote input recovery after transport pauses (M05-T01)

During the same live session, the pre-candidate Host reduced its target from 4 to 1 FPS at 15:28:40 with 1,200 ms of excess RTT.

[记录](docs/progress/2026-12-08--remote-input-recovery-after-transport-pauses-m05-t01.md)

## 2026-12-08 — Low frame-rate recovery

On December 7 the live HEVC NVENC Host cut from 3 to 1 FPS at 23:19:31 and 23:21:12 while the native send queue was empty and the decision sample reported no media loss.

[记录](docs/progress/2026-12-08--low-frame-rate-recovery.md)

## 2026-12-08 — RTT trend in Host frame-rate recovery (M06-T01)

The Host now retains up to five distinct valid Ping ACKs and uses their delay trend and sustained pressure to decide when to defer or abort a frame-rate trial.

[记录](docs/progress/2026-12-08--rtt-trend-in-host-frame-rate-recovery-m06-t01.md)

## 2026-12-08 — Cross-site low-FPS recovery candidate (M06-T01)

The Controller retrieved the four-file recovery patch from the Host through the authenticated RedClaw terminal.

[记录](docs/progress/2026-12-08--cross-site-low-fps-recovery-candidate-m06-t01.md)

## 2026-12-04 — SDK 0.3.0 Controller connected to the remote Host

The local operator switched this machine from Host to Controller using its saved Controller pairing.

[记录](docs/progress/2026-12-04--sdk-030-controller-connected-to-the-remote-host.md)

## 2026-12-03 — Desktop Host and Controller SDK migration

Both production roles now reach ICE, DTLS authentication, the eight desktop channels, Mainline DHT I/O and UDP mapping through the installed SDK 0.2.1 C ABI.

[记录](docs/progress/2026-12-03--desktop-host-and-controller-sdk-migration.md)

## 2026-12-03 — Independent P2P SDK

The Desktop baseline at `73385caf` passed the three connection authentication and ICE mapping suites.

[记录](docs/progress/2026-12-03--independent-p2p-sdk.md)

## 2026-12-02 — v0.1.14 Windows x64 Developer Preview

The operator confirmed stable, clear video and smooth interaction on two physical machines using the mainline reconnect fix.

[记录](docs/progress/2026-12-02--v0114-windows-x64-developer-preview.md)

## 2026-12-02 — Long-session media queue and frame-rate recovery

A subsequent physical run on the merged build reproduced a separate disconnect case.

[记录](docs/progress/2026-12-02--long-session-media-queue-and-frame-rate-recovery.md)

## 2026-12-01 — QSV HEVC desktop GPU input

The HD 530 probe previously rejected BGRA.

[记录](docs/progress/2026-12-01--qsv-hevc-desktop-gpu-input.md)

## 2026-12-01 — HEVC bitrate budget

Raised the Host HEVC target and floor from 70% to 80% following reported desktop softness.

[记录](docs/progress/2026-12-01--hevc-bitrate-budget.md)

## 2026-11-26 — Codex is not a required independent reviewer

Ryan restated that independent reviews must not use the earlier Codex CLI convention.

[记录](docs/progress/2026-11-26--codex-is-not-a-required-independent-reviewer.md)

## 2026-11-26 — Pointer geometry diagnostic logs

Added low-frequency Host logs to capture the runtime-internal values needed to test the constant horizontal pointer offset hypothesis, without changing mapping or injecting input.

[记录](docs/progress/2026-11-26--pointer-geometry-diagnostic-logs.md)

## 2026-11-26 — Failed-auth video counters (case B)

On the rejected-auth exit-78 path, Host and Controller flush a single desktop stream stats line tagged `event=connection_auth_rejected` before ICE closes.

[记录](docs/progress/2026-11-26--failed-auth-video-counters-case-b.md)

## 2026-11-26 — Isolated Debug GUI for one-machine Controller testing

The previous single-machine CLI pair showed authenticated default capture, encode, transmit and decode.

[记录](docs/progress/2026-11-26--isolated-debug-gui-for-one-machine-controller-testing.md)

## 2026-11-25 — Desktop video without a smoke flag

Local fix against `21019d7`, not a release.

[记录](docs/progress/2026-11-25--desktop-video-without-a-smoke-flag.md)

## 2026-11-25 — Close the HEVC assessment pull request

Ryan closed [PR #3](https://github.com/70565912/RedClawDesktop/pull/3) without merge and deleted `cursor/hevc-migration-assessment-6a79`.

[记录](docs/progress/2026-11-25--close-the-hevc-assessment-pull-request.md)

## 2026-11-25 — Clipboard candidate rollout blocked before handoff (M10-T03)

Ryan authorized Controller replacement, then Host replacement, dual-machine image acceptance, source publication and Host checkout synchronization.

[记录](docs/progress/2026-11-25--clipboard-candidate-rollout-blocked-before-handoff-m10-t03.md)

## 2026-11-24 — Clipboard image format normalization (M10-T03)

Field diagnosis: the Controller logged two DIB/DIBV5 offers (`formats=48`) and shortcut requests at 17:51/17:52 which the Host cancelled with `clipboard_native_read_timeout`.

[记录](docs/progress/2026-11-24--clipboard-image-format-normalization-m10-t03.md)

## 2026-11-20 — Clipboard paste transaction ownership (M10-T03)

In the two-machine incident, five Controller shortcut requests from 17:28–17:30 produced three 15 s timeouts, one source-change cancellation and one successful Host injection.

[记录](docs/progress/2026-11-20--clipboard-paste-transaction-ownership-m10-t03.md)

## 2026-11-18 — v0.1.13 Windows x64 Developer Preview

Package the mainline changes since v0.1.12, including hardware HEVC negotiation, visibility-aware playback, clipboard feedback during reconnect, the Host recovery prompt and the display-switch control fix.

[记录](docs/progress/2026-11-18--v0113-windows-x64-developer-preview.md)

## 2026-11-18 — Display switch and control readiness (M05-T01)

In the original live reproduction, a switch to a new capture generation produced a Host `no_video` pause while authorization remained valid.

[记录](docs/progress/2026-11-18--display-switch-and-control-readiness-m05-t01.md)

## 2026-11-17 — Match MSVC environment during Debug builds

The desktop Debug Host launch selected a published runtime as stale after the main checkout refreshed source timestamps.

[记录](docs/progress/2026-11-17--match-msvc-environment-during-debug-builds.md)

## 2026-11-17 — Independent review subtask

Ryan changed the review convention from a separate Codex CLI invocation to an independent read-only subtask.

[记录](docs/progress/2026-11-17--independent-review-subtask.md)

## 2026-11-17 — Per-machine Debug Host port

The Debug Host launcher accepts an explicit ICE UDP port or an ignored `local/debug-host-ice-port.txt` override.

[记录](docs/progress/2026-11-17--per-machine-debug-host-port.md)

## 2026-11-16 — Clipboard feedback during reconnect (M10-T03)

Session-loss completion used the same callback as approved file progress, so the Controller reopened File/Clipboard during automatic reconnect.

[记录](docs/progress/2026-11-16--clipboard-feedback-during-reconnect-m10-t03.md)

## 2026-11-10 — Runtime logs go to files (M10-T02)

Remove the runtime log card and its copy and clear actions from the connection pages.

[记录](docs/progress/2026-11-10--runtime-logs-go-to-files-m10-t02.md)

## 2026-11-09 — Host input recovery prompt (M05-T03)

The prompt runs on the Host runtime thread.

[记录](docs/progress/2026-11-09--host-input-recovery-prompt-m05-t03.md)

## Clipboard paste fix, on main

Squash-merged as `c8ec2a2` (PR #5), from `ce0990fd`.

[记录](docs/progress/clipboard-paste-fix-on-main.md)

## HEVC preferred codec, on a branch

Decision: [D10](DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback) (Ryan, 2026-11-11).

[记录](docs/progress/hevc-preferred-codec-on-a-branch.md)

## 2026-11-12 — Pause Controller decode while presentation is paused (M02-T03)

Local follow-up at base `0c96a109` on `codex/pause-decode-while-hidden`.

[记录](docs/progress/2026-11-12--pause-controller-decode-while-presentation-is-paused-m02-t03.md)

## Mainline

PR #4 (`eca4b31`) is merged: root `SPEC.md`, `PROGRESS.md`, `DECISIONS.md`, and the root `AGENTS.md` onboarding gate.

[记录](docs/progress/mainline.md)

## Open pull requests

PR #2 remains sealed.

[记录](docs/progress/open-pull-requests.md)

## Optional debug Host

PR #2 names Host machine code `RC7TST01` as the LAN target for S0.2. That string is not in the `main` tree.

[记录](docs/progress/optional-debug-host.md)

## Next steps

Items 1–5 remain open.

[记录](docs/progress/next-steps.md)
