# 2026-12-23 — RTP transport audit fixes

Implemented the actionable findings from the RedClawDesktop native RTP audit on
`fc89d63` (H1–H3, M1–M6, L3). L1/L2 were already resolved and were left alone.

## Changes

- Adaptive reorder wait (`50–200 ms`) and `kMaxPending=96` (H1).
- Bounded NACK/RTX over reliable control with IDR fallback; optional
  `media_nack_version` capability for mixed-version peers (H2).
- `NativeRtpSessionLatch` latches `videoTrackActive()` per authenticated session
  generation; path changes reset ingress and force IDR (H3).
- `expire()` runs inline on push; feedback flush no longer shares the ingress
  `try_lock` (M1).
- Malformed-packet streak escalates to keyframe (M2).
- Pre-anchor expire drops only stale continuations (M3).
- Max forward sequence jump resets frontier (M4).
- Input/lease keep a reserved control-path budget under soft congestion (M5).
- Parameter-set cache and plan marking for SPS/PPS/VPS (M6).
- Modular 32-bit RTP timestamp compare (L3).

## Verification

- Focused unit tests: `redclaw_video_rtp_audit_tests`, protocol NACK round-trip,
  updated `rtp_video_integration_tests` pre-anchor case.
- `cmake/RedClawP2P.lock.cmake` intentionally unchanged; paired cloud Windows
  validation waits on the SDK lock update and
  `.github/workflows/cloud-windows-desktop.yml`.
