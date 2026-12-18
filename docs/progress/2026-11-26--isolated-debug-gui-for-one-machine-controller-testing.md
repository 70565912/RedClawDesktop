[返回进度索引](../../PROGRESS.md)

## 2026-11-26 — Isolated Debug GUI for one-machine Controller testing


The previous single-machine CLI pair showed authenticated default capture, encode, transmit and decode. GUI startup and painting were blocked because the password panel read the ordinary settings before the credential override. The local implementation now claims a fresh user-only Windows directory before process logging, binds the GUI to its explicit INI, and reads the test credential on private Controller start. Current-user status includes the worker PID, playback generation, painted frame ID and draw count. See [D15](../../DECISIONS.md#d15--desktop-video-is-a-session-default-not-a-startup-action).

Windows x64 Debug built in the original build tree with `-NoPublish`. All 72 focused case executions passed (40 Debug runtime, 27 offscreen GUI, one DXGI result classifier and four Release parser cases). The private INI sentinel, exclusive owner-only directory, ordinary startup defaults, fixture smoke guard and stale/deferred draws are covered. Evidence is under `build/reports/private-gui-20261126/`.

The first independent review found two High and two Medium issues. The November 26 repair removes the unsupported native style prerequisite, disables clipboard negotiation and demand in private workers, isolates Qt logging before GUI initialization, and rejects overflowing time limits. The new Debug build passed 83 focused case executions and the launcher dry-runs. Hidden Qt 6.2.4 HWND creation passed with both permitted first-show commands, without showing a window. One earlier ordinary fake-clipboard transfer timed out with a longer temporary path; it passed with a short workspace temp path, including on the final build. See `build/reports/private-gui-fix-20261126/implementation-detail.txt`.

At the end of that repair, independent review and live idle/paint checks were pending. The repair itself ran without a status listener or live pair.

The operator subsequently observed a nonactivating idle pass. In the paired run, the Host transmitted about 1,954 frames and the Controller wrote about 1,797 to its direct pipe. Its D3D11 canvas reported occlusion under the foreground windows, the decoder stayed unopened and the painted frame ID and GUI present count stayed at zero.

The private Debug window now preserves Z order and its D3D11 canvas skips the top-level coverage scan. The local Debug build and 31 focused cases passed, including hidden native placement with both allowed first-show commands and the DXGI result classifier. Evidence is in `build/reports/private-gui-paint-20261126/`. Live painting with this executable remains pending. The check requires two increasing painted frame IDs and GUI present counts within one playback generation and one stable, nonzero worker PID while the user's window keeps foreground ownership.

The subsequent foreground repair sets the native no-activation style, places the private presenter behind the foreground app before show, and suppresses its playback hints. A child fixture on a separate Windows desktop observed the overlapping sibling above the presenter at its first visible placement for both supported show commands. The Debug rebuild, 26 focused cases and 16 launcher dry-run cases passed. The dry-runs supplied an empty fixture ICE file. Live two-frame acceptance for this build remains pending. Evidence is in `build/reports/private-gui-highs-20261126/`.

