[返回进度索引](../../PROGRESS.md)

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

