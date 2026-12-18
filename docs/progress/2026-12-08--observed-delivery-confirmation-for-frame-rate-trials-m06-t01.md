[返回进度索引](../../PROGRESS.md)

## 2026-12-08 — Observed-delivery confirmation for frame-rate trials (M06-T01)


The Controller retrieved the peer's five-file source patch over the authenticated terminal and verified its SHA-256. The patch applies on top of the existing local changes. It adds Host-side confirmation against observed delivery, distinguishes insufficient evidence from failed delivery, and permits one quick retry above 3 FPS when evidence is inconclusive and RTT is clear.

The Windows Debug application and four focused CTest suites passed. The stream-adaptation regression confirmed a 21→22 FPS target trial at 21.0 FPS of observed delivery against a 20.2 FPS baseline, and checked the retry and rollback paths. The existing 314-file SDK 0.3.0 and FFmpeg 8 runtime passed manifest and standalone startup checks with only the application executable replaced. Build, test and package evidence is under `build/reports/fps-upshift-controller-20261208/`.

The local Controller switched to the verified executable in `release/Debug` and reconnected to the serving peer. All 314 files in both the installed runtime and the rollback directory matched their manifests. In 12.26 seconds of live playback, the Controller presented 337 HEVC frames at 27.50 FPS without new decode errors, presentation errors, or synthetic frames. The NetLimiter service was reachable and the Controller test filter was absent. The peer artifact verifies a Host candidate build and standalone startup. Deployment of that candidate on the serving peer has yet to be confirmed. The second incoming-limit trial was not started.

### Second incoming-limit test

The peer Agent confirmed that the Host serving the authenticated connection matched the candidate executable and was logging the new trial fields. An initial 60 KiB/s attempt ended when ICE closed after approximately 35 seconds. After reconnection, the final run stepped down from 77 to 32 KiB/s. The 32 KiB/s window decoded and presented 17 frames in 21.69 seconds, averaging 0.78 FPS against a 17.19 FPS baseline. The final three short windows measured 1.05–1.16 FPS. Media fragments fell from 21.32 to 1.20 per second.

The test filter was removed at 23:26:27.961 Beijing time. Controller decode averaged 1.79 FPS in the first recovery window, 7.08 FPS at 73 seconds, 13.70 FPS at 148 seconds and 20.41 FPS at 222 seconds. The final adjacent windows averaged 17.24 FPS decoded and 17.20 FPS presented over 24.30 seconds. The successful run and recovery stayed connected with zero new decode or presentation errors or synthetic frames. An independent rule readback found zero Controller test filters. Evidence is under `build/reports/fps-upshift-r2-20261208/`.

The same Host reported an 18 FPS applied target before the final run and reached a 1 FPS target and 1.0 FPS actual send rate while limited. After removal it started 1→2 FPS at about 5 seconds and confirmed it at 15 seconds with 12 of 12 frames delivered over 6.00 seconds. It confirmed 2→3 FPS at about 27 seconds with 15 of 15 frames delivered over 5.02 seconds, then confirmed every one-FPS trial through 18 FPS at about 230 seconds. No post-release rollback was logged. During limiting, two trials rolled back on queue growth. The peer Agent returned the timestamped decisions and frame counts in `host-upshift-receipt.json`. Host decision times are reported from the Host clock, and cross-machine clock skew was not independently measured.

