[返回进度索引](../../PROGRESS.md)

## 2026-11-26 — Failed-auth video counters (case B)


On the rejected-auth exit-78 path, Host and Controller flush a single desktop stream stats line tagged `event=connection_auth_rejected` before ICE closes. It reports current counters even with closed media in default desktop mode. The waiting Host heartbeat is unchanged. The Ninja Debug build and both focused formatter tests passed without publication; live case B was not run.

