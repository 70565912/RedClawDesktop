# Progress

## 2026-12-09 — Early cadence probe while the media queue drains (M06-T01)

The Host workspace applied the verified four-file R5 patch on top of R4. The Windows Debug application and six focused CTest suites passed. The stream-adaptation suite exercises early probing, repeated feedback, queue rebound, safety guards and budget expiry. The sparse R4 replay does not contain enough matched timing evidence to establish earlier recovery. The 30 FPS capture cap and existing input authorization rules carry forward to the candidate. Physical recovery at the same incoming limits and keyboard and mouse delivery are separate validation steps.

## 2026-12-08 — Observed-delivery confirmation for frame-rate trials (M06-T01)

The Controller retrieved the peer's five-file source patch over the authenticated terminal and verified its SHA-256. The patch applies on top of the existing local changes. It adds Host-side confirmation against observed delivery, distinguishes insufficient evidence from failed delivery, and permits one quick retry above 3 FPS when evidence is inconclusive and RTT is clear.

The Windows Debug application and four focused CTest suites passed. The stream-adaptation regression confirmed a 21→22 FPS target trial at 21.0 FPS of observed delivery against a 20.2 FPS baseline, and checked the retry and rollback paths. The existing 314-file SDK 0.3.0 and FFmpeg 8 runtime passed manifest and standalone startup checks with only the application executable replaced. Build, test and package evidence is under `build/reports/fps-upshift-controller-20261208/`.

The local Controller switched to the verified executable in `release/Debug` and reconnected to the serving peer. All 314 files in both the installed runtime and the rollback directory matched their manifests. In 12.26 seconds of live playback, the Controller presented 337 HEVC frames at 27.50 FPS without new decode errors, presentation errors, or synthetic frames. The NetLimiter service was reachable and the Controller test filter was absent. The peer artifact verifies a Host candidate build and standalone startup. Deployment of that candidate on the serving peer has yet to be confirmed. The second incoming-limit trial was not started.

### Second incoming-limit test

The peer Agent confirmed that the Host serving the authenticated connection matched the candidate executable and was logging the new trial fields. An initial 60 KiB/s attempt ended when ICE closed after approximately 35 seconds. After reconnection, the final run stepped down from 77 to 32 KiB/s. The 32 KiB/s window decoded and presented 17 frames in 21.69 seconds, averaging 0.78 FPS against a 17.19 FPS baseline. The final three short windows measured 1.05–1.16 FPS. Media fragments fell from 21.32 to 1.20 per second.

The test filter was removed at 23:26:27.961 Beijing time. Controller decode averaged 1.79 FPS in the first recovery window, 7.08 FPS at 73 seconds, 13.70 FPS at 148 seconds and 20.41 FPS at 222 seconds. The final adjacent windows averaged 17.24 FPS decoded and 17.20 FPS presented over 24.30 seconds. The successful run and recovery stayed connected with zero new decode or presentation errors or synthetic frames. An independent rule readback found zero Controller test filters. Evidence is under `build/reports/fps-upshift-r2-20261208/`.

The same Host reported an 18 FPS applied target before the final run and reached a 1 FPS target and 1.0 FPS actual send rate while limited. After removal it started 1→2 FPS at about 5 seconds and confirmed it at 15 seconds with 12 of 12 frames delivered over 6.00 seconds. It confirmed 2→3 FPS at about 27 seconds with 15 of 15 frames delivered over 5.02 seconds, then confirmed every one-FPS trial through 18 FPS at about 230 seconds. No post-release rollback was logged. During limiting, two trials rolled back on queue growth. The peer Agent returned the timestamped decisions and frame counts in `host-upshift-receipt.json`. Host decision times are reported from the Host clock, and cross-machine clock skew was not independently measured.

## 2026-12-08 — Remote input recovery after transport pauses (M05-T01)

During the same live session, the pre-candidate Host reduced its target from 4 to 1 FPS at 15:28:40 with 1,200 ms of excess RTT. Capture reached 1.5 FPS in a later window. At 15:38:15, the old policy rolled a 2 FPS trial back to 1 FPS on a 49 ms RTT increase while the media queue estimate fell from 164 to 93 ms and reported loss and native queue depth were zero. Host capture recovered to 53.1 FPS in the window ending at 15:39:27 while it still sent 1.7 FPS. This shows both a real reduction in available frames and additional delay from the recovery policy. A deterministic replay retains the 2 FPS trial under the RTT trend gate. This does not establish the cause of the initial capture slowdown or predict recovery under continued pressure.

The Controller and Host both reported input lease expiry during the incident. At 15:37:45 the Controller paused capture while the current capture generation was still ready for input. The candidate retains Start intent during a transient network pause and resumes capture after the same authenticated Host echoes the current recovery token. Expired leases still release keys and reject late batches. Explicit Stop, permission loss, capture rearm and a replacement peer require a new user request.

The local Windows Debug application build passed. Both focused CTest suites and six offline Controller and control-boundary cases passed, including delayed Active receipts, the old-peer manual Start path, the recovery-token round trip and the new 1 FPS replay. Evidence is in `build/reports/input-resume-ctest.xml` and `build/reports/input-resume-ui.xml`. The serving pair was observed without replacing either endpoint. Dual-machine candidate validation and live mixed-version coverage remain pending.

## 2026-12-08 — Low frame-rate recovery

On December 7 the live HEVC NVENC Host cut from 3 to 1 FPS at 23:19:31 and 23:21:12 while the native send queue was empty and the decision sample reported no media loss. The 23:19:15 Controller window reassembled and decoded 30 frames in ten seconds. Host playback counters later stopped advancing temporarily while the Controller continued decoding. Recovery trials at 23:19:58 and 23:21:37 rolled back after three seconds with 89 and 136 ms of RTT queue delay. The previous policy retried after 37 and 39 seconds, respectively.

