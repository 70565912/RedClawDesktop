[返回进度索引](../../PROGRESS.md)

## Optional debug Host


PR #2 names Host machine code `RC7TST01` as the LAN target for S0.2. That string is not in the `main` tree. The 2026-11-06 seal comment does not repeat it. It describes the cellular ICE failure.

Treat `RC7TST01` as optional context for a future LAN resume, not as a current `main` task. This survey did not contact any Host. Whether that machine is still in Debug, still publishing, or still the resume target is for Ryan to confirm. Do not add its password or a local debug config to git.

