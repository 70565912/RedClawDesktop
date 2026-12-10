[返回进度索引](../../PROGRESS.md)

## 2026-12-10 — Static picture keeps nominal quality without restoring 30 FPS

A long idle used to freeze whatever frame was encoded while the submission rate was already depressed. The frame-rate controller will not raise cadence unless the source is active, and a settled desktop stops encoding, so that soft picture stayed on screen.

The submission target stays at the reduced cadence. When the desktop is static, RTT is clear, playback is running, and the native send queue is empty, the Host requests one IDR if the held picture is below the nominal interactive-desktop bitrate. The encoder applies that bitrate for the refresh when the active rate is lower. The pacer allows that one frame up to 30 seconds; live and ordinary recovery frames keep their 5-second and 10-second deadlines. After the IDR is submitted, the desktop returns to silence.

Motion scenes still have to show delivered playback before a cadence increase is confirmed. This change does not claim the 1 FPS to 12 FPS / 24 FPS timing gate. Focused tests cover the still-bitrate helper, the one-shot refresh predicate, the inactive-source cadence hold, and the longer still-frame deadline.