The field-based regression models the recorded cadence, full delivery and delayed GUI report. Sub-window decode timings are simulated because the field logs do not retain them. The old controller drops the modeled target to 1 FPS and misses the five-second retry. The revised fixtures include sparse partial reports, genuine sustained decode overload, a 30-second playback stall, and recovery trial cancellation during pause or a source change. The Host uses frame counts for receiver pressure and applies the retry schedule in [D16](DECISIONS.md#d16--bound-media-queue-estimates-with-matched-packet-feedback).

Windows x64 Debug built with `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`. All five focused CTest suites passed, including the two field-based cases and the in-process desktop-stream simulation. Independent read-only review passed after the playback-transition fix. Local evidence is under `build/reports/fps-low-recovery-20261207/`. The connected Controller retained its original processes and published executable. The candidate awaits dual-machine verification.

The authorized Host upgrade preflight confirmed that the serving Host uses Desktop `86c1212` and SDK 0.3.0. The same low-frame-rate changes built on that baseline. Its Debug executable imports the SDK DLL and the bundled DLL matches the original local SDK runtime by SHA-256. Six focused CTest suites passed, including the SDK integration suite. The 315-file bundle passed manifest and extracted startup verification. Its delta contains the updated executable and the full manifest. Evidence is under `build/reports/fps-low-recovery-host-20261208/`.

The replacement Host candidate uses SDK 0.3.0 rebuilt from the synchronized source tree via vcpkg. All 103 source files match the previous snapshot. The three public headers and 56 C exports in each of the Debug and Release builds match the 0.3.0 development package. The local Host build preset now uses the rebuilt SDK. The SDK multi-client contract test and all six focused Desktop suites passed, including the field-based 1–3 FPS regression. The new full Debug bundle passed extracted manifest verification for all 314 files and started successfully with `--help`. Evidence and the bundle are under `build/reports/fps-f-sdk-20261208/`.

On December 8, the on-machine portable maintenance fixtures confirmed automatic startup rollback and survival after the initiating process exited. The independent maintenance worker then installed the verified bundle on the local Host and gated completion on fresh DHT publication. The new GUI and runtime loaded the expected SDK DLL. The 321-file rollback copy verified against the original manifest, and the temporary maintenance task was removed. The physical Controller reconnected about 114 seconds after the new Host runtime started. HEVC Quick Sync capture, encode and transmit counters and Controller-reported decode and presentation counters advanced with zero synthetic frames. Quiet desktop samples had low capture and delivery rates while the applied target stayed at 30 FPS. Active delivery later returned to about 27–28 FPS, and the Controller independently confirmed 56 consecutive seconds of presentation above 3 FPS in the same session. The active 1–3 FPS adaptive-rate incident did not recur in the measured windows, so physical recovery from that incident remains unverified. Local evidence is under `build/reports/fps-f-sdk-20261208/local-host-upgrade-20261208/`.

The operator subsequently confirmed smooth remote desktop playback on the physical pair after connecting with the updated Controller and approved preparing v0.1.15.

## 2026-12-08 — RTT trend in Host frame-rate recovery (M06-T01)

The Host now retains up to five distinct valid Ping ACKs and uses their delay trend and sustained pressure to decide when to defer or abort a frame-rate trial. An isolated mild increase defers confirmation within the original 15-second deadline. Confirmed pressure and severe spikes can still abort on the deciding sample. The Host logs the RTT state, trend, sample count and trial rollback reason.

In the deterministic 15:00 incident replay, the previous single-sample gate rolled the 11 FPS trial back to 10 FPS on the 41 ms sample. The trend gate retained 11 FPS, confirmed delivery after fresh healthy observations and reached the next 12 FPS trial. The surrounding ACK and frame counts were modeled. Regressions also covered the 2.61-second spike, sustained pressure, delayed evaluation, stale or replayed ACKs, and the original trial deadline and low-FPS retry schedule.

The Windows Debug desktop built through `build.ps1 -Configuration Debug -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop -NoPublish` and its `--help` returned zero. After rebuilding objects with missing Ninja header dependencies, all four focused CTest suites passed: stream adaptation, adaptive media sender, transport recovery and video frame transport. Evidence is in `build/reports/rtt-recovery-ctest.xml`. Independent read-only review confirmed the delayed-ACK and invalid-sample fixes. Live dual-machine verification of the new thresholds remains open.

The local Host upgrade used a Debug build with the serving Host's FFmpeg 8 and RedClawP2P SDK 0.3.0 dependencies. The complete bundle passed standalone startup, seven focused CTest suites and 26 selected input and UI cases across offscreen and native Windows runs. The independent maintenance worker verified fresh DHT publication and retained the original 314-file runtime, which passed a full manifest readback. The existing Controller reconnected. In 13.53 seconds the Host sent 22 real frames and recorded 55 more acknowledged media packets, with no synthetic frames or capture, encode or send failures. The new RTT gate reported five samples and the target stayed at 30 FPS. Controller playback was paused during the sample. Visible presentation, live recovery from a 1–3 FPS target and automatic input recovery remain unverified in this rollout. Evidence is under `build/reports/host-rtt-upgrade-20261208/`.

Later, a temporary 60 KiB/s incoming limit on the local Controller's live peer UDP flow lowered GUI decode from 24.46 to 1.21 FPS and media fragment delivery from 26.50 to 1.12 per second. The 20.58-second limited window rendered all 25 decoded frames. ICE and the same Controller worker stayed connected, with zero synthetic frames or new decode and presentation errors. After removal of the rule, successive local decode samples rose from 0.97 through 2.21 and 3.41 to 4.54 FPS. A 14.03-second window ending 275.96 seconds after removal reached 21.60 FPS in both decoding and presentation. The peer Host's applied target and RTT gate were outside this measurement. Evidence is under `build/reports/controller-1fps-weak-network-20261208-213041/`.

## 2026-12-08 — Cross-site low-FPS recovery candidate (M06-T01)

The Controller retrieved the four-file recovery patch from the Host through the authenticated RedClaw terminal. The local implementation diff from `eb3b271` byte-matches the transferred patch. It changes Host decode-capacity sampling and the cadence trial retry policy without changing the wire schema. The repository's SDK lock remains 0.2.1. The isolated Windows x64 Debug Controller candidate uses the same SDK 0.3.0 DLL as the serving Controller.

The Debug build and standalone candidate startup passed. Six focused suites passed for stream adaptation, frame transport, adaptive media sending, desktop-stream simulation, installed SDK integration, and remote input. The independent review identified a boundary at a 30-second window where a delayed final decode sample plus sufficient reassembly backlog can bypass the two-window pressure check and reduce cadence by one frame per second. The physical impact of that edge is unverified.

Host-local verification found the new runtime markers and verified the three-sample decode gate and capped retry policy. Between 10:39 and 11:13 Beijing time, five Host windows sent 2.2–3.0 FPS with a 30 FPS target. The Host reported zero low-FPS trials or rollbacks. The old Controller continued receiving frames while its playback state was hidden. The logs distinguish low actual send rate from a low recovery target. Evidence is under `build/reports/fps-recovery-sync-20261208/`.

The local upgrade installed the verified bundle and retained the previous executable in the rollback directory. The new Controller reconnected through DHT and ICE by 11:19:34. It received complete frames while its playback window was occluded, then began presenting when the operator brought the window into view. At 11:21 the visible 20.00-second sample decoded and presented 70 frames with zero decode or presentation errors. The Controller logged 41 input batches and advancing Host application acknowledgements after the operator restored focus.

The Host confirmed that the same instance served the reconnect. At 11:21:26 and 11:21:36 the target held at 30 FPS, the actual send rates were 4.8 and 3.7 FPS, and Controller presentation feedback rose from 127 to 165 frames. This verifies cross-site reconnection, visible video and authorized input. The live session did not enter a 1–3 FPS target or trigger a recovery trial. The retry schedule is covered by local regression tests and remains unverified in a live trial.

### Same-session recovery preflight and SDK source sync

The existing P2P terminal created `F:\RedClawP2P` on the Host. The file channel transferred a source snapshot based on `fc3d776`, including the current uncommitted SDK source. A terminal-side verification matched the ZIP SHA-256 and all 103 source files.

On the running Desktop Host, the Agent found no supported reversible media fault control that could be enabled in the current session. No fault was applied. Between 11:52:39 and 11:55:21 Beijing time the Host observed targets of 21 and 22 FPS. The ordinary 21→22 transition at 11:53:02.226 aligned with Controller display rates of 20.2 and 21.2 FPS in the adjacent visible ten-second windows. Input remained authorized and ready, with forwarding paused in those windows while the Controller window lacked focus. The 339 Controller samples retained the same GUI and worker with ICE connected. The target did not enter 1–3 FPS, so the 5/10/20/30-second retry intervals and confirmation of a low-rate recovery increase remain unverified on the live pair. Evidence is under `build/reports/p2p-sync-wan-20261208/`.

## 2026-12-04 — SDK 0.3.0 Controller connected to the remote Host

The local operator switched this machine from Host to Controller using its saved Controller pairing. The local Host exited cleanly. Both processes in the replacement Windows x64 Debug Controller loaded the SDK 0.3.0 DLL from the published runtime directory. The previous runtime directory was retained for rollback. This deployment used the independently built candidate. The repository's default SDK pin remains 0.2.1.

The Controller found the remote Host through DHT and reached `streaming`. During a 10.23-second sample it received 247 frames, decoded 250 and presented 248 with D3D11. The encoded desktop was 1760 × 990 and both GUI error counters were zero. It also sent 125 input batches, and the Host's last-applied input sequence advanced. The previous 0.2.1 run recorded 258 presented frames in 10.18 seconds. These are functional samples with different desktop activity.

The remote operator subsequently confirmed that the serving Host process loaded the SDK 0.2.1 Debug DLL by matching its SHA-256 against the 0.2.1 package. An independent comparison of the Debug DLLs in the two development ZIPs confirmed that their hashes differ. This cross-site playback and input sample therefore covers a 0.3.0 Controller connected to a 0.2.1 Host.

The existing RedClaw session delivered a separate Host build directory containing the tested Desktop source and 0.3.0 lock, the SDK source snapshot and the Windows x64 development archive. The file channel confirmed all 953 files with zero skips. The remote terminal verified the manifest and all 952 listed payload hashes.

The operator subsequently reported that the remote Host had switched to 0.3.0. At 17:48:54 Beijing time the existing Controller began automatic reconnection. Its GUI and worker retained their process IDs, adopted a different Host instance and resumed streaming. The DHT adoption reason was `restarted_host`. The D3D11 surface was visible at 1760 × 990. After using the live capture retry button, an 11.14-second sample recorded 11 more received frames and 16 more presented frames, with zero GUI decode or presentation failures.

**Remote control failed after automatic reconnection.** The Host advertised input support and authorization. The Controller kept `frame_ready=false`, disabled Start Control and sent zero input batches during the sample. The GUI reported that capture was paused.

One manual reconnect from the existing Controller GUI restored control. At 18:16 the new runtime reported `frame_ready=true`. Start Control activated, a single left Shift press and release added one input batch, and the Host's last-applied sequence advanced from 50663 to 50667. Further input batches were acknowledged. The visible playback window presented 250 frames in 10 seconds with zero decode or presentation failures.

The remote Host Agent reported that Desktop Duplication failed at 17:49:45 and WGC took over within a second. Generation 2 produced real frames and received a displayable acknowledgement for a static reference. Three WGC restarts during geometry changes brought capture to generation 5 by 18:03:30. Before the manual reconnect the Controller continued to present frames and completed 107 more keyframes between 18:09:03 and 18:13:33. The retained Host logs contain no generation 5 capture-presentation confirmation in that period. After the manual reconnect the Host still used WGC generation 5. It received a keyframe request at 18:16:09.007 and logged capture-presentation confirmation at 18:16:09.125. The Controller first sampled a ready frame at 18:16:10.069. The two sides did not retain the capture-status messages, the generation's first frame ID or the presented frame ID in the feedback, so the first missing or stale value cannot be identified retrospectively.

## 2026-12-03 — Desktop Host and Controller SDK migration

Both production roles now reach ICE, DTLS authentication, the eight desktop
channels, Mainline DHT I/O and UDP mapping through the installed SDK 0.2.1 C
ABI. The Debug executable was built against a freshly extracted development
archive and published to a separate candidate directory. Six focused suites
passed, including authentication, automatic DHT listener allocation and the
299-second lifecycle suite. Local two-process runs authenticated and transferred
real desktop frames in all three combinations of old and candidate Host and
Controller. The old executable was the previously deployed Desktop binary.

The Release desktop build also passed with CMake discovery of LibDataChannel,
LibtorrentRasterbar and miniupnpc disabled. Its import table contains
`redclaw_p2p-1.dll`; Debug imports `redclaw_p2p-1d.dll`. The installed-C
contract probe exercised credential gating, callback release and shutdown.

The designated live pair was sampled before migration. In 10.159 seconds the
Controller received and presented six frames. On the same two machines the
candidate pair used a separate DHT topic, the existing locally stored credentials
and an isolated set of ports and control pipes. The Controller displayed the
real 1680×1050 desktop with D3D11. In a 10.166-second foreground sample it
received 129 frames and presented 134. Both samples had zero GUI decode and
presentation failures. GUI/worker CPU, measured as percentages of one core,
was 8.9/2.9 before and 9.7/5.2 after. Desktop activity and visibility varied.
These short samples establish functionality; they do not establish a speedup.

GUI reconnect produced an observed disconnect, replaced the Controller worker,
and advanced the Host-owned generation from 1 to 2. The first observed connected
state was at 114.5 s and the first poll with advancing presentation was at
181.1 s, after the playback window was raised. The dedicated Host test window
showed its click count change from 21 to 22 and T-key count from 0 to 1 on
the recovered session. The desktop route diagnostic returned `unknown`.
The live predecessor pair remained available throughout the separate acceptance.
The remote Agent independently confirmed the final 22 clicks and one T key,
closed only the candidate Host and test window, and observed continued capture
on the original Host. The candidate Controller was closed and the original
Controller was verified streaming. The production pair was subsequently upgraded using its original pairing. The operator confirmed reconnection, visible desktop and interactive control on the updated Host. The Controller observed a new Host instance and an advancing DHT revision. In a 10.18-second sample it received 255 frames and presented 258, with zero synthetic frames and zero decode or presentation failures. Both Controller processes loaded the expected SDK DLL. Host binary identity in this run was reported by the operator.

## 2026-12-03 — Independent P2P SDK

The Desktop baseline at `73385caf` passed the three connection authentication and ICE mapping suites. The existing Controller received 366 frames from the designated remote Host and presented 73, with zero reported decode or presentation failures. A separate local hidden-window run captured 1,485 frames and received 541, but its two GUI playback checks failed.

RedClawP2P now builds and installs independently. A separate C-only consumer linked the installation, exchanged binary messages over an authenticated direct connection and rejected an incorrect password. These SDK tests ran on one machine. Version 0.1.1 also passed the installed-DLL Python ABI lifetime check.

Across sites, the Host Agent verified 0.1.0 and compiled the C server. The first startup reported `RCP2P_INTERNAL`. With an explicitly selected IPv4 interface and an isolated directory the server reached READY, but the overlapping client timed out at 180 seconds and the server reported a failed echo. The 0.1.1 client reached UDP listener readiness and confirmed its DHT publication (progress 0x03). It observed no remote snapshot. The remote Agent verified the 0.1.1 archive but reported that its current execution environment restricts public DHT access and stopped before starting the server on the final attempt. No SDK WAN route or echo was verified.

The operator subsequently authorized the native Host terminal to run the standalone C server. The 0.1.1 server reached UDP readiness but did not observe the client's request. SDK 0.1.2 restored the Desktop standby offer and compact initial candidate publication. With automatic binding on the Host and the working Desktop IPv4 interface on the Controller, both installed C peers applied the remote SDP and ICE candidates, then closed before opening the data channel. Local mixed 0.1.1/0.1.2 consumers exchanged binary messages in both version directions. One same-version local attempt failed and its clean retry succeeded.

SDK **0.1.3 passed the two-site installed-C gate**. It restores the Desktop three-server STUN preset and 120-second initial ICE check window. The remote C server and local C client both reported a direct selected path, progress `0x1ff`, exact binary echo with application ACK, and exit code zero. The client finished in 40 seconds. The runs changed the STUN preset, ICE window and application deadline together, so they do not isolate the effect of each change. No TURN or UPnP option was enabled for this run. The SDK repository holds both endpoint receipts in `tests/baselines/sdk-013-wan-native-terminal-20261203.json`.

The Desktop build now has an opt-in installed-SDK credential compatibility target. A Debug Desktop process linked to the Release SDK failed with Windows heap corruption; nine same-named dependencies in the Debug test directory differed from their Release counterparts. The 0.1.3 development ZIP separates Debug runtime dependencies under `bin/Debug` and Release under `bin`. A fresh extraction passed the Desktop credential integration target in both Debug and Release. It verified that an SDK-generated verifier authenticates the Desktop wire exchange and that the SDK listener accepts a Desktop verifier and rejects malformed input. The packaged Release SDK DLL matches the one used for WAN acceptance.

Configure with `-DREDCLAW_TEST_INSTALLED_P2P_SDK=ON` and point `RedClawP2P_DIR` at the development package's `lib/cmake/RedClawP2P` directory. Build and run `redclaw_installed_p2p_integration_tests` in the intended configuration. The production Host/Controller still use the existing transport. Desktop channel registration, media policy, reconnect and supported mixed-version GUI sessions remain production migration work. The SDK currently supports one peer and one reliable binary application channel per endpoint.

## 2026-12-02 — v0.1.14 Windows x64 Developer Preview

The operator confirmed stable, clear video and smooth interaction on two physical machines using the mainline reconnect fix. The measured reconnect window and the remaining cross-site long-session coverage are recorded below. See the [release notes](docs/releases/v0.1.14.md).

## 2026-12-02 — Long-session media queue and frame-rate recovery

A subsequent physical run on the merged build reproduced a separate disconnect case. The last media ACK stayed the same while the native send queue reached 356,758 bytes. Ten one-second decisions took the target from 30 to 1 FPS. After the Controller reconnected, the same Host process kept that target even with fresh feedback and an empty send queue. One later ten-second window captured 60 FPS and sent 3 FPS. The reconnect fix resets the peer cadence and playback pressure and retains the running encoder profile. The Host also logs the decoded and presented totals reported by the Controller so both connection windows can be measured.

The revised Windows Debug candidate passed four focused CTest suites, including the ten queue readings with interleaved stale callbacks. Replaying those readings against compiled congestion controllers from the merged revision and the candidate yielded 1 and 27 FPS respectively. After deployment the physical Controller reported 558 additional presentations over 19.99 seconds (27.9 FPS) during its first connection.

The physical Controller then reconnected to the same running Host. The Host observed the original connection close and DHT generation 2 enter streaming. Its target returned from 26 FPS before the disconnect to 30 FPS in the new session. Between 15:10:05 and 15:10:15 the Controller reported 280 additional decoded and presented frames in 10.015 seconds (28.0 FPS). The Host reported zero encoding and send failures in that window. At 15:10:25 the Controller reported playback paused, and its presentation counter held at 657 while the Host continued sending. The Controller Agent subsequently confirmed that the playback window was minimized with another window in the foreground. No additional 20-second visible interval was measured.

The previous estimator reported 215 ms of queue both for a 216 ms clock offset across a two-hour feedback gap and for 216 ms of real forward queuing. The Host now compares transit with matched feedback bounds. Sparse media can use an available feedback slot immediately. For peers that batch acknowledgements, a one-FPS trial can use the confirmed pacing budget when other transport and playback observations are healthy. A failed trial rolls back and waits before retrying. Physical cross-site long-session qualification remains open.

Windows Debug built and four focused CTest suites passed. The first test run exposed a capture-reset scheduling regression when an arrival timestamp predates the last feedback flush. The recorder now also bounds the deadline from that arrival. In a modeled replay using the 290-second field sample and healthy active playback, the raw signal and the feedback bound alone both held at 1 FPS. With verified one-step trials the target reached 2 FPS at second 4, 4 at second 24 and 30 at second 284. The deterministic tests preserve real 216 ms forward queues, exercise rollback when the additional frames do not reach presentation, and preserve conservative behavior for ambiguous older-peer timing.

An isolated local DHT GUI pair used the initial candidate Host and the previous Controller. After exposing the test playback window and refreshing display activity, the strict desktop capture run passed. It recorded zero synthetic frames, HEVC hardware decode, 331 GUI presentations and zero GUI decode or present failures. The laptop switched from Controller to the tested Host package. The new Host published its current DHT generation. Remote visual and overnight acceptance remain open.

During a subsequent physical two-machine session the laptop Host reported streaming, with transmitted frames advancing from 3,368 to 4,466. The applied target was 30 FPS. Receiver decode samples reached 27–28 FPS and the Host reported zero encoding and transmission failures. This sample covers active streaming; overnight behavior and the operator's picture-quality comparison remain open.

PR #21 review reproduced two additional Host-side timing cases. Presentation-aware peers now confirm each recovery increase even when a prompt ACK makes the network stable. One bounded feedback batch can wait for the serial sender to register its in-progress handoff, preserving the original ACK time and batch identity. Feedback predating handoff cannot acknowledge a future packet, and reconnect discards pending feedback.

The Controller publishes GUI progress every 250 ms. A frame-ID gap at one sample can coexist with full delivery. Recovery trials now use decoded and presented throughput over the observation window, including when testing with delayed ACKs.

## 2026-12-01 — QSV HEVC desktop GPU input

The HD 530 probe previously rejected BGRA. The local candidate opens QSV HEVC with NV12 and can use the Intel device for the WGC frame pool on a hybrid laptop. The selected monitor stays on its original output. Windows Debug built; four focused CTest suites passed. Three final hardware runs encoded five GPU-only submissions from a retained 1680x1050 desktop texture, decoded the requested recovery frame and recorded zero main-frame CPU readbacks. An earlier test emitted a mutex warning at process exit; the three final iterations passed within one process that exited cleanly. The isolated DHT GUI pair negotiated HEVC and confirmed hevc_qsv with D3D11 video-processor input, zero GPU input fallbacks, and Controller playback. The serving H.264 Host stayed connected during testing. After deployment, the physical Controller reconnected and negotiated HEVC at the 80% budget. The Host confirmed QSV GPU input with zero input fallbacks, encoding failures and transmission failures at verification. Ryan confirmed the picture looked normal on the Controller. A matched-scene H.264 versus HEVC comparison was not recorded.

The merge review added a planned capture restart when the encoder changes devices, restored Desktop Duplication as the first fallback after a preferred Intel WGC session fails, and made WGC shutdown drain in-flight frame callbacks. The revised Debug build passed all four focused suites, including regression cases for the restart and fallback. Three separate hardware test processes each encoded the retained desktop texture and exited cleanly. An isolated DHT GUI pair using the revised Host and the deployed Controller binary confirmed HEVC QSV GPU input, zero input fallbacks, and visible playback. The physical two-machine visual check above used the preceding build.

During a Host-initiated encoder device change, source-activity messages omit the optional v1 capture status until the Controller acknowledges presentation. The Host fences input throughout the restart. A real capture failure or the existing five-second presentation deadline publishes unavailability and requires control to be re-armed. This preserves compatibility with Controllers that only anticipate display switches requested by the user.

## 2026-12-01 — HEVC bitrate budget

Raised the Host HEVC target and floor from 70% to 80% following reported desktop softness. At 1080p30 the configured target rises from 3483 to 3980 kbps. Windows Debug built, both focused encoder CTests and all six comparison-tool cases passed. The diagnostic x265 round trip passed. The hardware HEVC round trip skipped after encoder open failed on this Host. The local DHT dual-GUI run passed strict desktop capture and playback on H.264 fallback (298 encoded, 297 transmitted, 245 presented). The screenshot check accepts the current and legacy window titles. The later QSV deployment and Controller visual check are recorded above.

## 2026-11-26 — Codex is not a required independent reviewer

Ryan restated that independent reviews must not use the earlier Codex CLI convention. This confirms the 2026-11-17 change to an independent read-only subtask in D8 and D11. Commit, PR and merge are not blocked on Codex or on access to OpenAI/ChatGPT.

## 2026-11-26 — Pointer geometry diagnostic logs

Added low-frequency Host logs to capture the runtime-internal values needed to test the constant horizontal pointer offset hypothesis, without changing mapping or injecting input.

- `Runtime pointer geometry` fires on capture GetDesc/start/rebuild, when the stored input geometry or capture region actually changes, at the first valid session geometry, and if the input session is rebuilt. Fields include stored origin/size/rotation/revision, active region, selected display id, process/thread DPI context, the GetDesc rectangle at that moment, and virtual-desktop metrics in the current thread context plus a temporary PerMonitorV2 comparison that always restores the previous context.
- `Runtime pointer input sample` records a natural pointer event first after a mapping-input change, then at most about once every three seconds, or immediately if the mapping signature changes. The mapped line is completed later with SendInput dx/dy and the virtual desktop used for normalization when that event is injected.
- Focused formatter and sampling-gate unit tests were added. This does not prove the 384 px origin/DPI hypothesis; it only makes the stored values greppable in ordinary session logs.

## 2026-11-26 — Failed-auth video counters (case B)

On the rejected-auth exit-78 path, Host and Controller flush a single desktop stream stats line tagged `event=connection_auth_rejected` before ICE closes. It reports current counters even with closed media in default desktop mode. The waiting Host heartbeat is unchanged. The Ninja Debug build and both focused formatter tests passed without publication; live case B was not run.

## 2026-11-26 — Isolated Debug GUI for one-machine Controller testing

The previous single-machine CLI pair showed authenticated default capture, encode, transmit and decode. GUI startup and painting were blocked because the password panel read the ordinary settings before the credential override. The local implementation now claims a fresh user-only Windows directory before process logging, binds the GUI to its explicit INI, and reads the test credential on private Controller start. Current-user status includes the worker PID, playback generation, painted frame ID and draw count. See [D15](DECISIONS.md#d15--desktop-video-is-a-session-default-not-a-startup-action).

Windows x64 Debug built in the original build tree with `-NoPublish`. All 72 focused case executions passed (40 Debug runtime, 27 offscreen GUI, one DXGI result classifier and four Release parser cases). The private INI sentinel, exclusive owner-only directory, ordinary startup defaults, fixture smoke guard and stale/deferred draws are covered. Evidence is under `build/reports/private-gui-20261126/`.

The first independent review found two High and two Medium issues. The November 26 repair removes the unsupported native style prerequisite, disables clipboard negotiation and demand in private workers, isolates Qt logging before GUI initialization, and rejects overflowing time limits. The new Debug build passed 83 focused case executions and the launcher dry-runs. Hidden Qt 6.2.4 HWND creation passed with both permitted first-show commands, without showing a window. One earlier ordinary fake-clipboard transfer timed out with a longer temporary path; it passed with a short workspace temp path, including on the final build. See `build/reports/private-gui-fix-20261126/implementation-detail.txt`.

At the end of that repair, independent review and live idle/paint checks were pending. The repair itself ran without a status listener or live pair.

The operator subsequently observed a nonactivating idle pass. In the paired run, the Host transmitted about 1,954 frames and the Controller wrote about 1,797 to its direct pipe. Its D3D11 canvas reported occlusion under the foreground windows, the decoder stayed unopened and the painted frame ID and GUI present count stayed at zero.

The private Debug window now preserves Z order and its D3D11 canvas skips the top-level coverage scan. The local Debug build and 31 focused cases passed, including hidden native placement with both allowed first-show commands and the DXGI result classifier. Evidence is in `build/reports/private-gui-paint-20261126/`. Live painting with this executable remains pending. The check requires two increasing painted frame IDs and GUI present counts within one playback generation and one stable, nonzero worker PID while the user's window keeps foreground ownership.

The subsequent foreground repair sets the native no-activation style, places the private presenter behind the foreground app before show, and suppresses its playback hints. A child fixture on a separate Windows desktop observed the overlapping sibling above the presenter at its first visible placement for both supported show commands. The Debug rebuild, 26 focused cases and 16 launcher dry-run cases passed. The dry-runs supplied an empty fixture ICE file. Live two-frame acceptance for this build remains pending. Evidence is in `build/reports/private-gui-highs-20261126/`.

## 2026-11-25 — Desktop video without a smoke flag

- Local fix against `21019d7`, not a release. The runtime used one smoke bit both to run the real media pipeline and to assert frame counts on timed exit. The GUI also applied a false startup default over its initially checked form; machine-code buttons then overwrote the choice, while supervised starts could leave video off. The connected video path now defaults on, both buttons preserve the choice, and the file-preview timer no longer polls an idle GUI. Authenticated data-channel admission and the real capture/encode pipeline were not replaced.
- Explicit `--no-desktop-video` disables local capture/desktop media and GUI frame pipes. DHT-only validators request it on both roles; the Debug Host launcher retains its strict real-capture gate. QA launchers and legacy smoke profiles retain their explicit checks. See [D15](DECISIONS.md#d15--desktop-video-is-a-session-default-not-a-startup-action).
- After the first independent review, fixed profile propagation, legacy maintenance replay, timed Controller evidence, older-runtime launcher arguments and file-preview isolation/throttling. A waiting Host now sleeps on a channel/stop wake, and skips the large periodic video report before media admission unless it is a timed diagnostic. This is a source-level idle-work reduction, not a measured CPU or disk result.
- First repair validation: Windows Ninja Debug desktop and focused targets built without publication; three CTest suites, 14 offscreen cases, ten supervisor argument cases, two conflict cases and both DHT dry-runs passed. The second review still found an unsafe manual legacy Host Wait, pre-draw GUI receipts and a diagnostic-dependent preview lifecycle.
- Second repair: manual Host Wait with `-RuntimeExe -NoDesktopVideo` is refused before launch. Other opted-out GUI launches use the explicit disable flag; CLI validators retain the old-readable profile. Deferred Qt/OpenGL submissions do not advance presentation feedback until a canvas draw, and only a draw for the current worker/generation can acknowledge a file preview. The bounded local control pipe now carries activation and retirement independently of stderr.
- Final local evidence: six Debug targets built without publication; 3/3 CTest suites, 24/24 offscreen UI cases, the DXGI outcome test, and five repetitions of four focused draw/retirement cases passed. The pipe fixture crossed the actual 4 MiB diagnostic limit before authentication; the retired generation could not be reactivated. Eleven supervisor argument cases, two conflicts, one selected-Host refusal and both DHT dry-runs passed. Logs/XML: `build/reports/video-fix3/`; DHT evidence directory is recorded in `launcher.log`. No old endpoint, native non-Windows build, real driver shader-failure injection, live visible desktop, or positive/zero-media pair counters were tested. Coordinator review and real-machine acceptance remain open.

## 2026-11-25 — Close the HEVC assessment pull request

Ryan closed [PR #3](https://github.com/70565912/RedClawDesktop/pull/3) without merge and deleted `cursor/hevc-migration-assessment-6a79`. The assessment described the 2026-11-06 baseline. D10 and the HEVC implementation on `main` (PR #10, v0.1.13) supersede it, so `docs/architecture/hevc-migration-assessment.md` stays out of the tree. The 70% bitrate measurement and HEVC licensing question remain open. See [D10](DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback).

## 2026-11-25 — Clipboard candidate rollout blocked before handoff (M10-T03)

- Ryan authorized Controller replacement, then Host replacement, dual-machine image acceptance, source publication and Host checkout synchronization. Local Controller status was fresh (`streaming`, connected, channel open, runtime running); a lack of visible processes in the restricted execution environment was not interpreted as a stopped Controller.
- The independent candidate publication request was refused by PowerShell's script-signing policy (`publish.ps1` unsigned). The standard local Controller identity check could not access CIM, and the current-user workspace-control pipe returned access denied. No candidate or independent maintenance handoff was verified, no process was stopped, and no Host operation was sent. Both endpoints were left unchanged. This execution environment also exposes `.git` as read-only; source publication was not attempted because dual-machine acceptance did not occur.
- Resume with an authorized execution environment and the approved runtime-maintenance path; retain the old live session until independent recovery is verified. The 2026-11-24 local build and 39-case regression remain the existing evidence, not a substitute for target-app image acceptance.
- The operator subsequently closed the Controller and published the candidate through normal local PowerShell after verifying script provenance. The stopped Controller status and original runtime path were confirmed. The complete 345-file candidate matched the tested executable (`42ac7c43979c24e02953cc1fc4d311cf051a0c443f410ffeaa51f7fa7d074e91`) and passed its independent `--help` probe. A separate 345-file staged copy and the original manifest were verified before switching the stopped local `release/Debug` directory; both the installed and `release/Debug.rollback.clipboard-20261125` manifests verified after the swap. The candidate is retained separately. Controller interactive restart/reconnection, Host deployment and real image acceptance remain pending; no remote operation or source publication occurred.
- After the operator restarted the Controller, a fresh 2026-11-25 run manifest confirmed the verified candidate and status was `streaming`, connected, channel open, runtime running. The read-only availability check against the new current-user workspace-control endpoint still returned access denied in this execution environment. The Host was not updated or restarted and the existing connection was retained. Mixed-version reconnection is observed; target-app paste and new/new acceptance are still pending.
- Ryan then started the peer Host from `candidate-user` with ordinary permissions and asked for the serving Host to be closed. The close targeted only the maintenance-context Host and excluded `F:\RedClawDesktop\candidate-user`. The Controller dropped to `dht_waiting` with `remote_revision=0`, then adopted a new record: revision `1795485641678` → `1795597324929`, `fetch_hits` 2 → 4, ICE connected. The new Host executable matches `42ac7c43979c24e02953cc1fc4d311cf051a0c443f410ffeaa51f7fa7d074e91` and its terminal is not elevated. Phase stayed `channel_open` and the sampled presentation count did not advance, so real picture acceptance is still pending.
- The later Controller runtime adopted Host revision `1795597763942` with ICE connected and the media data channel open. Desktop phase then failed as `receive_startup_stalled`: `media_fragments_received=0`, decoder `unopened`, `gui_presented=0` after the 20-second first-media deadline. Host ICE `55000` and DHT `64982` got the session up; they did not deliver a video frame. Host capture/encode/transmit counters were not sampled.
- Ryan then accepted the live two-machine session: a locally copied image pasted into the edit box, and text and file paste transfer both succeeded. That closes the pending target-app image, text, and file acceptance for this candidate. The 2026-11-24 Debug build, 39 focused clipboard cases, and production-code review remain the automated evidence; no further source change followed this acceptance.

## 2026-11-24 — Clipboard image format normalization (M10-T03)

- Field diagnosis: the Controller logged two DIB/DIBV5 offers (`formats=48`) and shortcut requests at 17:51/17:52 which the Host cancelled with `clipboard_native_read_timeout`. The later confirmation-gated file request (`formats=64`) finished successfully. The operator's subsequent copy of the same image had Windows clipboard sequence 2377; Win32 enumerated CF_HDROP, CF_BITMAP, CF_DIB, CF_DIBV5, `image/png` and other image aliases, while the Controller published only the file bit for that exact sequence. The earlier timeout does not prove which format the target application requested.
- Normalize a native image copy with incidental file representation to image content; explicitly cut files and file-only copies retain confirmation. Snapshot selection is bound to the advertised bits, refuses incidental file roots for plain demands, preserves both advertised DIB representations, and maps `PNG`/`image/png` to one wire kind. Add sanitized mixed-selection and image query/read diagnostics. Capability 5, wire messages, focus/input lease, confirmation and move receipts remain unchanged. See [D7](DECISIONS.md#d7--capability-5-clipboard-requests-always-end-visibly).
- Local validation: the final VS2022 x64 Debug application build passed through `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`; the output is `build/ninja-x64/src/Debug/redclaw_desktop.exe`. The independent final production-code review found no blockers or majors after the two minor findings were addressed. Final focused CTest (`ctest --test-dir build/ninja-x64 -C Debug --output-on-failure -R '^(redclaw_clipboard_(demand_integration|demand_liveness|payload_integration|paste_guard)_tests)$'`) passed all four suites / 39 cases (20 demand integration, 14 liveness, 3 payload, 2 paste guard; 18.15 s). The new format-selection, no-unconfirmed-files, image-format/PNG-alias clone and bidirectional data-object read cases passed. The separate existing file receiver suite also passed. A longer workspace temporary root initially failed snapshot creation and caused 13 demand-suite failures; rerunning with a short workspace-local `build/t` TEMP/TMP resolved all of them without a production-code change. The final CTest output is `build/ninja-x64/Testing/Temporary/LastTest.log`; guarded build logs are `cmake-20261124_184508_626_ff4b43` and `cmake-20261124_190434_516_cf9c44` under `build/reports/cmake-guard/`. `git diff --check` passed before the final test run.
- Limits: the separate isolated native mixed-format fixture could not create its own window station (Win32 error 5), and a later read-only OLE clipboard query was denied (`0x80070005`); neither is a pass. The Qt workbench test linked but `windeployqt` failed querying `qmake` (3221225794), so that suite was not run. Direct `CF_BITMAP`/TYMED_GDI consumers are diagnosed rather than newly implemented; an old source can still omit the DIB representation. No serving runtime was replaced, package published, remote state changed or source pushed. Real target-app image paste and mixed-version application consumption remain unverified; next step is safe two-device candidate deployment and actual screenshot/dialog, file copy/cut and reconnect acceptance.
- Ryan removed the mandatory separate branch/PR and separate explicit `main` push/merge approval requirements. Work in the current branch is allowed; D11 validation and platform permission boundaries remain. See updated [D5](DECISIONS.md#d5--root-charter-branch-and-pull-request-scriptable-acceptance-fresh-reviewers).

## 2026-11-20 — Clipboard paste transaction ownership (M10-T03)

- In the two-machine incident, five Controller shortcut requests from 17:28–17:30 produced three 15 s timeouts, one source-change cancellation and one successful Host injection. In the 17:20–17:30 log window the Host logged 356 offer installations, 346 install retries and 345 busy rejections. A cancelled native request kept reinstalling an unbound clipboard object, displacing the explicit shortcut installation. A shortcut also re-captured an unchanged source with a fresh token.
- Reuse the source offer for an unchanged Windows clipboard sequence; stop a recovered capture retry. Cancel a rejected operation without reinstalling its object until the shared reservation and transfer slot are idle. Fence native installation retries and completion by their request identity and actual clipboard ownership. A candidate cannot start a native demand before it is adopted, and a stale restore cannot overwrite a newer local copy. The wire protocol and capability 5 stay unchanged. See [D7](DECISIONS.md#d7--capability-5-clipboard-requests-always-end-visibly).
- The first transaction fix passed the Windows x64 Debug build and five focused CTest suites. A 331-file independently staged runtime passed manifest and restricted-PATH command-entry checks. PDB and linker artifacts remain in the complete local build staging. The Controller was replaced through the independent worker and its rollback retained. The Host candidate was fully transferred, extracted, hashed and started with `--help`; the administrator terminal's standard maintenance entry rejected plan ownership (`upgrade_plan_owner_mismatch`), and the approved limited task could not identify the elevated target (`upgrade_target_identity_unavailable`). The old Host remained online.
- Mixed-version application test (new Controller, old Host): at 18:29 three Ctrl+V operations reused one offer and completed transport without busy rejections or timeouts. The operator reported all three failed to paste and the dedicated target file was empty. Ordinary typing and right-click paste succeeded. Host log order is install, paste injection, demand, then finish approximately 0.7 s later. The follow-up explicitly fetches text/image contents after shortcut intent and delays the single injection until verified payload, transfer-gate release and native owner/sequence recheck; pre-injection reads cannot count as that shortcut's receipt. Missing readiness or a later native read is bounded. Evidence is under `build/reports/clipboard-paste-transaction-20261120`.
- Final Debug application build and all five directly affected CTest suites pass (74 cases). Four additional clipboard UI cases pass; the foreground-input callback fixture skips when it cannot obtain foreground ownership. The independent review found no remaining blocker. A new complete 331-file candidate was assembled on both machines, hashed and command-entry tested. At Ryan's request the desktop Controller closed cleanly, its original runtime was retained as an independent rollback, and the latest desktop Debug Host began publishing DHT with the existing local connection configuration.
- Final two-machine acceptance, 21:23–21:41 Asia/Shanghai: the laptop Controller and desktop Host ran the same verified candidate (`888f574b371f44ddf7c4c81f000d4d905e2651f80b7fb34f23b255ad9ed951e1` executable SHA-256). Bidirectional Chinese/English text appeared in the target Notepad, including native right-click paste (`b58968b0`, `9c3909f6`). Ryan verified real Ctrl+V and Shift+Insert, increasing the Host target from one to five copies. Host logs for `992648a9`, `91901fc9`, `09feb718`, and `2d65045b` show demand, `paste_inject result=ok data_ready=1`, then `finish error=none` 29–31 ms later. The 23-byte test file (`f3b1b804`) remained confirmation-gated and the target file readback matched the source; Host logs show initial demand, later content read, and successful finish. Transient clipboard-local-change and clipboard-open failures recovered on subsequent requests. The laptop Controller reconnected successfully; the desktop Host is streaming. Actual file and text acceptance passed; source publication and peer checkout synchronization follow.
- Ryan updated [D11](DECISIONS.md#d11--merges-are-gated-on-local-buildtests-github-build-and-test-is-advisory): default builds, candidate updates and PRs use relevant regression suites; full CTest requires an explicit request or a separately agreed release gate.

## 2026-11-18 — v0.1.13 Windows x64 Developer Preview

Package the mainline changes since v0.1.12, including hardware HEVC negotiation, visibility-aware playback, clipboard feedback during reconnect, the Host recovery prompt and the display-switch control fix. See the [release notes](docs/releases/v0.1.13.md) and [GitHub Release](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.13) for assets and checksums.

Both machines passed the Debug display-switch acceptance for PR #13. The Start Control button became available after the new picture and geometry were ready, and the active control grant survived the return switch. A separate 23-minute idle observation produced no new first-pause event on either side. The idle issue remains open.

## 2026-11-18 — Display switch and control readiness (M05-T01)

In the original live reproduction, a switch to a new capture generation produced a Host `no_video` pause while authorization remained valid. After the first new frame, Start Control stayed disabled for at least 26 seconds. The display-switch path now tolerates an initial timeout on the expected generation and the GUI refreshes the control button when the capture wait ends. Host and Controller log the first transition out of active input with bounded, non-payload diagnostics. The independent idle exit did not reproduce in a 106-second visible-window sample before the fix. Its cause remains open and the lease duration is unchanged. See [D14](DECISIONS.md#d14--separate-planned-display-waits-from-input-pauses).

## 2026-11-17 — Match MSVC environment during Debug builds

The desktop Debug Host launch selected a published runtime as stale after the main checkout refreshed source timestamps. Its automatic build combined the configured VS2022 MSVC 14.44 compiler with MSVC 14.51 headers and failed with STL1001. The build wrapper now resolves an explicitly configured MSVC compiler through preset inheritance and initializes its matching Visual Studio developer environment before configure and build. Presets without an explicit MSVC path keep their existing environment.

On the desktop, the standard Debug application build and publication passed. An intentionally mismatched MSVC 14.51 environment rebuilt an input object and relinked the Debug application with MSVC 14.44. The published runtime passed its startup freshness check and a restricted-PATH `--help` probe. The existing startup-freshness fixture passed all 16 cases. A verified pre-publication runtime backup is under `build/reports/debug-build-fix-rollback-20261117-170958`. The Host was not started as part of this check.

## 2026-11-17 — Independent review subtask

Ryan changed the review convention from a separate Codex CLI invocation to an
independent read-only subtask. D8, D11 and the Agent guides describe the updated
workflow. The lead verifies findings and retains development and test ownership.

## 2026-11-17 — Per-machine Debug Host port

The Debug Host launcher accepts an explicit ICE UDP port or an ignored
`local/debug-host-ice-port.txt` override. With neither, it retains the existing
supervisor default. The desktop uses 43000 locally; the laptop uses its own
configuration. The Controller's optional peer-code file remains local. Fixed
machine codes and passwords do not belong in tracked launch scripts.
On the desktop, launcher dry runs verified the local 43000 override, explicit
43001 precedence, unconfigured Host and Controller defaults of 55000, and
rejection of an out-of-range port. The merged Debug application built through
`build.ps1 -SkipConfigure -NoPublish`; the input recovery and remote input
session suites passed 16 and 18 cases respectively. Laptop validation is pending.


As of 2026-11-12 (Asia/Shanghai). The clipboard and mainline sections were written 2026-11-06.

`main` includes the clipboard paste fix at `c8ec2a2` (PR #5). The previous Windows x64 package was published as [v0.1.12](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.12).

Intent and acceptance: [SPEC.md](SPEC.md). Decisions: [DECISIONS.md](DECISIONS.md). Agent gate: [AGENTS.md](AGENTS.md).

## 2026-11-16 — Clipboard feedback during reconnect (M10-T03)

- Session-loss completion used the same callback as approved file progress, so the Controller reopened File/Clipboard during automatic reconnect. The panel now records the interrupted paste while preserving its visibility. Connected paste failures use the existing non-activating playback hint. Input-state acknowledgments and local input pause clear control guidance only. Successful frame presentation clears the persistent frozen-frame warning and preserves the timed clipboard notice, including the first direct frame. See [D7](DECISIONS.md#d7--capability-5-clipboard-requests-always-end-visibly).
- On the laptop, the VS2022 x64 Debug application built with `build.ps1 -SkipConfigure -ConfigurePreset vs2022-x64-local -Target redclaw_desktop -NoPublish`. With a workspace-local temporary directory, 186 connection UI cases and 11 clipboard demand cases passed. The workspace-control suite passed all 21 cases under the normal Windows user with a workspace-local temporary directory after five legacy snapshot cases failed to create files in the sandbox. The two new regressions and two existing playback-hint cases also passed five offscreen repetitions. Evidence: `build/reports/clipboard-reconnect-overlay-*.log`.
- After the input-status and first-frame review fixes, the laptop Debug build and both CTest suites passed again. The four focused Qt cases passed five offscreen repetitions, including the assertions that input-status and frame updates preserve the clipboard hint. All five `ClipboardDemandUi` cases also passed. Evidence: `build/reports/clipboard-reconnect-overlay-review-*.log`.
- The final application code at `1dccc89` passed all three focused suites on the laptop (218 cases). The independent re-review found only a minor issue: a new click while control is inactive can replace a clipboard notice with control guidance. The paste result is still available in File/Clipboard.
- Ryan approved the change-based validation scope in [D11](DECISIONS.md#d11--merges-are-gated-on-local-buildtests-github-build-and-test-is-advisory). This Controller-only UI fix uses the single-machine Windows build and regression gate. The desktop Agent could not start its shell and has no build or test result for this revision.
- The regression simulates Controller runtime messages and checks the actual floating windows, including a closed or open file panel through recovery. Live two-machine reconnect and native paste were outside this local validation.

## 2026-11-10 — Runtime logs go to files (M10-T02)

- Remove the runtime log card and its copy and clear actions from the connection pages. Remove the diagnostic log displays from the workspace. Connection progress and actionable errors remain visible. The existing diagnostic writer still records GUI and runtime messages in the rotating local files. See [D9](DECISIONS.md#d9--show-connection-status-and-write-runtime-logs-to-files).
- The Debug application built through `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`. An isolated GUI run returned home and exited successfully. The home and Host waiting snapshots show the connection controls with no log card, and the GUI diagnostic marker appears in the file log. Evidence is under `build/reports/ui-file-log-20261110`.
- With a workspace-local test temporary directory, all 42 focused connection, workspace, and diagnostic writer cases passed. The D3D11, file logger, and structured redaction CTest suites also passed. The broader UI run in the default environment hit filesystem and Windows credential or registry restrictions. The running Host was not replaced.

- The independent Debug candidate passed a 345-file manifest check and a restricted-PATH startup probe. CIM could not verify the running Host from the build environment, so the maintenance worker did not take ownership. The existing Host continued DHT publication in standby.

## 2026-11-09 — Host input recovery prompt (M05-T03)

- The prompt runs on the Host runtime thread. Its native title bar could enter a modal system-menu loop and stop the thread from draining remote input. The prompt now uses a fixed window with a **关闭提示** button. It still activates on the existing qualified stall and closes on focus loss, user dismissal or context revocation. See [D12](DECISIONS.md#d12--keep-the-host-input-recovery-prompt-modeless).
- Local Debug build passed with `build.ps1 -SkipConfigure -Target redclaw_desktop -NoPublish`. CTest passed all 34 cases across `redclaw_input_recovery_tests` and `redclaw_remote_input_session_tests`. A hidden-window Win32 probe using the production window procedure confirmed that posted keyboard and system-menu commands return and that separate mouse-down and mouse-up messages dismiss the prompt through the close button.
- The Debug executable passed `--help` with the locally installed Qt runtime. Standalone packaging stopped at `windeployqt` because its `qmake` child exited with `0xC0000142`. The running Host was left in place.
- The follow-up adds **关闭原窗口**. The Host posts `WM_CLOSE` to the verified original window after the user clicks. The prompt confirms observed closure or reports a failed or unconfirmed request. The Debug build and both focused CTest suites passed again. The Win32 probe verified that no close is sent before a click, that the intended target closes while another window in the same process stays open, and that an ignored request is reported as unconfirmed.
- The separate 345-file Debug candidate passed the complete bundle manifest, executable hash and standalone `--help` checks after Qt deployment with the configured `qmake`. Evidence `E-M05-RECOVERY-20261109`. The current environment did not identify a serving Host to replace. Runtime handoff, publication and media remain unverified.
- Ryan authorized a local replacement conditional on RedClaw being stopped. Process enumeration in the execution session returned no results, and the new 345-file bundle was installed in `release/Debug`. The full 345-file old bundle was retained and rehashed, and the installed executable passed `--help`. Evidence `E-M05-LOCAL-SWAP-20261109`. The standard Host launcher stopped at `Get-NetRoute` because this environment denied CIM access. A later check showed that the empty process list did not establish that the original Host had exited.
- The Debug Host CMD delegates to that launcher. An explicit-binding retry reused the previous active Ethernet address, but the controlled GUI could not open its Debug control pipe. The installed binary then started the ordinary Host runtime with the same binding and the existing Debug DPAPI credential file. It remained in `dht_waiting` with a failed UDP listener and zero publications. Controller connectivity and media remain unverified.
- Subsequent live sampling distinguished two Host instances. The original GUI continued writing status and reported `streaming`, while its real media counters stayed flat across a five-second sample and the runtime log had stopped advancing. The new instance still had zero publications. Its selected DHT port differed from the original listener port, and no address-in-use alert was recorded. The old runtime's liveness and any effect on the new listener remain unverified.
- After explicit authorization, the original and duplicate Host windows closed through their normal UI and both runtimes reached `stopped`. The installed Debug Host restarted in the interactive desktop with the original code and binding. A single Host window remained, remote input was allowed, and DHT publication and Controller reconnection succeeded. Over six seconds the new Host advanced real capture, encode and transmit by 584, 185 and 184, with zero synthetic frames or capture, encode and transmit failures in that window. Evidence `E-M05-HOST-RESTART-20261109`. The restart changed both instance count and launch context, so the previous DHT failure cannot be attributed to either factor alone.
- In the live session, the operator clicked **关闭原窗口** and reported that Windows denied the close. This prompt is emitted only when `PostMessageW(WM_CLOSE)` fails with `ERROR_ACCESS_DENIED`. The Host GUI log records a non-elevated launch. A target at higher integrity could explain the denial, but the target's integrity was not observed. Local same-permission close validation still passes. Closing the reported window remains unverified.
- Developer check on a rebuilt Host: after the adapter-properties window triggers the prompt, press Ctrl+Space with the prompt focused. Confirm that no title-bar menu opens and the pointer still moves. Click **关闭原窗口** and check the actual dialog and reported result, then verify that an ordinary window receives input.

## Clipboard paste fix, on main

Squash-merged as `c8ec2a2` (PR #5), from `ce0990fd`. Decision: [D7](DECISIONS.md#d7--capability-5-clipboard-requests-always-end-visibly). [Release notes](docs/releases/v0.1.12.md).

- Root cause. With capability 5, the Host injects the fixed Ctrl+V right after it installs the offer, before any bulk transfer exists. Injection went through `RemoteInputSession::paste_verified_clipboard`, which only works while a transfer gate is held. So every Host shortcut paste failed with `clipboard_input_revoked`. The Controller only showed the error in the hidden file panel. That is why no four-key paste inject reached the Host.
- Contributing liveness defects, all silent before:
  - A stopped native port (listener failure, queue overflow, exception) stayed dead for the whole session.
  - Clipboard capture and `OleSetClipboard` were not retried while another program held the clipboard open, so the Host kept a stale `RedClaw.ClipboardOffer.v5`.
  - A Host demand with a stale token, or one that hit a busy slot, was dropped without a reply.
  - Unanswered reservations and shortcut waits had no bound.
- Fix:
  - `paste_shortcut_clipboard` injects the shortcut paste. It is bound to the eligibility revision and refused while a transfer gate is held.
  - Every request the session cannot serve gets a `kCancel` with an error code.
  - A text or image reservation with no peer reply is released after 15 s, which ends a blocked `GetData`.
  - A shortcut capture that does not answer fails after 5 s.
  - Failed offer sends are retried.
  - A dead native port restarts with a 1 s to 30 s backoff.
  - The native port retries capture, install, and listener registration.
  - The Controller UI shows every refusal.
  - Runtime lines starting `Runtime clipboard role=` and the GUI line `Clipboard shortcut intercepted` log state changes, never payloads.
- Automated: `redclaw_clipboard_demand_liveness_tests` (11 cases) and `RemoteInputSessionTests.ShortcutClipboardPasteNeedsNoTransferGateButStaysRevisionBound`. Both run in the unit CI. On Linux with a capability shim, all 11 liveness cases passed on the fix, and 10 failed against the previous session code. PR #5 CI jobs `build-and-test`, `hint`, and `docs-guard` passed (Actions runs [42169935054](https://github.com/70565912/RedClawDesktop/actions/runs/42169935054), [42169935102](https://github.com/70565912/RedClawDesktop/actions/runs/42169935102), and [42169935053](https://github.com/70565912/RedClawDesktop/actions/runs/42169935053)). Ryan confirmed bidirectional Controller-to-Host clipboard paste on live two-machine Debug builds of `ce0990fd`, now on main as `c8ec2a2`. The Windows Release portable package and its publish-step smoke are produced later and are not part of this preparation.
- Run locally: `cmake --build --preset debug-local --target redclaw_clipboard_demand_liveness_tests redclaw_remote_input_session_tests`, then `ctest --test-dir build/vs2022-x64 -C Debug --output-on-failure -R "clipboard_demand_liveness|remote_input_session"`.
- Procedure written with the fix:
  1. Copy text on the Controller. The Host log shows `event=offer_received`, and then `event=port offer_installed`.
  2. Focus a Host text field, take input control, and press Ctrl+V, right Ctrl+V, and Shift+Insert. The text appears on the Host. The Host log shows `event=paste_inject ... result=ok`.
  3. Use Host right-click paste. The text appears, or the app returns within 15 s.
  4. Any failure is shown in the Controller file/clipboard panel with a reason.
- Rollback: revert `c8ec2a2`, or redeploy the previous Debug binaries on both machines. The wire messages are unchanged, so mixed old and new builds still connect. Shortcut paste needs the new Host build. With an old Host it still fails as before, but a new Controller times out and shows the failure.

## HEVC preferred codec, on a branch

Decision: [D10](DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback) (Ryan, 2026-11-11). Branch `cursor/hevc-preferred-codec-5649`, pull request against `main`, not merged. Ryan has run two rounds on his machines; the latest build on the branch has not been run there yet.

- Wire: optional `StreamControlMessageV1` fields 92–94 (`video_codec_version`, `video_decode_codecs`, `video_hardware_decode_codecs`; bit 0 H.264, bit 1 HEVC). Missing fields mean an older peer, which gets H.264.
- Controller: probes FFmpeg decoders and D3D11VA H.264/HEVC decode profiles at startup and advertises them on every Hello/Capabilities. Log: `Runtime video decode capabilities`.
- Host: waits up to the existing 3 s viewport grace for the report, then selects the codec (`HostVideoCodecNegotiatorV1`, `src/protocol/src/video_codec_negotiation.cpp`). Log: `Runtime video codec negotiated ... codec= reason=`. If the HEVC hardware encoder fails to open, the Host falls back to H.264 for the rest of the process. If a reconnecting peer cannot decode HEVC, it rebuilds as H.264 (`Runtime video codec renegotiation`). If a later report makes HEVC eligible, it rebuilds as HEVC (`from=h264 to=hevc`).
- Encoder: automatic HEVC never opens libx265. HEVC target and floor = 70% of H.264 (unmeasured). Requested HEVC keyframes are forced to IDR; on x265 this needs `open-gop=0` too, otherwise x265 emits CRA. The new integration test caught that.
- Rollback: `--stream-video-codec h264`, profile `stream_video_codec=h264`, or the GUI "Video codec" selector. Or redeploy the previous build on either side; mixed versions negotiate H.264.
- Checks run in the Linux authoring environment, with scratch builds against Ubuntu FFmpeg 6.1 (not MSVC):
  - `redclaw_video_codec_negotiation_tests`: 12 passed.
  - `stream_control_protocol_tests`: 24 passed.
  - Capture bridge and low-latency profile tests: passed.
  - `redclaw_ffmpeg_roundtrip_integration_tests` portable set, including the new libx265 IDR case: 5 passed.
  - `test-compare-video-codec-baseline.py`: 3 passed.
  - `src/main.cpp`, the GUI, and the Windows D3D11 probe were not compiled there; Windows CI on the pull request is the build check.
- Live two-machine test of the first build (Ryan): negotiation, fallbacks, reconnect, reverse direction and mixed versions passed. It found the HEVC send pacing cap stuck at the sent rate (about 1.3 Mbps against a 2.7 Mbps encoder target). Cause from code reading: probes need non-application-limited samples, which low-bitrate HEVC frames rarely produce. Fix on this branch: a demand floor on the cap (125% of target, or the encoder max), drained below only by queue, loss or RTT evidence and restored after a 2 s hold. Not yet rerun on Ryan's machines, so the live effect is unmeasured.
- Same follow-up: the Host encoder capability log now separates `compiled_hevc_*` from `probed_hevc_*` (real encoder open), and the baseline analysis skips leading zero-capture-time frames with a count. Details in [DEVLOG](docs/logs/DEVLOG.md).
- Retest of `41b60846` (Ryan): the pacing fix works. HEVC sent 0.72x the H.264 bitrate at equal FPS, and the cap never went below the floor.
- The same retest found a Controller problem on the Optimus laptop (Intel HD 530 drives the display, GTX 960M is the second GPU). The presenter and decoder shared one D3D11 device. GUI present preparation stalled for 440–475 ms, the 2-slot shared-memory ring fell behind, and the GUI sent 298 `shared_memory_sequence_gap` keyframe requests (6 under H.264). Changes on this branch, all independent of the codec:
  - The GUI decoder has its own D3D11 device on the presenter's adapter. Frames reach the presenter through three keyed-mutex shared textures (a GPU copy, not zero-copy). When every slot is busy, that frame is skipped for display only; decoding continues.
  - The frame ring has 6 slots (layout version 4). Gap keyframe requests are coalesced to at most one per 500 ms.
  - Presentation stops while the window is hidden or minimized or the display is off, and probes every 250 ms while occluded. Each D3D call in present preparation is timed, and calls over 50 ms are logged.
  - The presenter uses the adapter that owns the window's monitor, otherwise the first adapter with outputs. The HEVC decode probe uses the same choice. Adapter name, vendor and LUID are logged.
  - After 5 ring-overrun episodes within 30 s on HEVC with no network loss, the Controller stops advertising HEVC. The Host then renegotiates to H.264 and logs `reason=controller_hevc_decode_overload` (new optional wire field 95).
  - Linux checks: flow-control tests 12/12, codec negotiation 19/19, stream control 24/24. Windows-only code passed a MinGW syntax check only. The Windows build, the ring tests and the shared-texture test rely on CI. Nothing in this round has run on Ryan's machines yet.
- Adapter rule changed the same day (Ryan, 2026-11-11, after `c4fb829`): HEVC is probed only on the adapter that owns the window. If it cannot hardware-decode HEVC, no other adapter is tried and HEVC is left out of the decode report, so the Host sends H.264 (`peer_no_hevc_decoder`). The GUI passes the window adapter as `--present-adapter-luid`. Moving the window to another adapter's monitor does not renegotiate; restart the session. There is no cross-adapter copy. Linux: flow-control tests 20/20 and the negotiation test that covers the report. Not yet run on Ryan's machines. Details in [DEVLOG](docs/logs/DEVLOG.md).
- Shared-surface present on the same laptop (`b89a396e`, Intel HD 530): `CreateVideoProcessorInputView(shared)` returned `0x80070057` because the NV12 slot used `D3D11_BIND_SHADER_RESOURCE` only, and the GUI stayed on the CPU transfer path. The bridge now prefers render-target plus shader-resource, then render-target, then no bind flags, and keeps the first set whose video-processor input view succeeds. The 5 s stats line logs `shared_texture_bind`. A first-present `CreateVideoProcessor` of 53.7 ms stays over the 50 ms log line; the threshold is unchanged. Not yet rerun on the laptop.
- Codex review of `838bf86` (2026-11-12, Ryan approved all seven fixes):
  - A published shared decode slot is not overwritten until the presenter releases that frame. Before, a GUI stall could show newer pixels under the old frame id.
  - Frames discarded locally while waiting for an IDR no longer count as network loss, so the HEVC overload fallback can fire.
  - A shared-texture failure keeps decode on the display adapter with CPU transfer, instead of FFmpeg's default device.
  - Each session start rebuilds the presenter device if the window's adapter changed.
  - A running H.264 encoder is rebuilt as HEVC when a later peer report allows it.
  - Restoring a hidden, minimized, occluded or display-off window after skipped frames requests a keyframe.
  - HEVC takes 70% after the 20,000 kbps H.264 ceiling, so its maximum is 14,000 kbps.
  - Linux: flow-control 24/24, negotiation 21/21, encoder profile tests pass. Not yet run on Ryan's machines. Details in [DEVLOG](docs/logs/DEVLOG.md).
- Needs Ryan's machines: the on-device checklist in the pull request and [HEVC bitrate measurement](docs/testing/hevc-bitrate-measurement.md), including the laptop Controller checks for this round.

## 2026-11-12 — Pause Controller decode while presentation is paused (M02-T03)

Local follow-up at base `0c96a109` on `codex/pause-decode-while-hidden`. This run does not push, open a PR, merge, publish or start/stop a RedClaw application. The laptop display-off overload reports in the task are design inputs, not reproduced measurements.

- Implements review P1 items 1–6: independent visibility transitions/occlusion polling; GUI O(1) ring discard with local runtime eligibility; queued-request cancellation and recovery suspension; post-resume sequence/reference boundary with IDR-submission/output distinction; optional feedback-validity intervals; one rearmed HEVC hardware trial under amended D10.
- Local ring layout is v5; network fields 96–100 are optional v1 feedback validity. Updated Hosts exclude paused/recovering/transition-spanning samples. Older Hosts retain legacy adaptation and may temporarily reduce FPS on wake. Sender pause/throttle remains deferred to 4.4; only a typed local hook exists.
- D3D11 covers display power, hide, minimize and DXGI occlusion. Qt/OpenGL cover hide/minimize explicitly; display-power and full-occlusion detection for those fallback presenters are excluded.
- Validation passed locally with VS2022 VsDevCmd imported (x64 host/target), after a fresh CMake configure, correction of the generated Ninja/MSVC Chinese include prefix and clean rebuild,  CMake configure preset `ninja-x64-local` and build preset `debug-local` (Debug). Main application: `build.ps1 -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop -NoPublish`. No application was launched or package published.
- CTest: 8/8 suites passed in 14.58 s: `redclaw_render_playback_flow_control_tests`, `redclaw_render_d3d11_shared_surface_bridge_tests`, `redclaw_video_codec_negotiation_tests`, `redclaw_runtime_options_tests`, `redclaw_helper_direct_frame_shared_snapshot_tests`, `redclaw_protocol_stream_control_protocol_tests`, `redclaw_stream_adaptation_regression_tests`, `redclaw_session_desktop_source_activity_tests`. Command: `ctest --test-dir build/ninja-x64 -C Debug --output-on-failure -R '^(redclaw_render_playback_flow_control_tests|redclaw_render_d3d11_shared_surface_bridge_tests|redclaw_video_codec_negotiation_tests|redclaw_runtime_options_tests|redclaw_helper_direct_frame_shared_snapshot_tests|redclaw_protocol_stream_control_protocol_tests|redclaw_stream_adaptation_regression_tests|redclaw_session_desktop_source_activity_tests)$'`. Generated evidence: `build/pause-decode-ctest-final.log`.
- UI receiver/window checks: `redclaw_ui_d3d11_integration_tests.exe --gtest_filter=DirectFrameReceiver.*:PlaybackVisibility.*`, 2/2 passed, including encoded-payload discard without snapshot/decode, reader acknowledgement, zero-frame resume, rapid toggles and fresh identity on receiver restart. Final incremental Debug build and these UI cases passed after the last UI changes. Evidence: `build/pause-decode-desktop-final.log` and `build/pause-decode-ui-final.log`.
- Docs-guard equivalent: 7 security Python tests, credential scan, required documents, 11 playbooks, all module headings, README entry contract and `git diff --check` passed. Cloud `build-and-test` and `docs-guard` were not submitted because this run is local-only and must not push. Full CTest and full UI integration sweep were not run; checks were focused on the touched path.
- Device and mixed-binary checks remain unchecked in the [PR #10 checklist](docs/testing/hevc-bitrate-measurement.md#pr-10-playback-pause-acceptance-checklist). No CPU/GPU/FPS improvement is claimed without a matched on-device run. Actual display-off/full-occlusion recovery, adapter/driver behavior, old-Host temporary FPS reduction and rolling upgrade/reconnect remain device-evaluation gaps.

### Native-window recreation regression follow-up

- Reproduced `D3D11Playback.NativeWindowRecreationRebindsPresentationWithoutReplacingDecoder` at `5d842cb`: access violation on iteration 0. CDB also caught Qt's `Cannot parent a QObject to itself` assertion during the subsequent native `create()`. The power-registration path called `winId()` from `WinIdChange` after Qt had cleared the HWND, recreating a native child inside the parent's teardown.
- Power registration now uses only `internalWinId()` and waits for a real replacement HWND. Missing native handles keep decode/presentation paused through the same visibility gate, including the 250 ms timer and occlusion-probe path. The existing failing test is unchanged; a separate zero-frame test holds the destroy/create gap across timer ticks and checks that no window/output is recreated before explicit creation and playback resumes afterward.
- VS2022 x64 Debug product build passed through `build.ps1 -Configuration Debug -NoPublish -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop`; UI target rebuilt with `cmake --build --preset debug-local --target redclaw_ui_d3d11_integration_tests`. The final crash test plus both `PlaybackVisibility.*` tests passed 10 repetitions (30 cases). Full `ctest --test-dir build/ninja-x64 -C Debug --output-on-failure -R '^redclaw_ui_d3d11_integration_tests$'` passed all 12 cases, including unchanged decoder-device, output-HWND and present-result assertions. Generated evidence: `build/pause-decode-hwnd-{desktop-build,ui-build,final-repeat,ctest}.log` and `build/pause-decode-hwnd-before-cdb.log`.
- No pause-decode/feedback/HEVC policy changed; 4.4 remains hook-only. Actual display power/full occlusion, mixed-binary evaluation and performance measurements remain unrun. Work remained local to this worktree; no publish or live application/session changes.

### PR #10 review fixes at `4aa8df8`

D11 was recorded in `cdc01b3`; the previous review head `2748350` adjusted the visibility fixture. `cd81b23` was the earlier HWND recreation fix.

- A Controller keyframe request reopens a settled Host desktop as `kStaticPending` and queues a reference IDR from the retained capture. The GUI coalescer preserves a pending resume reason across dependency requests, and runtime recovery starts on a bounded deadline if the GUI notification is missing.
- D3D11 checks DWM cloaking and full window coverage every 250 ms, including with zero incoming frames. HEVC advertisement requires an explicit, enumerated presenter-adapter LUID with a successful probe and decoder pin. Qt/OpenGL, LUID 0, unknown adapters, and pin failures advertise H.264 only.
- The encoder stamps the revision used for codec selection and rechecks the selection after open. Running automatic HEVC falls back when the peer withdraws hardware decode. Confirmed network congestion can drain below the pacing floor after a local-pressure latch. The Windows frame-pipe sample is platform-guarded. The offline bitrate comparator checks the workload seed, scenarios and repetition count. The 70% HEVC scale still respects the 400 kbps interactive floor.
- VS2022 x64 Debug application build passed through `build.ps1 -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop -NoPublish`. All 11 focused CTest suites passed, including all 13 D3D11 UI cases. Five repetitions of five D3D11 visibility, HWND recreation and receiver cases passed, including partial coverage, full coverage and zero-frame resume. The four offline comparator tests, credential check and diff check passed. Local evidence is in `build/reports/pr10-review-*.log`.
- At this PR #10 checkpoint, D11 called for local builds and unit tests on both machines, a clean Codex re-review, on-device acceptance when needed, and GitHub `docs-guard`. See the [current D11](DECISIONS.md#d11--merges-are-gated-on-local-buildtests-github-build-and-test-is-advisory) for the validation scope approved on 2026-11-16.
- Device and mixed-binary sessions, physical display-power and hardware IDR behavior, matched bitrate/quality measurement, the non-Windows build and the full CTest set remain unverified for this follow-up.

### PR #10 second-round re-review fixes (M02-T03)

- Local branch `codex/pause-decode-while-hidden`, on top of `4aa8df8`, D11 and the request-changes re-review of `2748350`. A resumed Controller redraws its last successfully presented picture while awaiting a fresh IDR; unpresented AUs still drain at the pause/resume boundary. A settled old Host can leave that picture visible at the same viewport until it supplies a new reference.
- A negotiated codec change wakes a static Host at the applicable deadline and encodes a retained reference IDR. The GUI authorizes hardware HEVC only on the enumerated monitor owner after probe and pin. D3D11 coverage polls DWM cloaking and subtracts bounding rectangles in Z order; a layered cover counts when alpha is 255 with no color key. Holes in shaped windows can overcount coverage, and non-opaque/per-pixel-alpha/color-keyed layers can undercount it. This is an accepted approximation.
- Geometry requests preserve pending recovery. Resume requests, submitted references and displayable ACKs stay bound to their playback identity. Fully assembled frames dropped locally are counted as reassembled and excluded from wire loss and decode-capacity samples.
- HEVC recovery requires an Annex B IDR (types 19/20). AMF HEVC is excluded from forced-refresh use; NVENC, QSV and diagnostic x265 require the forced-IDR setup, and missing forced IDR output triggers H.264 fallback. Queued audio messages carry the codec report current at send. The comparator requires every planned scene/repetition in each analysis; a subset is allowed only when selected by both plans.
- VS2022 x64 Debug product build passed with `build.ps1 -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop -NoPublish`. All 8 focused Debug CTest suites passed: stream adaptation, codec negotiation, stream-control protocol, playback flow control, D3D11 shared surfaces, desktop source activity, FFmpeg roundtrip, and all 13 isolated D3D11 UI cases. The native-window/visibility/receiver subset also passed separately (5 cases). Six offline bitrate comparator tests, the credential scan and `git diff --check` passed. Evidence: `build/reports/pr10-rereview-round2-{desktop,ctest,ui-focused}.log`.
- Rechecked the previous findings: the resume reason and missed-notification deadline, requested static refresh, monitor pin/failure gate, encoder-open revision recheck, 400 kbps floor, network escalation and non-Windows guard remain in place. The non-Windows build and full CTest sweep were not run.
- At the end of this PR #10 review round, the open gates under D11 as written then were both machines' local builds and unit suites, a fresh independent read-only re-review, mixed-version and hardware acceptance (including idle resume and refresh IDRs), and GitHub `docs-guard`. See the [current D11](DECISIONS.md#d11--merges-are-gated-on-local-buildtests-github-build-and-test-is-advisory) for the 2026-11-16 revision. Bitrate, quality, and performance were unmeasured for this round. No push, publication or live RedClaw process changes.

### PR #10 final review fixes on `efb8950` (M02-T03)

- D3D11 rebuilds the replacement HWND's output before redrawing its retained CPU or GPU picture. Native-window recovery still requests an IDR. A missing native parent client rectangle during mapping no longer registers as full coverage. The poll still clips to valid parent rectangles and counts opaque click-through layered covers.
- Receiver feedback is checked against current playback session, revision and pause state at every reliable-channel send attempt. The reassembler validates all fragments during IDR wait without copying dependent payloads. Complete local discards count as reassembled and genuine incomplete AUs still count as network loss. An HEVC reopen failure or stopped context schedules an H.264 restart through the existing reference-refresh path.
- The four reported D3D11 tests now raise topmost fixtures and wait up to two seconds for the mapped, exposed client and the active playback callback. The desktop baseline passed at `efb8950`. The laptop-specific failure and the fix on that machine remain unverified.
- VS2022 x64 Debug built with `build.ps1 -SkipConfigure -ConfigurePreset ninja-x64-local -Target redclaw_desktop -NoPublish`. Focused `ctest --test-dir build/ninja-x64 -C Debug --output-on-failure` passed all 13 selected suites, including all 13 D3D11 UI cases. The four reported cases passed five consecutive repetitions (20/20). Evidence is in `build/reports/pr10-final-desktop.log`, `pr10-final-ctest.log` and `pr10-final-d3d11-repeat.log`.
- The encoder tests cover restart classification, including a failed reopen and a stopped encoder. Hardware reopen fault injection, live feedback retry, mixed-version/device acceptance and the laptop rerun remain open. The existing D10 and D11 decisions apply.

### PR #10 keyframe send follow-up (M02-T03, 2026-11-13)

- Finding 1 fixed in this commit: first sends and retries consume keyframe requests whose playback session or revision has changed or whose playback is paused. Consumed requests are neither sent nor requeued.
- Finding 2 accepted in [D10](DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback): the coverage poll does not detect non-layered `WS_EX_TRANSPARENT` windows that paint opaque rectangles as full covers. Coverage code is unchanged.
- The VS2022 x64 Debug application build passed without publishing. The runtime options, stream-control protocol and desktop source activity CTest suites passed, including the new keyframe send identity regression. Live sessions were not exercised.

### PR #10 capture-retry send exemption (M02-T03, 2026-11-13)

- Manual `user_capture_retry` keyframe requests are exempt from the playback session/revision/pause send fence. The GUI no longer stamps or drops those requests when playback is unmapped, paused, or on a different session. Ordinary resume/recovery keyframe requests and receiver feedback stay fenced.

## Mainline

- PR #4 (`eca4b31`) is merged: root `SPEC.md`, `PROGRESS.md`, `DECISIONS.md`, and the root `AGENTS.md` onboarding gate.

- `40b80cc` is the merge of PR #1, "Remove the Connection overlay log and clean logs on startup" (https://github.com/70565912/RedClawDesktop/pull/1). Author Ryan Chen. Merged 2026-11-05 14:46 UTC (2026-11-05 22:46 Asia/Shanghai).
- The floating Connection panel no longer shows the scrolling runtime log. Progress, pairing, handshake, live link, path and picture status, and reconnect/disconnect stay. The connection page keeps its own log. Diagnostics stay in capacity-limited files. The same behavior is described in [README.md](README.md) and the 2026-11-05 section of [PROJECT_STATE.md](docs/runtime/PROJECT_STATE.md).
- PR #1 checks that completed before merge: `docs-guard` success, `hint` success, `build-and-test` success (Actions run `42042846320`). The PR body says the authoring environment had no VS2022 toolchain. No new dual-machine visual acceptance for this merge is written in the tree.
- The v0.1.12 Developer Preview followed v0.1.11 and included the dark workspace, the connection overlay, overlay-log removal (PR #1, `40b80cc`), the root status files (PR #4, `eca4b31`), and the clipboard paste repair (`c8ec2a2`). See the [v0.1.12 release notes](docs/releases/v0.1.12.md).
- The Android spike is not on `main`. Searches for `android-controller-spike` and `M11-S0` found nothing. Kanban `M11-T01` remains `planned`.
- PR #10 (`3587d5d`) added hardware HEVC negotiation, H.264 fallback and Controller playback recovery to `main`. See [D10](DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback) for the codec selection policy.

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

## Optional debug Host

PR #2 names Host machine code `RC7TST01` as the LAN target for S0.2. That string is not in the `main` tree. The 2026-11-06 seal comment does not repeat it. It describes the cellular ICE failure.

Treat `RC7TST01` as optional context for a future LAN resume, not as a current `main` task. This survey did not contact any Host. Whether that machine is still in Debug, still publishing, or still the resume target is for Ryan to confirm. Do not add its password or a local debug config to git.

## Next steps

Items 1–5 remain open. Item 6 is the publish step after this preparation is on `main`.

1. Leave PR #2 draft and sealed. Do not merge, rebase, or continue Android connect, decode, or input work until Ryan asks for a same-LAN or other free-P2P resume.
2. HEVC (D10): the preferred-codec change landed through PR #10. The remaining check is [HEVC bitrate measurement](docs/testing/hevc-bitrate-measurement.md), including the on-device cases still listed there. PR #3 was closed without merge on 2026-11-25.
3. Keep the Windows product on direct-first P2P. TURN stays optional and user-provided. Do not add a product-owned relay to paper over the cellular ICE failure.
4. The next phase named in [README.md](README.md) — wider cross-site and TURN coverage, unattended install and upgrade, code signing, and lower GUI / Agent scheduling cost — stays backlog. It is not the next edit unless Ryan assigns it.
5. Ryan confirms the open questions in [SPEC.md](SPEC.md): Flutter companion versus the sealed spike, and whether `RC7TST01` is still relevant.
6. Use the [GitHub Releases page](https://github.com/70565912/RedClawDesktop/releases) for published Windows ZIPs and their checksums.
