[返回进度索引](../../PROGRESS.md)

## 2026-12-08 — Cross-site low-FPS recovery candidate (M06-T01)


The Controller retrieved the four-file recovery patch from the Host through the authenticated RedClaw terminal. The local implementation diff from `eb3b271` byte-matches the transferred patch. It changes Host decode-capacity sampling and the cadence trial retry policy without changing the wire schema. The repository's SDK lock remains 0.2.1. The isolated Windows x64 Debug Controller candidate uses the same SDK 0.3.0 DLL as the serving Controller.

The Debug build and standalone candidate startup passed. Six focused suites passed for stream adaptation, frame transport, adaptive media sending, desktop-stream simulation, installed SDK integration, and remote input. The independent review identified a boundary at a 30-second window where a delayed final decode sample plus sufficient reassembly backlog can bypass the two-window pressure check and reduce cadence by one frame per second. The physical impact of that edge is unverified.

Host-local verification found the new runtime markers and verified the three-sample decode gate and capped retry policy. Between 10:39 and 11:13 Beijing time, five Host windows sent 2.2–3.0 FPS with a 30 FPS target. The Host reported zero low-FPS trials or rollbacks. The old Controller continued receiving frames while its playback state was hidden. The logs distinguish low actual send rate from a low recovery target. Evidence is under `build/reports/fps-recovery-sync-20261208/`.

The local upgrade installed the verified bundle and retained the previous executable in the rollback directory. The new Controller reconnected through DHT and ICE by 11:19:34. It received complete frames while its playback window was occluded, then began presenting when the operator brought the window into view. At 11:21 the visible 20.00-second sample decoded and presented 70 frames with zero decode or presentation errors. The Controller logged 41 input batches and advancing Host application acknowledgements after the operator restored focus.

The Host confirmed that the same instance served the reconnect. At 11:21:26 and 11:21:36 the target held at 30 FPS, the actual send rates were 4.8 and 3.7 FPS, and Controller presentation feedback rose from 127 to 165 frames. This verifies cross-site reconnection, visible video and authorized input. The live session did not enter a 1–3 FPS target or trigger a recovery trial. The retry schedule is covered by local regression tests and remains unverified in a live trial.

### Same-session recovery preflight and SDK source sync

The existing P2P terminal created `F:\RedClawP2P` on the Host. The file channel transferred a source snapshot based on `fc3d776`, including the current uncommitted SDK source. A terminal-side verification matched the ZIP SHA-256 and all 103 source files.

On the running Desktop Host, the Agent found no supported reversible media fault control that could be enabled in the current session. No fault was applied. Between 11:52:39 and 11:55:21 Beijing time the Host observed targets of 21 and 22 FPS. The ordinary 21→22 transition at 11:53:02.226 aligned with Controller display rates of 20.2 and 21.2 FPS in the adjacent visible ten-second windows. Input remained authorized and ready, with forwarding paused in those windows while the Controller window lacked focus. The 339 Controller samples retained the same GUI and worker with ICE connected. The target did not enter 1–3 FPS, so the 5/10/20/30-second retry intervals and confirmation of a low-rate recovery increase remain unverified on the live pair. Evidence is under `build/reports/p2p-sync-wan-20261208/`.

