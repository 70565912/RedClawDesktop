<div align="center">

# RedClawDesktop

**A Windows P2P remote desktop and remote Agent workspace for developers**

[简体中文](README.md) · [Download v0.1.16](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.16) · [Developer docs](docs/README.md) · [Issues](https://github.com/70565912/RedClawDesktop/issues)

[![Release](https://img.shields.io/badge/release-v0.1.16-blue)](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.16)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4?logo=windows)](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.16)
[![License](https://img.shields.io/badge/license-Apache--2.0-green)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](CMakeLists.txt)
[![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt)](https://www.qt.io/)

</div>

RedClawDesktop connects a developer to their own Windows workstation by device code. One GUI combines the live desktop, explicitly authorized keyboard and mouse input, and interaction with AI coding Agents running on the Host. Online DHT rendezvous and ICE/STUN/TURN negotiation are used to establish a direct P2P connection whenever possible.

> `v0.1.16` is a Windows x64 Developer Preview. Video-track builds use RTP/SRTP by default, the Host sends reliable control first, and an idle sender admits only the latest picture. Older peers keep the previous video channel through capability negotiation. See the [release notes](docs/releases/v0.1.16.md).

![RedClawDesktop connection page with device codes and connection passwords](docs/assets/redclaw-connection-homepage.png)

## Why RedClawDesktop

- **Built for development work**: desktop video, remote input, and Agent output share one workspace.
- **Device-code connection**: the normal product flow never asks for the peer's IP address.
- **Direct first**: DHT provides online rendezvous while ICE/STUN/TURN handles connection negotiation and NAT traversal.
- **Real media path**: the Host captures and encodes the desktop; the Controller decodes and presents it. A diagnostic preview is not accepted as proof of the real path.
- **Explicit authority**: remote input, unattended operation, and Agent tasks are bounded by user authorization, leases, and registered projects.

## Current capabilities

| Capability | v0.1.16 status |
| --- | --- |
| Connection password | Required; passwordless v0.1.3 and earlier releases are rejected |
| Windows Host and Controller GUI | Available |
| Host update-restart protection | Automatic during a connected administrator-started GUI Host session; original policies restored on disconnect, with system limits on forced restarts |
| Device code and public-DHT rendezvous | Available |
| ICE/STUN direct connection and configurable TURN | Available; network coverage is still expanding |
| WGC and Desktop Duplication capture | Available |
| H.264/HEVC codecs and D3D11 presentation | Available; backend depends on hardware and drivers |
| Remote system audio | Available. The Controller starts Host shared-mode capture. The output stays open while sound is on and is released when sound is turned off or the session ends. Both sides need the audio capability |
| Authorized keyboard and mouse control | Available with a recovery prompt for stalled ordinary-desktop mouse movement; secure-desktop cases fail closed |
| Control, Media, and Agent channels | Available |
| Codex and Cursor provider bridge | Available after Host-side setup and authorization |
| Bidirectional file and folder transfer | Available with SHA256 verification, conflicts, cancellation and per-file results |
| On-demand clipboard transfer | Capability 5 on both sides supports Ctrl+V, Shift+Insert and native application paste; files require confirmation and show cancellable progress |
| Embedded PowerShell terminal | ConPTY with bundled WebView2/xterm.js; same-session reconnect retains the shell |
| Independent restart and full-directory upgrade | Current-user worker, startup rollback, independent of the initiating Agent/terminal |
| Signed Windows MSI and mobile clients | Planned |

## Quick start

1. Download `RedClawDesktop-windows-x64-v0.1.16.zip` and `SHA256SUMS.txt` from the [v0.1.16 Release](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.16).
2. Verify the archive:

   ```powershell
   Get-FileHash .\RedClawDesktop-windows-x64-v0.1.16.zip -Algorithm SHA256
   ```

3. Extract it into a new directory and run `redclaw_desktop.exe`. Host and Controller builds that implement connection authentication negotiate their common capabilities; connecting does not require identical versions or binaries.
4. On the controlled PC, enter the local connection password, click Save, choose **Host**, and wait. On the controlling PC, choose **Controller** and enter the Host machine code and that password. A correct password connects automatically. A wrong password does not open video or the workspace.
5. The password is stored with the current Windows user's DPAPI. The Client remembers a successful password by machine code and can change or forget it. v0.1.3 and earlier passwordless releases must upgrade. See the [connection password contract](docs/architecture/connection-password-v1.md).
6. Once video is visible, enable remote input explicitly. Turn on remote sound on the Controller to hear the Host; the control stays unavailable against a v0.1.4 peer. Agent features also require a configured provider and registered projects on the Host.

File, clipboard and terminal features use common negotiated capabilities. Unsupported features stay unavailable with older peers; both sides need not upgrade together. Transfers pause new desktop/terminal input and Agent operations while video and existing output continue. Completion or cancellation restores only operations still eligible under their other authorization gates.

The [local workspace control API](docs/architecture/workspace-control-v1.md) lets scripts use the current P2P session for terminal, file and clipboard operations. Debug builds enable the current-user pipe by default; Release builds require `--enable-workspace-control`. No public listener is added. Candidate bundles include `maintenance/invoke-workspace-control.ps1` and are delivered separately from the running instance.

The portable archive does not install a Windows service. Windows SmartScreen may warn because this Developer Preview is not code-signed.

### Native desktop video

Builds with video-track support request RTP/SRTP by default, and the Host sends reliable control first. Both sides negotiate the shared capability set; an older peer can still use DataChannel video. Before building a Controller, check the [video SDK and validation notes](docs/testing/github-actions-validation.md#native-desktop-defaults).

## Unified remote desktop window

Waiting, cleared and letterboxed local canvas areas use a charcoal-blue background. The toolbar and Connection panel share slate surfaces, muted green completion indicators and blue active stages. Toolbar buttons share a uniform height and vertical alignment, wrapping in narrow windows. The Connection panel footer actions stay fixed. Remote picture colors remain unchanged.

The connection entry, progress and desktop share one main window. The draggable toolbar stays visible. The Connection overlay opens at the lower right during connection, showing four boxed stages joined by green progress lines, pairing/handshake/live-link/process indicators, path/picture status and reconnect/disconnect actions. It automatically hides when the first frame completes the connection, including after recovery. The toolbar status button reopens it; repeated success notifications leave a manually opened panel alone. Collapsing shrinks the window to a compact status strip; expanding restores its original size. There is no separate lower-left status window. Disconnect/retry/failure transitions expand it without stealing focus. The default expanded size fits all sections when the main window has room; outer scrolling is used when space is limited. Manually chosen sizes remain remembered. The desktop canvas keeps its size. Desktop navigation starts hidden even when it was open on the previous launch; its toolbar button restores access and retains geometry and display selection. Navigation uses a compact row of monitor buttons above a visible preview, with a number, primary marker and small landscape/portrait icon. The resolution appears above the preview; single-display sessions show their monitor count. Drag the preview border to adjust the viewing region. Codes, passwords and network settings stay on the connection page; existing Agent/terminal/file tools remain floating tools.

Runtime diagnostics are written to local log files. The default directory is `%LOCALAPPDATA%\RedClawDesktop\logs`, falling back to `%TEMP%\RedClawDesktop\logs`, or an explicit `--log-dir`. Files are named `redclaw-desktop-<role>-<timestamp>-<pid>.log`. Each process log rotates at 10 MiB and keeps at most 5 files. Every startup deletes `redclaw-*` logs left by processes that are no longer running and leaves logs owned by a live RedClaw process in place. Leftover files whose names do not identify a process still follow the 7-day and 250 MiB directory caps. The GUI `control-events.log` is cleared on each startup, then capped at 10 MiB with a single `.1` backup.

During a Controller session, Close and Disconnect ask for confirmation. Cancel preserves the session; confirmation waits for runtime shutdown and returns to the connection page. Closing the idle connection page exits the app.

Use Fullscreen / Exit fullscreen or `Ctrl+Alt+Enter` on the desktop. Exit restores normal geometry or the prior maximized state. Reconnect retains fullscreen; confirmed disconnect and application restart return to windowed mode. Esc/F11 stay available to the remote app; terminal/Agent editors keep their shortcuts.

## ICE UDP port and router setup

- The default ICE UDP port is **55000** and can be changed in the GUI network settings.
- Two different machines can both use 55000. Two instances on one machine need different ports; the project test scripts use Host 55000 and Controller 55001.
- When UPnP is enabled, RedClawDesktop maps the actual ICE UDP socket. If the router assigns a different external port, its actual external address and port are advertised as an additional standard ICE candidate; the local listening port is unchanged. A UPnP failure is visible in diagnostics and does not disable STUN, TURN, or ordinary hole punching.
- For a manual router rule, select **UDP** and use the configured ICE port for both the internal and external port.
- The DHT listening port is used only for rendezvous and does not need a manual mapping.

Direct connectivity depends on NAT, CGNAT, firewall, and ISP policy. Configure TURN when direct traversal is unavailable. The current version has not been tested across every network combination.

The current build supports System default routing and explicit adapter binding. A normal Windows HTTP/HTTPS system proxy affects only WinHTTP-based centralized HTTP signaling; it does not carry public-DHT or ICE UDP. The planned per-role exit selection and the supporting evidence are documented in the [network exit analysis](docs/architecture/network-exit-selection-analysis.md).

## GitHub cloud validation boundary

GitHub Actions uses a newly provisioned Windows virtual machine for each job. Dependencies already installed in a developer's local vcpkg tree are not available in that VM. The unit workflow installs its own Qt, FFmpeg, and other dependencies during CMake configuration. Matching vcpkg revisions and dependency manifests reuse a hosted binary cache; a missing cache or a dependency change still requires one longer build.

After a prerelease is published, a separate package check downloads the final ZIP from GitHub Releases, verifies it against `SHA256SUMS.txt`, checks required portable files, and runs `redclaw_desktop.exe --help` from the archive. It does not rebuild the application; it detects damaged uploads, missing DLLs, and a broken command entry point.

The GitHub-hosted VM is not a real desktop acceptance environment. Automated sequences and release requirements contain only unattended cases. Physical keys, application paste, UAC/account interaction, special hardware/topology and visual judgment are optional developer evaluations, not pending release gates. Unexecuted coverage is not a pass. See the [automated matrix](docs/testing/test-matrix.md) and [GitHub Actions validation](docs/testing/github-actions-validation.md).

## Security model

- Remote input is rejected when capability, authorization, lease, or lifecycle state is missing.
- Agents can work only inside projects registered by the Host. The terminal is a separate connected-desktop capability executing with the Host's current-user permissions, without automatic elevation; file browsing also obeys that user's filesystem permissions.
- Diagnostics bound sensitive paths, addresses, and credentials. Runtime signaling, keys, and local configuration must never be committed.
- Local encrypted debug signaling files remain in operator-selected directories; the repository is not a communication or signaling exchange.

See the [solution architecture](docs/architecture/solution-architecture.md), [ordinary desktop input design](docs/architecture/ordinary-desktop-remote-input-v1.md), and [remote Agent bridge design](docs/architecture/remote-development-agent-bridge-v1.md).

## Build from source

**Desktop video in this source tree:** opening the GUI alone does not wait, connect or capture. Choose **Wait** on the Host and **Connect** on the Controller. After authentication, the Host captures and encodes the real desktop by default; neither side needs `--stream-smoke`. For signaling diagnostics without desktop video, pass `--no-desktop-video` on **both** sides (profile: `desktop_video=false`). This is a local setting, not a request to stop the peer. Use `--stream-smoke` for a timed frame check and `--stream-require-capture` for a strict Host check. Neither grants remote input.

Requirements: Windows 10/11 x64, Visual Studio 2022, CMake 3.20+, vcpkg, and Qt 6 Widgets. Copy `CMakeUserPresets.example.json` to the local-only `CMakeUserPresets.json`, set your dependency paths, then run:

```powershell
.\build.ps1
.\build.ps1 -Configuration Release
```

The standard entry point builds the project and stages a runnable tree under `release\Debug\` or `release\Release\`. Do not replace it with a bare `cmake --build` for the main application because the staged binaries may remain stale. See the [developer documentation index](docs/README.md).

## Project status

The operator verified clear, stable video and smooth interaction on two physical machines with the reconnect fix. T30/T31 historical stall causes remain unknown and are temporarily closed after bounded review. Automated acceptance is separate from optional manual development evaluation. Strict performance targets remain engineering observations dependent on hardware, drivers, resolution, and network conditions.

The next phase expands cross-site and TURN coverage, hardens unattended install and upgrade, adds code signing, and continues reducing GUI scheduling cost during large Agent output. See [PROJECT_STATE.md](docs/runtime/PROJECT_STATE.md).

Operator and dedicated-agent intent, progress, decisions, and the agent gate: [SPEC.md](SPEC.md), [PROGRESS.md](PROGRESS.md), [DECISIONS.md](DECISIONS.md), and [AGENTS.md](AGENTS.md). Those files cite existing docs and do not change runtime behavior. Before any code or process change, read the three status files named in `AGENTS.md`.

## Contributing and license

Issues and pull requests are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) and the [developer documentation index](docs/README.md). Report security issues privately according to [SECURITY.md](SECURITY.md).

RedClawDesktop is licensed under [Apache License 2.0](LICENSE). Distributed third-party components retain their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and `third_party/licenses/`.
