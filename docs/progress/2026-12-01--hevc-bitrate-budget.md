[返回进度索引](../../PROGRESS.md)

## 2026-12-01 — HEVC bitrate budget


Raised the Host HEVC target and floor from 70% to 80% following reported desktop softness. At 1080p30 the configured target rises from 3483 to 3980 kbps. Windows Debug built, both focused encoder CTests and all six comparison-tool cases passed. The diagnostic x265 round trip passed. The hardware HEVC round trip skipped after encoder open failed on this Host. The local DHT dual-GUI run passed strict desktop capture and playback on H.264 fallback (298 encoded, 297 transmitted, 245 presented). The screenshot check accepts the current and legacy window titles. The later QSV deployment and Controller visual check are recorded above.

