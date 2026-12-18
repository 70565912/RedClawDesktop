[返回进度索引](../../PROGRESS.md)

## Open pull requests


PR #2 remains sealed. PR #3 was closed without merge on 2026-11-25; see the entry at the top of this file.

### PR #2, draft — Android Controller spike

https://github.com/70565912/RedClawDesktop/pull/2

- Draft, open, not merged. Head `d3b2a046303c6ae2ff2329e96b622a581f81d619` on `cursor/android-controller-spike-s0-1-9958`. Base recorded as `main` @ `40b80cc`. GitHub `mergeable_state` at survey time: `dirty`.
- S0.1, as described by the PR: portable `redclaw_controller_core` plus an arm64 JNI / MediaCodec shell. Not a Host and not the Flutter companion. Terminal, Agent, and transfer are out of that spike's scope.
- Operator comment on 2026-11-06 00:56 UTC (08:56 Asia/Shanghai), GitHub login `70565912`: pause the spike and return to `main`. S0.1 scaffold and the debug APK (`android-spike-s0.1` prerelease) are OK. S0.2 on a cellular path reached DHT `answer_published` / Host `answer_applied` and `ice_connecting`, then ICE failed (`phase=failed`, no media). No TURN, by product choice (prefer free P2P). Resume later on the same LAN or another free direct path. Do not merge until S0.2–S0.5 pass. The branch is kept and the PR was converted to draft.
- The only check run returned for this head was `windows-portable-package`, conclusion failure (Actions run `42061689311`, about 11 seconds). The cause was not investigated for this snapshot.
- Codex review on the PR did not complete (usage limit).

### PR #3, closed — HEVC assessment, documentation only

https://github.com/70565912/RedClawDesktop/pull/3

- Closed without merge on 2026-11-25. Branch `cursor/hevc-migration-assessment-6a79` deleted. Survey head was `4f437ae19ab6f56bfa8127af8aefdfc9b1767f90`, base `main` @ `40b80cc`. GitHub `mergeable_state` at survey time: `unstable`.
- The PR adds `docs/architecture/hevc-migration-assessment.md` and index, kanban, and devlog links. It states that it does not change encoder, decoder, protocol, or runtime behavior. That file is not on `main`.
- Recommendation in the PR body: do not switch the default to HEVC. Optional HEVC, in phases, with H.264 remaining the default and the fallback. A Controller decoder-capability report comes before the Host may choose HEVC. Forced IDR and tests come before any behavior change. Android MediaCodec on the sealed spike is left untouched.
- No HEVC encode or decode run and no bitrate or latency measurement were made for this snapshot. Numbers in the PR are that PR's hypotheses.
- At survey time, `docs-guard` and `hint` had succeeded and `build-and-test` was still in progress (Actions run `42141441966`). Codex review did not complete (usage limit).

