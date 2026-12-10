[返回进度索引](../../PROGRESS.md)

## HEVC preferred codec, on a branch


Decision: [D10](../../DECISIONS.md#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback) (Ryan, 2026-11-11). Branch `cursor/hevc-preferred-codec-5649`, pull request against `main`, not merged. Ryan has run two rounds on his machines; the latest build on the branch has not been run there yet.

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
- Same follow-up: the Host encoder capability log now separates `compiled_hevc_*` from `probed_hevc_*` (real encoder open), and the baseline analysis skips leading zero-capture-time frames with a count. Details in [DEVLOG](../logs/DEVLOG.md).
- Retest of `41b60846` (Ryan): the pacing fix works. HEVC sent 0.72x the H.264 bitrate at equal FPS, and the cap never went below the floor.
- The same retest found a Controller problem on the Optimus laptop (Intel HD 530 drives the display, GTX 960M is the second GPU). The presenter and decoder shared one D3D11 device. GUI present preparation stalled for 440–475 ms, the 2-slot shared-memory ring fell behind, and the GUI sent 298 `shared_memory_sequence_gap` keyframe requests (6 under H.264). Changes on this branch, all independent of the codec:
  - The GUI decoder has its own D3D11 device on the presenter's adapter. Frames reach the presenter through three keyed-mutex shared textures (a GPU copy, not zero-copy). When every slot is busy, that frame is skipped for display only; decoding continues.
  - The frame ring has 6 slots (layout version 4). Gap keyframe requests are coalesced to at most one per 500 ms.
  - Presentation stops while the window is hidden or minimized or the display is off, and probes every 250 ms while occluded. Each D3D call in present preparation is timed, and calls over 50 ms are logged.
  - The presenter uses the adapter that owns the window's monitor, otherwise the first adapter with outputs. The HEVC decode probe uses the same choice. Adapter name, vendor and LUID are logged.
  - After 5 ring-overrun episodes within 30 s on HEVC with no network loss, the Controller stops advertising HEVC. The Host then renegotiates to H.264 and logs `reason=controller_hevc_decode_overload` (new optional wire field 95).
  - Linux checks: flow-control tests 12/12, codec negotiation 19/19, stream control 24/24. Windows-only code passed a MinGW syntax check only. The Windows build, the ring tests and the shared-texture test rely on CI. Nothing in this round has run on Ryan's machines yet.
- Adapter rule changed the same day (Ryan, 2026-11-11, after `c4fb829`): HEVC is probed only on the adapter that owns the window. If it cannot hardware-decode HEVC, no other adapter is tried and HEVC is left out of the decode report, so the Host sends H.264 (`peer_no_hevc_decoder`). The GUI passes the window adapter as `--present-adapter-luid`. Moving the window to another adapter's monitor does not renegotiate; restart the session. There is no cross-adapter copy. Linux: flow-control tests 20/20 and the negotiation test that covers the report. Not yet run on Ryan's machines. Details in [DEVLOG](../logs/DEVLOG.md).
- Shared-surface present on the same laptop (`b89a396e`, Intel HD 530): `CreateVideoProcessorInputView(shared)` returned `0x80070057` because the NV12 slot used `D3D11_BIND_SHADER_RESOURCE` only, and the GUI stayed on the CPU transfer path. The bridge now prefers render-target plus shader-resource, then render-target, then no bind flags, and keeps the first set whose video-processor input view succeeds. The 5 s stats line logs `shared_texture_bind`. A first-present `CreateVideoProcessor` of 53.7 ms stays over the 50 ms log line; the threshold is unchanged. Not yet rerun on the laptop.
- Codex review of `838bf86` (2026-11-12, Ryan approved all seven fixes):
  - A published shared decode slot is not overwritten until the presenter releases that frame. Before, a GUI stall could show newer pixels under the old frame id.
  - Frames discarded locally while waiting for an IDR no longer count as network loss, so the HEVC overload fallback can fire.
  - A shared-texture failure keeps decode on the display adapter with CPU transfer, instead of FFmpeg's default device.
  - Each session start rebuilds the presenter device if the window's adapter changed.
  - A running H.264 encoder is rebuilt as HEVC when a later peer report allows it.
  - Restoring a hidden, minimized, occluded or display-off window after skipped frames requests a keyframe.
  - HEVC takes 70% after the 20,000 kbps H.264 ceiling, so its maximum is 14,000 kbps.
  - Linux: flow-control 24/24, negotiation 21/21, encoder profile tests pass. Not yet run on Ryan's machines. Details in [DEVLOG](../logs/DEVLOG.md).
- Needs Ryan's machines: the on-device checklist in the pull request and [HEVC bitrate measurement](../testing/hevc-bitrate-measurement.md), including the laptop Controller checks for this round.

