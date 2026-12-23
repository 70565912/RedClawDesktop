# 2026-12-23 — RTP transport audit fixes

Fixes the native RTP audit findings H1–H3, M1–M6 and L3 on `fc89d63`. L1 and L2
were already resolved.

## Behavior

- **H1.** The reorder wait follows the lateness of packets that really arrived out
  of order, clamped to 50–200 ms. Up to 128 packets may wait behind a hole.
- **H2.** The Controller asks for small holes over CONTROL, at most twice for each
  packet and never beyond 200 ms. The Host pacer sends the copies: only after
  CONTROL has drained, parameter sets and keyframes first, within one eighth of
  the pacing rate. A hole that stays open breaks the dependency chain and requests
  a keyframe as before. A repaired packet is left out of transport feedback, so its
  loss still counts once. The optional `media_nack_version` field gates all of it;
  peers without the field keep keyframe-only recovery.
- **H3.** The media path is latched at the first query after authentication and
  held until the session is rebuilt. The rebuild drains the old peer, resets
  ingress and requests an IDR.
- **M1.** Each arriving packet expires overdue holes. The runtime tick covers idle
  gaps. Feedback is still flushed under the ingress lock, so arrivals keep order.
- **M2, M4.** Eight malformed packets in a row, or a forward jump above 256
  packets, log a diagnostic and request a keyframe through the recovery coordinator.
- **M3.** Before the first frame is anchored, only continuations that waited a full
  interval are dropped.
- **M5.** Pure pointer motion stops at 64 KiB of queued CONTROL data. Keys, buttons
  and lease renewals may use up to 256 KiB.
- **M6.** Both ends cache parameter sets from keyframes and restore missing ones.
- **L3.** RTP timestamps compare modulo 2^32.

The `recovery` and `weak` QA profiles measure recovery from unrepaired loss, so the
Controller sends no repair requests while either is active.

## Verification

- Cloud run [51285005853](https://github.com/70565912/RedClawDesktop/actions/runs/51285005853)
  failed before pairing: a reorder-buffer test still assumed the previous limit.
  None of its nine scenarios ran.
- `redclaw_video_rtp_audit_tests` passes on Linux, also under thread, address and
  undefined-behavior sanitizers. The existing frame transport, recovery regression
  and remote input inbox tests pass there too.
- SRTP tests and the paired scenarios run only on Windows. Their result is added
  here after the run.
- `cmake/RedClawP2P.lock.cmake` is unchanged.
