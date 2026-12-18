[返回进度索引](../../PROGRESS.md)

## 2026-12-04 — SDK 0.3.0 Controller connected to the remote Host


The local operator switched this machine from Host to Controller using its saved Controller pairing. The local Host exited cleanly. Both processes in the replacement Windows x64 Debug Controller loaded the SDK 0.3.0 DLL from the published runtime directory. The previous runtime directory was retained for rollback. This deployment used the independently built candidate. The repository's default SDK pin remains 0.2.1.

The Controller found the remote Host through DHT and reached `streaming`. During a 10.23-second sample it received 247 frames, decoded 250 and presented 248 with D3D11. The encoded desktop was 1760 × 990 and both GUI error counters were zero. It also sent 125 input batches, and the Host's last-applied input sequence advanced. The previous 0.2.1 run recorded 258 presented frames in 10.18 seconds. These are functional samples with different desktop activity.

The remote operator subsequently confirmed that the serving Host process loaded the SDK 0.2.1 Debug DLL by matching its SHA-256 against the 0.2.1 package. An independent comparison of the Debug DLLs in the two development ZIPs confirmed that their hashes differ. This cross-site playback and input sample therefore covers a 0.3.0 Controller connected to a 0.2.1 Host.

The existing RedClaw session delivered a separate Host build directory containing the tested Desktop source and 0.3.0 lock, the SDK source snapshot and the Windows x64 development archive. The file channel confirmed all 953 files with zero skips. The remote terminal verified the manifest and all 952 listed payload hashes.

The operator subsequently reported that the remote Host had switched to 0.3.0. At 17:48:54 Beijing time the existing Controller began automatic reconnection. Its GUI and worker retained their process IDs, adopted a different Host instance and resumed streaming. The DHT adoption reason was `restarted_host`. The D3D11 surface was visible at 1760 × 990. After using the live capture retry button, an 11.14-second sample recorded 11 more received frames and 16 more presented frames, with zero GUI decode or presentation failures.

**Remote control failed after automatic reconnection.** The Host advertised input support and authorization. The Controller kept `frame_ready=false`, disabled Start Control and sent zero input batches during the sample. The GUI reported that capture was paused.

One manual reconnect from the existing Controller GUI restored control. At 18:16 the new runtime reported `frame_ready=true`. Start Control activated, a single left Shift press and release added one input batch, and the Host's last-applied sequence advanced from 50663 to 50667. Further input batches were acknowledged. The visible playback window presented 250 frames in 10 seconds with zero decode or presentation failures.

The remote Host Agent reported that Desktop Duplication failed at 17:49:45 and WGC took over within a second. Generation 2 produced real frames and received a displayable acknowledgement for a static reference. Three WGC restarts during geometry changes brought capture to generation 5 by 18:03:30. Before the manual reconnect the Controller continued to present frames and completed 107 more keyframes between 18:09:03 and 18:13:33. The retained Host logs contain no generation 5 capture-presentation confirmation in that period. After the manual reconnect the Host still used WGC generation 5. It received a keyframe request at 18:16:09.007 and logged capture-presentation confirmation at 18:16:09.125. The Controller first sampled a ready frame at 18:16:10.069. The two sides did not retain the capture-status messages, the generation's first frame ID or the presented frame ID in the feedback, so the first missing or stale value cannot be identified retrospectively.

