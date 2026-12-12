[返回进度索引](../../PROGRESS.md)

## 2026-11-18 — Display switch and control readiness (M05-T01)


In the original live reproduction, a switch to a new capture generation produced a Host `no_video` pause while authorization remained valid. After the first new frame, Start Control stayed disabled for at least 26 seconds. The display-switch path now tolerates an initial timeout on the expected generation and the GUI refreshes the control button when the capture wait ends. Host and Controller log the first transition out of active input with bounded, non-payload diagnostics. The independent idle exit did not reproduce in a 106-second visible-window sample before the fix. Its cause remains open and the lease duration is unchanged. See [D14](../../DECISIONS.md#d14--separate-planned-display-waits-from-input-pauses).

