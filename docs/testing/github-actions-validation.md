# GitHub Actions validation

GitHub-hosted Windows runners provide repeatable build and package checks on a newly provisioned virtual machine. They complement local and physical two-machine testing; they do not replace the product acceptance environment.

## Native desktop defaults

Host and Controller request a native SRTP track by default when the SDK exposes `RCP2P_VIDEO_TRACK_V1`. Control stays on the reliable DataChannel and has priority on the Host. Older SDKs and peers retain the authenticated DataChannel path. Explicit `REDCLAW_RTP_VIDEO=0` disables video-track negotiation for diagnostics. A forced `1` on a build without the SDK API returns `video_track_sdk_unavailable`.

Use the [local SDK build](../setup/local-machine-config.md) and check its installed header from the Desktop repository before building the Controller.

```powershell
$sdk = (Resolve-Path ..\RedClawP2P).Path
Select-String -LiteralPath "$sdk\out\install\include\rcp2p\peer.h" -SimpleMatch '#define RCP2P_VIDEO_TRACK_V1'
```

If the installed header lacks the marker, check the SDK source header too. The cloud build uses SDK commit `1db0bb9e85a5d863edbbe05c57ecb2613ce53cd9` and the checked-in [video patch](../../scripts/service/rtp-study/RedClawP2P-v1.patch). Apply it once to a clean SDK checkout at that revision if its source header lacks the marker. Preserve other changes. The following commands leave the branch unchanged.

```powershell
if ((git -C $sdk rev-parse HEAD) -ne '1db0bb9e85a5d863edbbe05c57ecb2613ce53cd9') { throw 'Check SDK revision' }
if (git -C $sdk status --porcelain) { throw 'Review SDK changes first' }
$patch = (Resolve-Path .\scripts\service\rtp-study\RedClawP2P-v1.patch).Path
git -C $sdk apply --check --unidiff-zero $patch
if ($LASTEXITCODE) { throw 'SDK patch mismatch' }
git -C $sdk apply --unidiff-zero $patch
if ($LASTEXITCODE) { throw 'SDK patch failed' }
```

Install both SDK configurations to the same prefix as described in the linked guide. Build Desktop with `.\build.ps1 -Configuration Debug -Target redclaw_desktop` and start the Controller normally. No experiment variables are required. Verify `video_track_active=1` while media and control are open on both roles, and `srtp_control_priority=1` on Host. The candidate logs `video_track_requested` separately. Requesting a track alone does not verify the negotiation.

In the paired workflow the frozen reference keeps the original explicit flags. Both candidate launch environments omit `REDCLAW_RTP_VIDEO`, `REDCLAW_SRTP_CONTROL_PRIORITY` and `REDCLAW_PROTECTED_BACKPRESSURE`. The workflow sets `REQUIRE_MEDIA_DEFAULTS=1` for the scorer. Older explicit-mode receipts can still be replayed locally to evaluate delivery but cannot satisfy this launch check.

## Protected R32 and natural R33

On the existing cloud branch, a qualifying push tagged `[rtp-study]` pairs protected SRTP from the fixed R32 source with the current build. Each independent Windows job builds both versions against the same SDK. A role must keep one binary hash throughout each arm. The two arms must differ. The job SHA identifies the harness, and `source_commit` identifies the executable source. Both arms use reliable control priority. Each original network case runs in a fresh session on the same pair. Network rates and durations stay unchanged.

For [R33](../../DECISIONS.md#r33-acceptance), the [communication checker](../../scripts/service/rtp-study/check_communication.py) requires all eight paired network profiles and the scene profile. The [sender audit](../../scripts/service/rtp-study/check_paths.py) verifies actual SRTP, source, H.264, exclusive use and a fixed supply ceiling of 30. Match every presentation to Host encoding and valid RTP reception, then check reliable control and session continuity. A contiguous range of missing parsed packets can pass if fresh playback resumes and progresses in the same session. The Controller must also show newly encoded frames after release while the board is moving. No comparison to a target FPS applies. The independent display-switch check still needs multiple displays.

Review `evidence/communication.json` with criteria `r33-communication-recovery-v2` and `evidence/backpressure.json`. Verify `passed`, `sender_verified` and `missing_profiles`. The per-profile `gaps[].progress` and `after_release` record the first and subsequent visible frame IDs. The `observations` section separates externally injected loss from other network sessions. The scene fixture verifies isolated loss, pause and input separately. Retain all timing and packet diagnostics even for a passing run.

The run at `8a08087` predates the communication-only scorer. Its local [replay and report](../progress/2026-12-14--frame-rate-model.md#natural-r33) use the exact archived input files. For offline verification, extract the evidence bundle and execute the command included in its README. The replay never connects to the peers.

## Why the first cloud build is slow

The unit workflow clones its own vcpkg checkout. During CMake configuration, manifest mode installs Qt, FFmpeg, libdatachannel, Boost, OpenSSL, and the remaining native dependencies into the runner workspace. A developer's local vcpkg installation and compiled packages are not available to that virtual machine.

The unit workflow stores compiled vcpkg packages in a GitHub Actions cache keyed by the Windows runner, vcpkg revision, manifest, configuration, and overlays. A matching later job can restore those binaries, while a cold cache or changed dependency input still performs the full dependency build. This is independent from the locally built portable package uploaded to GitHub Releases.

## Automated cloud checks

`ci-unit-tests.yml` configures the Windows build without optional libtorrent/miniupnpc backends, compiles the selected non-E2E unit targets, and runs CTest. The backend-independent DHT codec, publication, validation, and listen-port selection tests remain part of this baseline; physical public-DHT behavior is covered separately.

`release-package-smoke.yml` runs after a GitHub Release is published and can also be started manually for an existing tag. It:

1. checks out the exact release tag;
2. downloads the published Windows x64 ZIP and `SHA256SUMS.txt`;
3. verifies the archive SHA256 and rejects unsafe archive paths;
4. checks the portable package for the executable, Qt Windows plugin, MSVC desktop runtime DLLs, README files, license, and release manifest;
5. executes `redclaw_desktop.exe --help` from the extracted archive and requires exit code zero plus the expected usage output.

This package smoke does not rebuild dependencies. It verifies the actual uploaded asset and detects archive damage, missing load-time DLLs, or a broken command entry point.

## Local-native versus physical cross-LAN boundary

The standard hosted runner is not accepted as evidence for:

- real Desktop Duplication or WGC capture from an operator desktop;
- hardware-backed D3D11 decode, swap-chain presentation, or performance baselines;
- router-controlled UPnP mapping;
- cross-site ICE behavior across two physical networks;
- focus-sensitive native keyboard and mouse injection;
- a real local Agent Provider login or approval flow.

These exclusions from a hosted VM do not make every check cross-LAN/manual: real capture/GPU, native focus and Provider readiness belong to local native fixtures; local dual-GUI covers component integration and supported-version combinations. Only external-network behavior and representative remote channel delivery require the physical playbook. Use the [automated test matrix](test-matrix.md) and reuse its receipts. A self-hosted runner may orchestrate trusted machines, but the public repository must never execute untrusted pull-request code on a development workstation.

## Release interpretation

A passing package smoke means the published archive is intact and its command entry loads on a clean Windows runner. It does not mean that desktop video, input, GPU acceleration, NAT traversal, or Provider integration passed. Release notes identify only executed coverage. Human-assisted keyboard/clipboard/UAC/account/visual/cross-LAN evaluations are not automatic items or version-release prerequisites; the developer decides whether to perform them separately.
