[返回进度索引](../../PROGRESS.md)

## 2026-12-08 — Host full-frame capture budget (M01)


The Host uses a fixed 30 FPS capture budget before the backend can copy a texture or read it back. It reuses the monotonic frame cadence and existing wake signal. Session start, accepted geometry changes and capture recovery reset that cadence. The encoded stream still consumes the latest available capture.

The original Host completed a baseline with the existing fullscreen dynamic scene, seed 2700. It performed about 60 CPU frame copies and GPU readbacks per second. The Controller presented 630 frames over 28.86 seconds (21.83 FPS). The candidate built locally in Debug with SDK 0.3.0 and passed four focused cadence, transport and capture suites. The incremental Host source patch was checked and transferred over the serving RedClaw session. The local dual-GUI smoke reached its real-capture and streaming gate, but its hidden Controller window could not produce the final screenshot.

The operator then switched this machine to Host and built the Controller on the peer. The original cross-machine measurement belongs to the opposite direction. In the new direction, restoring the saved physical Ethernet binding to `以太网 2` established ICE after the automatic binding received no replies. Both A and B used that explicit binding, the same Controller, matching SDK and FFmpeg DLLs, and the same 1536 × 864 fullscreen scene with seed 2700. The independent worker installed B with the original Host available for rollback. The peer reconnected and advanced real video presentation.

Over comparable 30-second windows in the high-motion scene, Host capture went from 55.18 to 29.98 FPS and native texture copies from 55.02 to 30.02 per second. CPU frame copies and GPU readbacks stayed at zero in these windows. Controller presentation was 29.88 and 29.92 FPS. Host process CPU was 14.49% and 13.45% of one logical core. The busiest Host GPU engine averaged 7.33% and 8.33% across nine samples per arm, so this run did not show a GPU utilization reduction. On the Host monotonic clock, capture-ready to first send went from 37.34 to 41.46 ms at the median and from 50.19 to 48.19 ms at p95. The encoder target stayed at 30 FPS in both arms. This measurement supports the fixed capture budget and leaves encoder-rate coupling for a separate lower-rate trial. See `build/reports/capture30-ab-20261208/summary-local-host-fast.json`.

Independent review found one boundary on the Controller's generic decoder recovery fallback. If the specific GUI presentation-resume request is missing, the generic retry can wait for the next ordinary Host capture slot. Normal presentation-resume, explicit capture retries and backend recovery use the immediate path.
