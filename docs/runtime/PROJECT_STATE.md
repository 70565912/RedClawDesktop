# Project State

Updated: 2026-12-21

## M06-T01 SDK integration

[RedClawP2P 0.3.1](../progress/2026-12-21--p2p-sdk-031.md) supplies native video directly. Verify the installed package or use the locked development ZIP for new builds.

## M06-T01 natural sender and H.264 communication

[R33](../progress/2026-12-14--frame-rate-model.md#natural-r33) at `8a08087` passed all nine H.264 communication cases on replay of the original two Windows archives. The same session showed fresh content and further progress after each gap and release. Longest display interruption and control RTT remain visible as experience metrics. That replay covers explicit activation. [The next build](../progress/2026-12-14--frame-rate-model.md#native-default) requests native video and prioritizes control by default. Verify the candidate without the former environment settings.

## v0.1.12 release preparation

Product version metadata in `CMakeLists.txt` and `vcpkg.json`, both README download
entry points, and [release notes](../releases/v0.1.12.md) target v0.1.12. The
capability-5 shortcut-paste repair is on main as `c8ec2a2`. PR #5 CI jobs
`build-and-test`, `hint`, and `docs-guard` passed. Ryan confirmed bidirectional
clipboard paste on live two-machine Debug builds of `ce0990fd`. The Windows
Release portable package, git tag, and GitHub Pre-release are the later publish
step. File-paste waits stay unbounded. The package remains unsigned. Shortcut
paste needs the new Host; mixed builds still connect. See the
[development log](../logs/DEVLOG.md).

## Connection overlay no longer shows the runtime log

The floating Connection panel keeps progress, pairing/handshake/live-link/process
indicators, path and picture status, and reconnect/disconnect. It does not host
the scrolling log. The connection page still has its own log view. Diagnostics
continue to go to capacity-limited files under `%LOCALAPPDATA%\RedClawDesktop\logs`
(or `%TEMP%\RedClawDesktop\logs`, or `--log-dir`). Each file rotates at 10 MiB
with 5 generations. Startup deletes previous-session `redclaw-*` logs whose
process is gone, and still applies the 7-day and 250 MiB caps to unnamed
leftovers. `control-events.log` is cleared on GUI startup and capped at 10 MiB
with one backup. Windows Debug and UI execution remain for the coordinator.

## Compact overlay published and local controlled Host running

Normally commit and push the scoped M10-T02 UI, regression and documentation as
`727c5cd`, preserving all prior unrelated local records and launcher changes.
Rebuild Debug through the serial standard entry; 65 related UI/native-render/
scaled-layout checks, 13 publication checks and both independent startup-rollback
and parent-exit fixtures pass. The fresh complete 346-file candidate passes full
manifest/build identity, restricted-path command startup and actual isolated GUI
layout/home-return/exit checks.

After the operator explicitly requests stopping Controller and running Host,
recheck the previous clipboard batch: the transfer gate is already idle, so no
cancel request is needed. Independent current-user recovery owns the transition
before graceful Controller exit and full-directory replacement. Both candidate
and old-program Host starts are bound to the operator's private local code and
retained Host password, with publication required for success. Installed, rollback
and pre-stop checkpoint manifests each verify 346 files. Three encrypted
credentials, the Controller's private target and original Normal priority remain
intact; the one-shot recovery task is removed.

Fresh matching Host publication, DHT reachability/listener readiness and the
controlled Debug interface pass. Leave Host in `dht_waiting`, with no connected
peer or runtime error; no peer media or continuity test is claimed. Evidence:
`compact-host-deploy-20261105/result.json`.

## Compact aligned Connection overlay ready for review

Remove the log group's extra horizontal inset only while it is in the floating
panel, restoring its original home margins and editor size policy on return.
Tighten the compact stage cards, section gaps and footer without changing font
sizes. Automatic height follows current content instead of the retained old
default height; explicit user sizes and small-owner scrolling remain supported.
At a 560-unit width the isolated connected fixture shrinks from 606 to 468 units,
with log and status edges matching at 16/544 and at least six readable log lines.

Standard serial Debug main/test builds and 65 related automatic checks pass,
including wrapped diagnostics, manual sizing, collapse/return-home, native
rendering and an offscreen 1.5-scale layout. Preserve the initial reproduction
and intermediate wrapped-layout failure; final checks have no failures/skips.
The complete independent 346-file Debug candidate passes manifest/build identity,
restricted-path command startup and actual isolated GUI layout/home-return/exit
checks. The serving Controller remains unchanged. Evidence: `overlay-compact-20261105`.

## Content-fitting overlay committed and local Host replaced

Under direct authorization, locally commit the isolated M10-T02 UI, tests and
documentation as `d3e4462`, preserving all unrelated uncommitted records. Rebuild
the committed Debug application through `build.ps1` and publish a fresh complete
321-file candidate. Package integrity/build identity, command and isolated GUI
startup pass. The 67 protocol/capture/input cases, 10 native-D3D11/Qt cases and
61 focused UI cases pass without failures/skips. Reuse unchanged-source scaled
layout evidence; fresh independent startup-rollback/parent-exit fixtures and all
13 publication-gate checks also pass. The earlier unrelated Agent megabyte
timing failure remains recorded and is not retested or claimed repaired.

The independent current-user recovery worker replaces only this local Host,
retaining its active launch parameters, saved credentials/authorizations and
complete original bundle. Startup or missing fresh publication triggers automatic
restoration of the original Host. The actual replacement completes with fresh
Host publication, locally observed automatic reconnection and common clipboard
capability 5. One fixed 12-second window advances real capture/encode/transmit by
20 each, with no synthetic or related failure increase. Both installed and rollback
321-file manifests pass; Normal priority and one-shot task removal are verified.
No rollback is triggered. No GitHub push, peer operation, user clipboard/file
operation, network/security change or continuity/stress test. Peer physical pixels,
peer receive/decode/presentation and physical input are not independently observed.
Evidence: `connection-fit-host-deploy-20261105`.

## Content-fitting Connection overlay

Default expansion now measures the status sections, wrapped diagnostics and the
log viewport instead of relying only on 560x560. Grow older saved default geometry
when room permits, retain position/larger sizes, and fall back to scrolling within
the owner's bounds when space is limited. Log history remains internally scrollable.
An optional versioned UI preference marks explicit user resizes; those sizes remain
remembered across folding/reopening and owner resizing. Content layout requests
update automatic sizing without a timer or per-frame work.

The real-component regression reproduces the old 48-unit outer scroll range in a
roomy owner and passes after repair. Standard Debug main/test builds, 61 focused
UI/log/input/fullscreen cases and all 10 native-D3D11/Qt cases pass with zero final
failures/skips. Native 1.5 scaling verifies limited-screen fallback; an offscreen
scaled fixture verifies the roomy case without a physical-monitor requirement.
Both are automatic layout evidence, not physical multi-monitor visual acceptance.
The fresh complete 321-file independent Debug candidate passes manifest/build
identity, command startup and isolated GUI startup/exit, including existing default
hide/home/Quit behavior. Preserve previous uncommitted documents. No source push,
running-program replacement or peer action; the existing Host stays in service.
The unrelated earlier Agent megabyte timing failure is not retested or resolved.
Evidence: `connection-overlay-fit-20261105`.

## Toolbar alignment and authorized local Host transition

The reported toolbar mismatch is reproduced by an actual-widget regression:
push/tool buttons have different heights (28 versus 31 logical pixels). Use the
largest visible size hint as the common toolbar row height, allowing both button
types to occupy it. Preserve content-based width, font/DPI sizing, checked
backgrounds, narrow-window wrapping and the existing fixed desktop canvas.
Standard serial Debug main/test builds pass all 200 related UI/native-D3D11
cases; the toolbar case also passes at 1.5 scaling. The complete 321-file
independent candidate passes manifest/build identity, command startup and isolated
GUI startup/exit, preserving the earlier approved dark UI.
Normally commit/push the approved dark workspace and alignment repair as
`871de08`; actual remote main matches at publication. Preserve all 85 lines of
earlier unrelated document additions outside the source commit.

The authorized independent local Controller-to-Host replacement completes.
Both installed/rollback 321-file manifests, exact new GUI arguments and unique
Host runtime pass; Normal priority, existing password/control/Agent preferences
and network launch parameters are retained. A fresh, matching Host status confirms
positive DHT publication and `dht_waiting`, not connected. Remote input is configured
from the existing authorization and real capture remains required. The old bundle
is retained, no rollback occurs, and the one-shot task removes itself. Reuse the
two unchanged recovery-path fixtures already passed in this session; 13 publication
gate checks also pass. The old session had fully verified clipboard content still
awaiting target-application confirmation; normal session closure ends that wait,
without claiming successful native paste or submitting a source move. No new
user-file transfer, peer action or continuity/stress test. Peer media/input and
physical multi-monitor behavior are not accepted by Host standby evidence.
Evidence: `toolbar-alignment-host-20261103`.

## Authorized local Controller replacement

Replace only the local Controller with the qualified dark-workspace candidate.
Recheck all 13 recorded source hashes and the complete 321-file candidate against
the existing standard Debug build and 200 passing UI/native-D3D11 cases; no source
drift. Fresh isolated startup-rollback and initiating-process-exit fixtures both
pass. The independent current-user worker validates ownership, complete bundles
and startup before taking responsibility, retaining the full previous runtime.

The previous GUI had no active runtime and reported stopped. Retain its launch
arguments; the new GUI automatically connects and reaches streaming/open channels.
A bounded 12-second sample advances real receive/decode/presentation by 19/19/19,
with zero synthetic frames or GUI failures. Common clipboard capability is 5.
Native accessibility shows one main window, the connected D3D11 toolbar/canvas,
and hidden Connection/navigation panels. Installed and rollback manifests both
pass for all 321 files; Normal priority is retained and the one-shot task removes
itself. No rollback is triggered. Screenshot capture times out, so actual visible
pixels and visual appearance are not newly accepted. No Host operation, source
commit/push, user-file operation or continuity/stress test. Existing work remains
intact. Evidence: `dark-controller-update-runtime-20261103`.

## Coordinated dark workspace presentation

The approved charcoal/slate design is implemented for the desktop background,
floating toolbar and Connection panel. Shared colors cover native pre-frame/clear,
D3D11/OpenGL letterboxing and the Qt fallback, while remote image colors remain
unchanged. The panel uses quieter stage/status/log styling and compact fixed
footer actions. Navigation remains off by default, and connection/recovery
completion hides the panel once; the toolbar restores it without heartbeat-driven
closure. Existing input, fullscreen, ownership and geometry boundaries are retained.

Standard Debug builds and all 200 related automatic UI/native-D3D11 cases pass,
zero failures/skips. Native empty-background/clear and Qt remote-color checks pass.
The independent complete 321-file candidate passes full manifest/build identity,
command startup and restricted-path isolated GUI launch/exit, including default
visibility, return-home and explicit-Quit checks. Component screenshots use only
isolated fixture widgets, not a live remote session. Prior uncommitted records are
preserved; this checkpoint makes no source publication or runtime replacement.
Live dual-machine and physical multi-monitor visual behavior are not newly tested.
Evidence: `dark-workspace-20261102`.

## Boxed connection stages, completion auto-hide and navigation off by default

The approved Connection panel now combines four framed stage cards with green
progress lines, the original pairing/handshake/live-link/process indicators,
path/frame status and the shared runtime log. First-frame completion, including
recovery, hides it once; the toolbar status button restores it, and ordinary
successful snapshots do not undo manual opening. Incidents still expand without
focus activation. A scrolling body and fixed action footer preserve access in
small windows without changing canvas geometry or protocol/capability negotiation.

Navigation starts hidden despite an older saved-open preference and closes on
return home for the next connection. Manual toolbar access, geometry and display
selection remain available; other tool-window preferences are unchanged.

Standard Debug main build and all 197 related UI/native-D3D11 cases pass, zero
failures/skips. The fresh independent 321-file candidate passes its full manifest,
build identity, command startup and restricted-path isolated GUI launch/exit (0).
The complete GUI fixture asserts automatic hide, navigation defaults/home reset,
visible default actions, return-home form readiness and explicit active-view Quit.
Initial layout captures exposed a hidden footer; the final candidate fixes it.
Source changes remain uncommitted and serving programs remain untouched. No Host
upgrade, user-file operation, network/security change or continuity/stress test.
Live two-machine/physical multi-monitor visual behavior is not newly evaluated.
Evidence: `connection-panel-20261102`.

## Connection status consolidated into the toolbar

The lower-left connection-status window is removed. The existing draggable toolbar
Connection button now shows the live connection phase and status color; its tooltip
and accessible name identify the connection panel. Clicking the status still shows
or hides the detailed Connection panel. Log collapse/hide, incident auto-expansion,
input suspension and renderer geometry remain unchanged. No settings or wire change.

Standard Debug main build and the related UI/native-D3D11 suites pass all 194 cases,
zero failures/skips. The updated reproduction fails before the repair (the separate
status widget exists and the toolbar lacks its phase), then passes afterward.
Connection/reconnect/failure captions, hidden-panel restoration and unchanged canvas
geometry are covered. The implementation and documentation remain uncommitted;
no running program, Host, network/security setting or user file is changed. Physical
visual/multi-monitor behavior is not newly qualified. Evidence:
`toolbar-connection-status-20261102`.

## Approved navigation source publication and peer Host rollout

The operator approves the current two-display review and authorizes normal source
publication plus peer Host source synchronization, Debug build and restart. Commit
`1d1ac8c` is normally pushed to main. Its implementation remains byte-identical to
the 232-case/four-scale-case qualified patch and installed local Controller.
Credential/documentation checks pass; source cloud documentation governance and
unit CI both pass (unit run `41402667772`).

The original peer Agent task is blocked inside its own restricted environment.
The operator subsequently authorizes the product's ordinary remote terminal. That
terminal reaches GitHub and fast-forwards peer main to `7cc3fc4`, preserving the
three existing runtime-document edits and retaining their patch/stash backups. No
Agent approval policy, account permissions, security or network settings change.
The earlier Agent refusal does not establish a Host-wide execution prohibition.

The peer's actual Visual Studio build tree passes standard serial Debug builds and
all four related suites (232 cases, zero failures/skips). A fresh complete 331-file
candidate passes full manifest, build-byte identity and command startup checks.
The first independent update reconnects and carries real media, but its final
Host-publication check fails and automatically restores the original 321-file
runtime. Restored manifest, exact runtime arguments, original priority and recovery
task removal pass. A single bounded diagnostic retry identifies the cause: Windows
PowerShell's default decoding cannot parse the GUI's valid UTF-8 JSON, while explicit
UTF-8 parsing passes every unchanged publication condition. The same decoding fault
also misreports the second rollback's publication, although original-file identity,
restored arguments/priority and real media are verified. Both independent tasks are
cleaned up. Fix `cda3cab` selects UTF-8 explicitly, retaining the 180-second production
deadline and all identity/freshness/publication checks. The pre-fix Windows PowerShell
fixture fails; all 13 post-fix checks pass under Windows PowerShell and PowerShell 7.
The peer normally synchronizes to `cda3cab`, passes another standard incremental
Debug main build and all 13 gate checks, and preserves the three local document edits.
Native sources are unchanged from the 232-case regression checkpoint. Recreate and
fully verify the 331-file candidate, including maintenance-helper byte identity.
The standard independent update now completes its unchanged publication gate.
Installed 331-file and rollback 321-file manifests, exact runtime arguments, original
priority and one-shot task removal pass. The peer reports real capture/encode/send
228/226/226 with zero synthetic frames or corresponding failures. Independently,
the retained local Controller observes a newer fetched publication, streaming/open
channels and receive/decode/present increases of 198/207/207 with zero GUI failures.
Both source and maintenance-fix cloud unit/documentation checks pass.
The local Controller binary and serving process family are unchanged. Evidence:
`host-terminal-rollout-20261102` (supersedes the Agent-only checkpoint in
`navigation-publish-host-20261102`). No continuity/stress or live two-display test.

## Navigation preview space and first-click confirmation

The operator clarifies that a second screen was assumed; the live Host catalog
contains one display. Show the count explicitly. Replace the oversized navigation
cards with one compact horizontal row, 24x18 icons and 32-high buttons; keep the
resolution outside the buttons and retain the preview in the default 360x320 tool.
The two added reproductions fail before repair: buttons are 121 high, only 80 of
the preview is visible, and the first click on the default selection sends nothing.
After repair, the default floating-window preview has at least 120 visible pixels
and mouse press/release events reach both default and other display requests.

Default selection is no longer treated as Host confirmation. Only a matching
applied reply establishes that state; pending repeats and confirmed same-screen
repeats remain suppressed, and reconnect clears the confirmation. Preserve display
identity, region memory, negotiated request versions and transfer/connection gates.
No wire or capture change.

Standard serial Debug builds pass, along with 232 cases in four related suites
and four targeted cases at extra 1.5 scaling, without failures/skips. The complete
345-file candidate and retained rollback pass full manifests and executable/launch
identity checks. The authorized Controller replacement reconnects; a 10-second
sample adds 28 receive/decode/presentation frames with zero GUI failures. A real
local accessibility-button invocation issues exactly one request, receives Host
confirmation, clears pending state and continues presentation (+23), with a live
320x180 thumbnail. This is a single-display result; no live two-display switch is
claimed. Host programs/settings are unchanged; no continuity/stress test. Evidence:
`navigation-switch-20261102`. Source and records are published in `1d1ac8c`; the later peer Host update is recorded above.

## Compact connection strip and monitor cards

The operator's screenshot exposes an expanded native tool window around a folded
header. Hide the content before resizing and constrain the collapsed native height;
use the header's natural width while retaining the expanded geometry. Windows
client-rectangle checks and owner-resize/restore regressions pass. Product-themed
isolated captures shrink from 600x425 to 208x53 pixels, with equivalent results at
an additional 1.5 scale factor; this measures overlay footprint, not FPS or latency.

Replace adapter-name navigation dropdowns with keyboard-focusable monitor cards:
number, primary marker, resolution and portrait/landscape icon. Retain exact wire
display IDs, selection memory, acknowledgement/rollback and existing transfer and
connection gates. Same-card clicks do not repeat requests; catalog reorder retains
the selected identity. No capture, protocol or authorization change.

Standard serial Debug main/test builds pass. Four related automatic suites pass
229 cases without failures/skips, plus three targeted cases at extra scaling.
The complete 345-file candidate passes full manifest, build identity and command
startup, bound to the local source patch on `e223401`. The authorized independent
Controller replacement completes with full 345-file installed/rollback manifests,
retained launch parameters and Normal priority, and no remaining one-shot task.
Automatic reconnect reaches streaming/channel-open; a 10-second snapshot advances
reception/GUI decode/presentation by 21/31/31 with zero synthetic frames or GUI
failures. Evidence: `compact-navigation-20261102`. No Host operation or
continuity/stress test. Source and records are published in `1d1ac8c`; the later peer Host update is recorded above.

## Local Controller synchronization and rollout

At the operator's request, fast-forward clean main to `e223401` and rebuild the
Debug application through the standard serial `build.ps1` entry. Four related
UI/D3D11/clipboard/workspace suites pass all 226 cases with zero failures/skips.
Publish a fresh complete 345-file candidate; build-byte identity, full manifest
and command startup pass before the existing Controller is stopped.

The independent update completes with a full 345-file rollback retained. Both
installed/rollback manifests, exact launch arguments, executable identities and
one-shot task removal are verified. Restore the recorded Normal GUI priority
for the replacement process family after scheduled-task BelowNormal inheritance.
The Controller automatically reconnects and reaches streaming/channel-open; a
10-second snapshot adds 30 received, 17 GUI-decoded and 17 presented real frames,
with zero synthetic frames or GUI decode/presentation failures. This is media
counter evidence, not fresh visual or file-paste acceptance. No Host replacement,
user input injection, file transfer or continuity/stress test. Evidence:
`controller-sync-20261102`.

## Unified Controller window and connection overlay

The approved third layout is implemented and qualified as an independent Debug
candidate. Source is published as `e223401`; the subsequent authorized local
Controller build/update is recorded above. The initial implementation checkpoint
does not replace serving programs; any Host update remains separately scoped.
Connection entry/progress and the fixed renderer share one main window. The
always-visible draggable toolbar and lower-left status entry restore the Connection
overlay. It starts expanded, supports collapse/hide and remembers geometry; incident
transitions reopen it once without activation, while recovery respects the user's
choice. Closing an active Controller asks to disconnect, waits for actual runtime
completion and returns home; explicit application/maintenance Quit still exits.

Standard serial Debug builds and 188 UI/native-D3D11 cases pass with zero failures
or skips. A pre-visible default-size error and an owner-destruction crash discovered
in the isolated full GUI are repaired and regression-covered. The final 321-file
candidate passes complete manifest, built-EXE identity, command startup and isolated
GUI startup/exit (code 0) with an active Controller view and restricted dependency
paths. The actual form router and editable connection fields recover after an
already-stopped session; unavailable transport-path evidence remains unknown. Fixture images show layout
states only, not a real remote desktop. Panel changes introduce zero additional
viewport/swap-chain resizes in the native fixture; hidden logs do no UI refresh.
No FPS or end-to-end performance improvement is claimed. Physical multi-monitor,
manual visual assessment and a fresh two-machine media run are not performed.
No installed-runtime replacement, Host operation, user file transfer,
network/security-setting change or continuity/stress test. Evidence:
`unified-session-20261102`; qualified candidate `Debug-Unified-20261102-v2`.

## Remote desktop fullscreen

The Controller toolbar now offers fullscreen/exit fullscreen and local
Ctrl+Alt+Enter. Keep the existing draggable tools and recover the previous normal
geometry/maximized state on exit. Retained-window reconnects preserve the mode;
closing the playback window or restarting starts windowed. Editor shortcuts,
remote Esc/F11, input authorization and existing suspension gates are retained.
No peer protocol or persistent fullscreen preference is added.

Standard Debug main build and 176 related UI/D3D11 cases pass without failures
or skips, including the fullscreen, held-input and retained-viewport regressions.
Physical multi-monitor/DPI/keyboard focus remain outside those automatic proofs.
Source `f0ca55c` is normally pushed to main. A complete 321-file candidate passes
build-byte identity, manifest and command-startup checks. Independent Controller
replacement preserves the effective active-session parameters and Normal priority;
automatic reconnect resumes real media with reception +37, GUI decode +38 and
presentation +37 over 12 seconds, zero synthetic/decode/presentation failures,
and common clipboard capability 5. Installed and complete 321-file rollback
manifests pass, the one-shot task is removed and no rollback is triggered.
The running D3D11 playback exposes the fullscreen button. Live click/visual
acceptance remains unverified: the Windows UI helper reports unavailable input
geometry and its fresh capture times out. Peer-local read-only reconciliation reports source coverage, Debug build,
176 passing related cases, full 345-file candidate rehash and command-startup
validation; the serving Host remains unchanged and streaming. Its prior build
task activity is unknown, so no build is replayed. These are peer-reported
results, not local independent measurements. No Host replacement is performed.
Execution evidence: `fullscreen-20261102`; see the task ledger and development log.

## Host rollout of the clipboard-window repair

At the operator's explicit request, commit/push the repair as `6917b62`, run the
standard serial Debug NoPublish build on that commit, and update/restart only
the local Host through the independent maintenance worker. The installed
program matches the previously qualified 203-case build. Fresh DHT publication,
connection/channel recovery and real Host media transmission are confirmed:
414 captures, 375 encodes, 374 transmissions, zero synthetic frames and zero
capture/encode/transmit failures at the accepted snapshot. Both installed and
retained rollback directories pass complete 345-file manifests; launch
arguments remain unchanged and the one-shot task is absent.

The first maintenance attempt times out validating its pending copy before
handoff, leaving the old Host running. Validate that complete copy separately
in the same shell (21.92 seconds), then reuse it for a new operation with the
same safety gates. The second operation completes and is independently
verified. No Controller is replaced; the clipboard tool behavior on a peer
Controller still requires that Controller's own UI update. Evidence:
`clipboard-host-rollout-20261101`; see the [development log](../logs/DEVLOG.md).

## Clipboard tool-window visibility repair

The operator identifies the prematurely opened window as the Controller's
file/clipboard tool, rather than the file-transfer confirmation dialog. Its
native-pending handler unconditionally opens the tool for metadata preparation
and non-file retrieval, and repeats this for later status updates. The local
repair keeps those updates quiet, retains the separate file confirmation, and
opens progress once after approval or confirmed file-transfer startup. Hiding
the tool does not cancel or reopen the same batch; a later batch can open it.

All three added regressions fail against the old implementation and pass after
the repair. Serial Debug main/test builds and three related automatic suites
pass all 203 cases with zero failures/skips. This is a UI-only change with no
wire, clipboard-content or input-authorization change. The local Host is later
updated/restarted under explicit authorization as recorded above; update the Controller showing the tool to
activate the repair. The complete independent 345-file Debug candidate passes
build identity, full-directory manifest verification and command startup. The
initial local-only qualification does not replace a serving endpoint. Evidence: `clipboard-window-trigger-20261101`;
see the [development log](../logs/DEVLOG.md).

## Current independent Debug Host

The operator requests a local Debug Host while preserving other endpoints.
Read-only preflight finds no running local RedClaw process. Current Debug main
builds through `build.ps1` with NoPublish; a separate complete 345-file runtime
passes manifest/build identity and command-startup checks. The root Host CMD
only delegates to the standard script; its private code file is missing. After
the operator approves a new code, restore the ignored current-user private code
configuration and reuse the existing encrypted Host credential.

The standard supervisor starts on the physical network exit and remains in
`dht_waiting`, with DHT reachable, listener ready, one successful publication and
no runtime error. This proves availability for a peer connection, not a peer
connection or desktop-presentation acceptance. Formal Debug, previous Controller
and clipboard-candidate executable hashes are unchanged. No existing endpoint
is stopped, replaced or tested with injected input. Evidence:
`debug-host-ci-20261030`; see the [development log](../logs/DEVLOG.md).

## v0.1.11 published Release

[v0.1.11 Developer Preview](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.11)
is published from tag commit `0e218b2`. Remote tag/asset identities and the
downloaded checksum match the local package; the published-package Windows
check passes. Source CI is pending at publication and subsequently completes
successfully: all 86 automatic suites pass on `6c29b1f` at 11:02:45 UTC on
2026-10-30. No source repair or CI rerun is needed. Release publication preserves
the then-running Debug endpoints.

The operator requests source commit/push and Release publication. Version
metadata, download entrypoints and release notes target v0.1.11, including the
peer's reviewed clipboard-probe/UI-test repair. Serial Release main/test builds,
all 127 automatic CTest suites (zero failures/skips; 731 GTest cases) and the
342-file portable-package content/checksum/extracted-startup probe pass.
Official v0.1.10 pairings meet real-capture/codec/presentation checks in both
directions; online DHT Host rolling upgrade/reconnect passes, while reverse
pairing uses diagnostic file signaling. Their aggregate fixture results remain
failed only because the playback screenshots are rejected as obscured. No
Release screenshot proof or additional physical native-cut/copy qualification
is claimed. Preserve the current Debug Controller/Host session. See the
[release notes](../releases/v0.1.11.md), [development log](../logs/DEVLOG.md) and
`release-v0.1.11-20261030` evidence.

## Earlier independent Debug Controller connection

On 2026-10-30 the peer Host is independently upgraded after the operator
authorizes a brief interruption and directs terminal execution. New Host
publication, automatic Controller reconnect, real media progression and
clipboard capability 5 are confirmed. Both complete 321-file formal/rollback
manifests pass and the maintenance task is absent. The operator confirms native
paste displays the transfer confirmation and the completed target file opens
normally. All 975,685,037 bytes are received and verified, with one file complete;
the transfer gate is clear and remote input remains active/authorized. This
qualifies the reported remote-to-local copy; reverse copy and cut/move semantics
are not requalified by this case.
See the [development log](../logs/DEVLOG.md) and the
`clipboard-peer-capability-20261030` evidence.

At the operator's request, current `f90ae29` Debug is built and launched from a
separate complete runtime directory, using the application's saved peer
credential and normal physical-network selection. The Controller is retained
connected through DHT/ICE in streaming phase. At 09:48:11 +08:00 on 2026-10-30,
it records 1,407 received / 1,368 decoded / 1,323 presented frames, zero GUI
decode/presentation failures and zero synthetic frames. Native window capture
confirms the remote red-parrot Windows desktop is visible. No input/clipboard
action or continuity test is performed. The peer Host, formal Debug executable
and previous clipboard candidate are unchanged. Evidence:
`debug-controller-connect-20261030`; see the [development log](../logs/DEVLOG.md).

## Source migration after cleaned history

The operator authorizes moving local main onto cleaned upstream `e24d06f`,
preserving effective local changes and using normal push only. Playback/startup,
input and paste-time clipboard changes are retained alongside upstream Host
restart protection and credential safeguards. Serial Debug NoPublish builds and
13 focused suites (299 cases) pass; both PowerShell build-freshness fixtures and
credential/documentation checks pass. The existing clipboard candidate and
formal executable remain unchanged. The merged build is not deployed and does
not replace that earlier candidate. See the [development log](../logs/DEVLOG.md)
and `code-sync-20261029` evidence for the source-migration boundary.

## Paste-time clipboard revision

The approved capability-5 implementation replaces automatic clipboard return
with metadata-only copy/cut offers and a separate Windows OLE STA for delayed
paste. File confirmation, verified streams, original-source move feedback and
common-capability legacy handling are implemented; see the
[product contract](../architecture/remote-workspace-v013.md#product-contract).
Local build, regression and independent-candidate evidence is tracked on the
[runtime board](MODULE_KANBAN.md#x00-cross-module-delivery).

The initial candidate-only delivery is followed by the authorized peer Host
upgrade and the successful physical remote-to-local native copy described
above. Source/fixture checks cover both directions, while that physical copy
does not qualify reverse native copy or real application cut/move deletion.
Preserve independent recovery for future serving-endpoint changes. No
continuity or stress test is requested.

## Recovered Controller GUI stall

Read-only analysis confirms a roughly 151-second GUI heartbeat gap around
14:05:24–14:07:56 +08:00, with frame dispatch delayed 149 seconds while the
runtime continues receiving media. The exact blocking call remains unknown:
recorded log-widget/paint work does not account for that interval, and no
incident-time stack is available. Local GUI/runtime BelowNormal priority and
maintenance priority inheritance are verified leads, not a proven direct cause;
post-recovery CPU is about 35%. Preserve the recovered session and unrelated
workloads. No source/build/restart/priority change or continuity run. Evidence:
`gui-hang-20261029`; see the development log. This is separate from the input
pause repair below and has no new task ID.

## Current Controller input-pause repair

The Host's 64-message ingress inbox overflowed at 11:19; its separate event
queue peak stayed 17 and rejected-batch count stayed unchanged. Coalesce only
consecutive absolute mouse-motion or empty-sync messages within the same epoch
and geometry; preserve key/button/Stop ordering and the critical-overflow gate.
During workspace transfers, send one held-state release and suspend periodic
syncs, avoiding the reproduced 256-entry ACK exhaustion at about 128 seconds.
Report the actual ACK-limit error. A later DDA access loss at 11:34 recovered
through WGC; it incorrectly replaced an already-paused reason with `no_video`.
Preserve that original cause while retaining the active-control capture-loss gate.
Debug build, 31 runtime cases, input-session/capture recovery suites and 149 GUI
cases pass (one private-context case rerun under the normal Windows user).
Both independently built Debug candidates are deployed with verified full rollback bundles; new DHT publication, old-Controller/new-Host interoperability and final-pair real-media reconnection pass. The operator cancels the planned continuity validation; its temporary receiver is closed and no automated test clicks or keys are sent. Continuous-control acceptance is not claimed.
The exact scheduling delay behind the historical ingress burst is unmeasured;
new inbox depth/coalescing/overflow/pending-time counters support follow-up.
See the [input ledger](MODULE_KANBAN.md#m05-input)
and [development log](../logs/DEVLOG.md). Local evidence:
`input-control-pause-20261029/diagnosis.json` retains the earlier read-only
diagnosis; subsequent repair/build/deployment evidence is recorded separately.

## Current cross-machine connection incident

`RCD-RESTORE-20261024` is in progress. Two aligned Host/Controller generations
have identical candidate sets in both directions, with IPv4 host and srflx
candidates but no relay. Both endpoints send ICE checks and receive STUN-server
responses, while peer and unknown-source receive counters remain zero. This
locates the failure after candidate exchange; the WAN drop location, proxy
involvement and NAT mapping behavior remain unproved.

Latest local result (2026-10-24 14:39:37–14:40:07 +08:00): the existing Host
is automatically connected and streaming, with the data channel open and the
same ICE generation throughout seven observations over 30.119 seconds. Real
capture advances by 1,217 frames, encoding and transmission each by 843;
synthetic frames and capture/encode/transmit failures remain zero. The strict
real-capture argument, GUI, runtime and executable are unchanged. The incident
remains open for fresh Controller decode/presentation and visible-picture
confirmation; no cause or completed repair is inferred from this recovery.

A read-only router check finds an enabled RedClaw ICE UDP-55000 mapping to
another interface on this same Host, where that port has no listener. The
current Host listens on its selected WLAN interface. A guarded, recoverable
mapping correction is prepared, but its read-only precheck stops because the
Host is already connected, before any router write. The discrepancy is not
established as the earlier failure's cause. Preserve the working session.

A single same-machine diagnostic datagram reaches the serving Host socket and
increments its receive diagnostics. A bounded Host runtime reconnect preserves
the GUI, executable, settings and strict real-capture requirement, with an
independent recovery worker armed beforehand. The new runtime publishes DHT and
applies a new remote description. Its first complete ICE round still fails after 102
checks with 32 STUN-server datagrams and zero peer/unknown-source reception. The
same Controller executor confirms adoption of the new offer, applied remote
description and acknowledged answer, but no open connection/channel. Its existing
Security/WFP audit read is denied. A bounded read-only script is prepared for
existing UDP events; endpoint-local approval and normal access are required.
Its active diagnostic/recovery stage also lacks local human authorization. Do not
substitute local reception, successful publication or a restart for cross-machine
media acceptance. See the [incident ledger](MODULE_KANBAN.md#x00-cross-module-delivery)
and [development log](../logs/DEVLOG.md). Local evidence reference:
`connection-restore-20261024`.

The later operator-forwarded Controller window at 12:23:38–12:25:38 +08:00
corresponds to DHT 41, Controller ICE 1034 and Host ICE 122. The Host starts checks
within that window and ultimately reports 102 sends, 26 STUN-server datagrams,
zero peer/unknown-source reception and two timeouts. The Controller reports
102 sends, 16 STUN-server datagrams, zero peer reception and two timeouts.
A fresh Host sample on one separate ephemeral WLAN socket gets six successful
responses from three existing STUN services, with one stable, port-preserving
mapping. The service's advertised alternate pair uses the same address; two
alternate-port trials also fail their post-contact change-response controls.
Filtering remains inconclusive, and none of these probes validates the serving
port's WAN inbound path. The operator confirms no TURN service and that the Host
uses Debug controlled startup with the default fixed code. Startup source and
live arguments both confirm `PRIVATE_LOCAL_CODE`; no connection-code mismatch is identified.
The next local diagnostic is a prepared, bounded capture of IPv4 UDP 55000 on
the selected Host address: at most 60 seconds, first 64 bytes per packet, local
results only. It preserves the serving runtime and refuses existing Packet
Monitor sessions/filters. Syntax and plan-only checks pass; no capture has run.
The operator cannot currently operate desktop applications, so elevation is
deferred; the newly working connection is retained without a capture or further
reconnect. Fresh local continuity evidence is
`host-auto-connected-continuity.json` under the same local evidence reference.

## Current optimization work

**X00-T27 is done under the operator's revised optimization-acceptance criterion
(2026-10-01).** The operator accepts an implemented optimization with a clear
benefit established by source analysis. The current source audit confirms P1's
bounded batching/hidden-view work removal and P2's fixed nominal clock/GOP/budget,
supported by retained functional checks. Existing scoped P3/P4/P5 measurements and
P6 attribution complete the phase record. Source-audit evidence:
`t27-static-acceptance-20261001-01`; see [accepted scope and code evidence](../testing/video-link-optimization-x00-t27.md#accepted-optimization-scope-2026-10-01).
P1's empirical >=20% real-Controller tail target and isolated P2 latency benefit
remain unmeasured/unconfirmed; those former targets no longer block closure.
The old Client's refused interface was not restored and no old-Client identity
was proved. No runtime, permission, source, build or load change occurs in this
closure; only acceptance/status documentation is updated at that T27 decision.
The later bounded T29–T31 follow-up below temporarily closes T30/T31 by explicit
operator instruction; their historical incident causes remain unknown.

### Bounded T29–T31 follow-up (2026-10-01)

The operator requests Linux minimal joint checks and one further T30/T31 review,
allowing temporary closure if the historical causes remain unproved. A standalone
production-code test build and three local rounds pass (9 CTest executions,
21 GoogleTest cases, 60 software codec frames, zero failures/skips). One artifact
is dispatched to operator-selected Linux chat 设置 RedClawDesktop. Its T29 result
passes three rounds/60 frames; four LP64 type deductions initially block T30/T31.
Those are repaired without policy changes; three local T30/T31 rounds pass and the
same executor receives the incremental patch for its previously unrun groups.
Supplemental Linux checks pass three rounds each (6 CTest / 18 case executions,
zero failures/skips; T29 is not repeated). Source and injections establish
attribution limits, not the old stall cause. T30/T31 are temporarily closed by the
operator's instruction, with historical causes unknown and incident_complete=false.
No serving runtime or network/pacing policy changes. See
[bounded review](../testing/video-link-linux-checks-20261001.md); final task
status follows the [ledger](MODULE_KANBAN.md).

### Retained measurement and execution history

The operator authorizes **local Intel P2 Host/Client verification** after asking
why P1 diagnostic access was refused. Nine real DDA/QSV low/high/low source windows
complete with nominal 30 FPS, time base 1/30 and GOP 60; geometry changes and one
DHT/ICE media-channel recovery are verified. Main-app hash12 `47087D9C0484` is
unchanged, with its source commit unproved. Two isolated codec-budget tests pass,
including QSV requested 1/5/30 FPS and monotonic per-frame PTS. Live adaptive target
1→30→1 and isolated P2 performance benefit remain unqualified. All owned test
processes are stopped, with no main-app rebuild/replacement or persistent settings
change. The initial file-signaling manual reconnect fails; a separate normal
DHT recovery succeeds. Its raw sampler timeout is an instrumentation false
negative because QA status omits recovery fields; retained logs/GUI samples prove
10 s of post-recovery progression. Opaque references `t27-p2-local-20261001-03`
and `t27-p2-local-20261001-04`; see [P2 checks and limits](../testing/video-link-baseline-20260928.md#local-intel-p2-verification-2026-10-01).
P1's historical old-Client Debug Control access refusal is scoped to that endpoint
and execution context. Its exact cause is unproved. Fresh owned local endpoints
work through normal approval, without retrying or bypassing the old refusal.
The P1 matched real-video 80-lines/s tail comparison remains unmeasured; this
local P2 observation alone does not supply it. The later source-based acceptance
decision is recorded above.

The operator prioritizes **X00-T27 P1 and P5 acceptance**. The Intel machine's
local P5 comparison now completes six valid windows, each with 10 s warmup and
at least 60 s measurement. Real DDA capture is 1680×1050 and QSV encoding is
1584×990 at 4267 kbps, nominal 30 FPS, time base 1/30 and GOP 60. Three-run
CPU/GPU medians are preparation 7.482/0.361 ms, total encoding 15.248/8.175 ms
and measured process CPU 27.064/5.752% of one logical core. GPU input confirms
zero readback/copy/fallback; all 7720 measured attempts produce output. GPU private
memory is higher (119.828/216.555 MiB median). Actual scene cadence is about
21 FPS; sustained 30 FPS and network/display tail acceptance are not established.
No RedClaw application was running at this local preflight. All owned scenes and
profilers have stopped; no application rebuild/replacement or persistent settings
change occurred. Evidence: `t27-p5-intel-local-20261001-01`; see
[local Intel acceptance](../testing/video-gpu-input-p5-20260929.md#local-intel-matched-acceptance-2026-10-01).
P1's historical peer real-Controller log comparison remains incomplete after its
access refusal. T30's recorded anomaly is retained; X00-T31 is
not being executed and is not an additional T27 completion gate. Network diagnosis
remains stopped. T30 repair `0d43f8c` and T27 profiler `d2930f0` are pushed.
The peer reconfirmed that P1's Client Debug Control access remains refused and
its execution environment offers no normal approval channel. The operator chose
to retain P1 as blocked and finish P5 first. The same peer task built the correct
`d2930f0` QSV/CPU/GPU v2 profiler in isolation using existing dependencies.
That historical CPU/QSV attempt returned `0x80070005` from DDA `DuplicateOutput`
before warmup; it has zero valid windows and its profiler load ended. Its API
failure cause remains unidentified. A later local scene-script refusal came from
omitting the repository's process-scoped Windows PowerShell launch parameter;
normal approved execution now succeeds in all six current DDA/QSV windows.
The reused profiler's binary hash12 is `127D829E511E`, checked before and after
sampling, with encoder/profiler sources unchanged from `d2930f0`. The physical
capture requirement corrects a DPI-virtualized logical-size reading. Historical
records remain in the [startup-failure section](../testing/video-gpu-input-p5-20260929.md#resumed-intel-build-and-capture-startup-blocker).
The exact pushed candidate passes the Debug build/publication, focused checks,
336-file verification and command-entry check. The operator then authorized
replacement/restart: `d2930f0` is now deployed, formal/rollback manifests pass,
DHT is published and connected real-media counters advance. The one-shot
publication-recovery supervisor and upgrade worker have cleaned up. After the UI
observer could not enumerate a Client window, the operator accepted existing
decoder logs. Same-peer evidence `clog-20260930-01` confirms post-reconnect decode
+147 and presentation +145 in 5.006 s, with zero decode/presentation failures.
The Host-received viewport remains 1920×1001; no fresh visual-quality claim.
Three matched DynamicLog windows now complete: 3680 frames sent, two deadline
drops, zero in-flight blocks and zero overflow. Candidate Host-frame-age P99 is
69.911 [35.177, 93.526] versus 41.780 [34.551, 41.857] ms; pacing/RTT differ and
no latency improvement is confirmed. Window 2 has a 6.215 s complete-frame-send
gap followed by IDR recovery, with long token-wait/transport-state regions and
zero in-flight wait. **X00-T31** records separate bounded attribution of this
new stall; scheduling versus mutex/callback delay is not yet distinguished.
Owned load is stopped and the same Host remains connected. Historical T30
incident attribution and broad live tail acceptance remain unresolved. See the
[repair evidence](../testing/video-send-attribution-20260929.md#expiry-driven-accounting-repair-while-preserving-the-running-session).
The [P4 publication audit](../testing/video-link-baseline-20260928.md#p4-publication-stage-audit-from-retained-cpu-recordings)
recovers a measured stage improvement from existing records, with different
network identities explicitly excluded from full latency claims. Peer P1 live
log injection remains blocked by its prior local Debug Control access refusal.
The [independent input profiler](../testing/video-gpu-input-p5-20260929.md#independent-cpugpu-profiler-for-the-remaining-intel-comparison)
is locally validated. Earlier peer Provider exit 125 and capture-startup failures
remain historical incomplete attempts. The 2026-10-01 direct local Intel result
supersedes their pending P5 measurement status, with all owned loads stopped.
It does not verify the current cross-LAN application/connection state. The
following deployment and connection observations are retained from 2026-09-30;
At that stage T27/T30 were not declared fully accepted. T27's later revised-scope
closure is recorded above; T30 remains unresolved.

X00-T27's accepted scope is on the [task ledger](MODULE_KANBAN.md) and
[phase plan](../testing/video-link-optimization-x00-t27.md). Last recorded cross-LAN roles were
**local controlled Debug Host / remote Client**. The serving `d2930f0` includes
the earlier X00-T28 wake optimization, with retained credentials and effective
ICE port 56000. X00-T28's three DynamicLog wake windows on `e787ca5` remain
historical passed evidence, not measurements of the new expiry-refresh repair.

**The local NVIDIA P5 GPU preparation/encoding regression is resolved.** After
operator picture confirmation, an initial 711 kbps batch was rejected because the
CPU/unrepaired-GPU references use 4267 kbps. A controlled reconnect of the same
candidate restored the matched codec budget. All nine fresh fixed-scene windows
then passed configuration checks. Dynamic three-run medians for CPU / unrepaired
GPU / repaired GPU are 21.30 / 15.78 / 21.30 FPS, 11.48 / 29.63 / 0.22 ms input
preparation, 21.17 / 57.61 / 12.68 ms total encoding and 76.04 / 180.26 / 47.06 ms
Host capture-ready-to-last-send P99. Runtime CPU is 53.28 / 10.53 / 12.41% of one
logical core. Main-video CPU readback/copy/allocation increments remain zero.

DynamicLog confirms the stage regression is removed; its P99 improvement over
CPU is unconfirmed because three-run ranges overlap. Effective pacer rates and
RTT differ across runs despite unchanged policy, so not all frame-age improvement
can be attributed to the DDA change. GPU codec submission alone remains about
2.8 ms slower than CPU, even though total encoding is lower. Earlier isolated
probes establish the shared-device wait mechanism.

The 7659-row candidate trace has 7658 sent frames, one in-flight-wait drop and
zero missing timing/overflow. The drop causes a 1.10 s successful-send gap and
then recovers with IDR; aggregate failure counters stay zero. A subsequent
301.82 s dynamic run sends 6403 frames with no failure/reconnect/recovery increments,
stable runtime private memory and two clean 60 s traces. The operator confirms
normal fixed text, fine lines, color blocks and cursor. These are local Host
performance and human visual results, not end-to-end clock or pixel-diff proof.

**X00-T29 is implemented and locally validated.** Desktop initialization,
geometry rebuild and adaptation share a nominal-30-FPS geometry-based codec
budget; a 5-FPS 1778×1000 rebuild now gets 4267 instead of 711 kbps. Submission
cadence remains independent and hardware live-restart protection is unchanged.
The old-code regression fails as expected; four focused suites, software/NVENC
resize/reconnect roundtrips and Debug NoPublish main build pass. Commit `532f1a0`
is pushed, clean Debug built/published and deployed through the independent
lifecycle worker with complete rollback. DHT publication and automatic Client
reconnection are confirmed. The active 1778×1000 NVENC session reports 4267 kbps,
nominal 30 FPS, 1/30 time base, GOP 60 and confirmed GPU input without fallback.
The operator confirms reconnection. A 90/60/30-second low-source/dynamic/low-source
run passes: 15 complete diagnostic windows show output 1.0 → 21.2–21.4 → 1.0 FPS
at 4267 kbps, with zero capture/encode/transmit failure increments or GPU fallback.
No runtime restart occurs. The adaptive target stays 30 FPS and no encoded-size
change/reconfiguration increment is observed; live target-5-FPS viewport resize
and new visual quality are not established. The exact resize case remains covered
by the passed local software/NVENC tests. See the
[live recovery evidence](../testing/video-gpu-input-p5-20260929.md#reconnected-live-cadence-recovery).
See [repair scope and validation](../testing/video-gpu-input-p5-20260929.md#low-cadence-resize-codec-budget-repair-x00-t29-2026-09-30).

**X00-T30** has locally validated bounded trace v2 and an isolated reproduction
of expiry not releasing admission until the budget snapshot is refreshed. Four
focused suites and the Debug main build pass. Historical ACK/refresh records
are unavailable, so that mechanism is not yet the proven cause of frame 14176.
The candidate is published and the controlled Host replacement is verified,
with 336-file formal/rollback manifests. The operator confirmed the reconnected
picture and fixed viewport. Three DynamicLog v2 windows send all 3842 frames
without in-flight blocking, drops or sampled failure/expiry increments. Load is
stopped and the Host remains connected. Historical root-cause attribution stays
unresolved; the incident did not recur and no improvement is claimed. See the
[investigation](../testing/video-send-attribution-20260929.md#in-flight-stall-investigation-x00-t30-2026-09-30).
**X00-T28 implementation and bounded live wake acceptance are complete.** The pacer uses a cancellable
Windows high-resolution deadline timer, with condition-variable fallback and
unchanged network/queue policy. Debug main build and five focused suites pass.
Three isolated rounds show mean wait overshoot 13.210 → 0.388 ms/wait; this is
a primitive result, not a video-latency claim. Pushed `e787ca5` is clean Debug
built/published and deployed through the independent worker, with verified
336-file formal/rollback bundles. After automatic Client reconnection, three
DynamicLog windows send all 3855 frames without drops, in-flight blocks or sampled
failures. Ordinary-frame overshoot falls 5.947 → 0.319 ms/frame; queue P99
21.055 → 14.586 ms and Host frame-age P99 47.136 → 41.780 ms. Effective pacing
is 21677 versus 11217 kbps and RTT differs, so total tail gains are not isolated
to the timer. CPU and FPS improvement are unconfirmed. Load is stopped, the Host
remains connected and no background monitor is installed. Retain X00-T30
diagnostics for recurrence without claiming its historical cause is resolved.
See the [live wake evidence and limits](../testing/video-send-attribution-20260929.md#reconnected-three-window-wake-acceptance).
P1 remote Controller tail benefit and isolated P2/P4 gains remain unconfirmed.
Intel local preparation/total-encoding/CPU comparison is now complete in the
[local Intel acceptance](../testing/video-gpu-input-p5-20260929.md#local-intel-matched-acceptance-2026-10-01).
See the [matched repair acceptance](../testing/video-gpu-input-p5-20260929.md#matched-acceptance-after-the-dda-repair-2026-09-30)
and [mechanism diagnosis](../testing/video-gpu-input-p5-20260929.md#dda-shared-device-wait-diagnosis).

The QSV bridge maps leased D3D11 surfaces into the derived QSV context and keeps
the visible crop. Each surface is its own 16-aligned render-target NV12 texture;
a decoder-target array encoded slice 0 on Intel HD Graphics 530 and produced a
black picture. The strict Intel gate now passes on that device, including
resize and device replacement, with zero GPU-input fallbacks.
See the [repair and validation limits](../testing/video-gpu-input-p5-20260929.md#qsv-surface-pool-and-mapping-repair).
The earlier Intel functional gate is separate from the newly completed local
Intel performance comparison; neither establishes a cross-LAN Intel latency gain.

The previous local-Client/remote-Host run confirmed normal video and the DISPLAY2
thumbnail repair: deployed `8c4fc09`, advancing revisions 1761→1777 and no failures.
The peer's QSV path had latched CPU fallback, and its active DDA backend differed
from the WGC [remote-Host baseline](../testing/video-link-remote-host-baseline-20260929.md).
That baseline contains nine valid windows / 15980 sent frames, no overflow or
sampled failure increments, capture-copy 4.36 ms/frame and input preparation
12.90 ms/attempt. The [earlier local-Host evidence](../testing/video-link-baseline-20260928.md)
and this remote-Host baseline remain historical; changing roles requires a new
matched baseline, now recorded in the P5 acceptance above. This historical run
does not establish QSV performance improvement.

[P6 offline attribution](../testing/video-send-attribution-20260929.md) is complete
for the former local Host. X00-T28 retains the separately scoped wake-lateness
follow-up. Detailed remote tail/visual comparison remains open on the task ledger;
the local NVIDIA regression and Intel stage/CPU comparison are resolved within
their documented scopes. The recorded five-minute
run is continuity evidence, not a passing latency/quality acceptance.

## Current release

### v0.1.10 (2026-10-22)

RedClawDesktop [v0.1.10](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.10) is published from `9dddd4a` as a Windows x64 Developer Preview / GitHub Pre-release. It combines M10-T05 connected-Host update-restart protection with the retained Controller layout repair below. Standard Debug/Release builds, 28 focused cases and all 126 automatic Release CTest suites pass without failures or skips. Local real-capture fixtures pass v0.1.9 compatibility in both directions plus a DHT rolling Host upgrade and automatic Controller reconnect. The 336-file ZIP is 355,891,456 bytes (ZIP hash12 `b8926d4c6bef`, EXE hash12 `0cee72fba191`); local extracted startup, server size/digest checks and [cloud package verification](https://github.com/70565912/RedClawDesktop/actions/runs/39794819800) pass. Source Docs Governance passes; [source Windows CI](https://github.com/70565912/RedClawDesktop/actions/runs/39790047142) remains in dependency configuration. See [release notes](../releases/v0.1.10.md) and the [development log](../logs/DEVLOG.md). No peer protocol changes, actual system restart or serving Host replacement are part of publication; forced deadlines/critical shutdown remain outside the protection guarantee.

### v0.1.9

RedClawDesktop [v0.1.9](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.9) is published on 2026-10-18 from `8c1c1d0` as a Windows x64 Developer Preview / GitHub Pre-release. It includes operator-accepted input-recovery rearming, the RedClaw-styled prompt and independent Host publication/rollback safeguards. Release build and final coverage of 126 automatic suites pass after correcting three test-fixture synchronization issues; original failures and focused rechecks remain explicit in the [development log](../logs/DEVLOG.md). The 336-file ZIP is 355,879,690 bytes (ZIP hash12 `644d7ad0e2cc`, EXE hash12 `d11860fa2e3b`); server digests, sizes and embedded identity match locally. Local extracted startup and [cloud package smoke](https://github.com/70565912/RedClawDesktop/actions/runs/39092547894) pass. Source Docs Governance passes, but [source CI](https://github.com/70565912/RedClawDesktop/actions/runs/39092188087) stops before compilation because the AMD AMF 1.5.3 dependency archive does not match its expected hash; integrity validation remains enforced. Local Debug is independently upgraded, its complete candidate/rollback manifests verified, and the Controller reconnects to real media. See [release notes](../releases/v0.1.9.md).

### Source-CI AMF dependency repair (2026-10-18)

The historical v0.1.9 source-CI failure above is addressed by a [verified AMF 1.5.3 overlay](../../vcpkg-overlays/ports/amd-amf/README.md). AMD's replacement release asset matches its official SHA256 and all 57 headers match the full tagged source commit. A fresh isolated vcpkg install passes with archive/license SHA512 validation, binary caching disabled and strict port checks. The follow-up also replaces the removed FFmpeg 9 pixel-format field with the supported query API while retaining older-version compatibility, and saves validated dependencies before compilation. Run `39131099228` passes dependency configuration and unit compilation; 82 of 86 test suites pass. The follow-up repairs runner-specific journal ownership, PowerShell BOM handling and Unicode fixture conversion; all four affected suites pass locally. Full Windows acceptance is tracked by the `ci-unit-tests` check on the follow-up commit. The published release artifacts and serving runtimes retain their previously verified identities.

### Controller reconnect layout follow-up (2026-10-18)

The reported centered reconnect picture has a 1920x225 canvas and 400x224 video. The earlier D3D11 repair remains present. The current layout fix synchronizes a retained window before viewport measurement and on its first ready frame; the failing compact-layout regression now passes. Debug build/publication, 11 focused UI cases, the D3D11 integration suite and three isolated local real-capture reconnect rounds pass with full canvas geometry and zero decode/presentation failures. The daily Debug Controller is updated and left running. Its DHT is reachable but no remote publication is currently observed; the original complete field trigger and a new physical-peer reconnect are unverified. See the [development log](../logs/DEVLOG.md) and `playback-reconnect-layout-20261018` evidence.

### v0.1.8

RedClawDesktop [v0.1.8](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.8) is published on 2026-10-14 from `fc2cc67` as a Windows x64 Developer Preview / GitHub Pre-release. It separates negotiated navigation request IDs from Host capture revisions and repairs D3D11 playback resource recovery. See [release notes](../releases/v0.1.8.md).

Standard Release build/publication and the full 125-suite automatic CTest collection pass without failures, disabled suites or skips. Five real-capture Release pairings cover new/new and v0.1.6/v0.1.7 in both directions, with 17 expected navigation results. The final ZIP has 342 files / 359,443,421 bytes; ZIP hash12 `527957708a01`, EXE hash12 `e3af2d1635ce`. Server asset digests/sizes and the embedded manifest match local artifacts. Local extracted startup and [GitHub package smoke](https://github.com/70565912/RedClawDesktop/actions/runs/38505023571), including full cloud download/hash/startup verification, pass. The slow duplicate local download is retained as a partial file, not claimed as completed. Source Docs Governance passes; source CI unit tests remain in progress at this snapshot. v0.1.4/v0.1.5 original-package startup issues leave their live compatibility unqualified. No serving runtime is replaced by publication; evidence `release-v0.1.8-20261014`.

### v0.1.7

RedClawDesktop [v0.1.7](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.7) is published on 2026-10-10 from `19c7080` as a Windows x64 Developer Preview / GitHub Pre-release. It includes Controller navigation revision synchronization, retained control intent across desktop/region changes, right Shift normalization, Debug stale-runtime rebuild/publication and atomic upgrade receipts. See [release notes](../releases/v0.1.7.md).

Standard Release build/publication and three rebuilt focused input/UI/capture suites pass 182 cases with zero failures/skips. The final ZIP has 336 files / 355,870,306 bytes; ZIP hash12 `4daa9c88a994`, EXE hash12 `20073e63d7e2`. Both server asset sizes/SHA256 digests, the downloaded checksum file, remote tag and embedded source/executable manifest are verified. Local extracted startup and [GitHub released-package smoke](https://github.com/70565912/RedClawDesktop/actions/runs/37961231591) pass. Docs Governance passes; the separate source CI unit workflow is still running at this snapshot. The operator's second-display/control confirmation belongs to the prior Debug deployment, not a new Release performance gate. First preflight/temporary-cleanup failures and repairs remain recorded in the [development log](../logs/DEVLOG.md); evidence `release-v0.1.7-20261010`.

### v0.1.6

RedClawDesktop [v0.1.6](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.6) is published on 2026-10-01 from `24bad14` as a Windows x64 Developer Preview / GitHub Pre-release. It includes X00-T27–T29, the T30 expiry refresh, portable checks and the release-checkpoint wrapped-log scroll repair. T30/T31 retain operator-approved temporary closure with historical causes unknown. See [release notes](../releases/v0.1.6.md).

Standard Release build/publication and thirty selected automatic suites have passing final outcomes. The final ZIP has 336 files / 355,871,643 bytes; ZIP hash12 `7415034eb54a`, EXE hash12 `c299311c033d`. Both server asset SHA256 digests, the downloaded checksum file, remote tag and embedded executable/source manifest are verified. Local extracted command startup passes; [GitHub package smoke](https://github.com/70565912/RedClawDesktop/actions/runs/36819801648) succeeds. The full 125-suite local matrix and new physical/performance acceptance are not claimed; the separate CI unit build was still running at publication verification. Raw evidence: `release-v0.1.6-20261001`. Publication does not replace a serving Host or change its session, credentials or network settings.

### v0.1.5

RedClawDesktop [v0.1.5](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.5) is the preceding Windows x64 Developer Preview, published on 2026-09-23 from `9a7483b`. It supersedes [v0.1.4](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.4). It adds optional remote system audio: Host shared-mode loopback, Opus on `redclaw-audio-v1`, and Controller XAudio2 playback. The playback thread initializes COM, drains a lock-free frame cache immediately, and leaves the output open until remote sound is turned off or the session ends. The operator verified audible playback on a Debug Controller against the existing peer Host. That Host was not replaced, so the listen check does not prove the 20 ms capture pacing in this package. Connection passwords remain mandatory, so passwordless releases including v0.1.3 are rejected. The public tag and both uploaded assets were verified; the 336-file ZIP is 348,401,429 bytes and its SHA256 is `f163faa3f975b4f4e87d6f2a51c25b24d73c04d2f45f41d03e088fa0b29860bf`, matching the GitHub asset digest. Local extracted-package startup passed. v0.1.4 remains the 2026-09-22 package from `4032409`. Recording this identity does not move the v0.1.5 tag.

The portable ZIP is the only binary distribution for this release. The service MSI remains an unsigned development scaffold and is excluded from the release.

## Verified local baseline

X00-T24 streamlines the connection homepage into two columns with single-entry password saves, independent Show/Hide controls and a collapsed More settings panel. Native page tests cover both supported window sizes and high DPI. On operator request, the local Debug Host was subsequently rebuilt and started with its existing DPAPI-protected credential; startup reached `dht_waiting / offer_ready` with DHT reachable. Source synchronization includes upstream `6b6e930` (independent playback window and physical-pixel input) and `18b80b4` (Debug-default local workspace control). See [current task status](MODULE_KANBAN.md) and [validation log](../logs/DEVLOG.md).

X00-T23 adds mandatory connection passwords to the current Debug candidate. Both peers must implement authentication v1; existing passwordless releases are explicitly rejected, without a same-version requirement. Local desktop, wrong-password recovery, actual mixed-binary rejection and privacy qualification passed; see [DEVLOG](../logs/DEVLOG.md) and [connection setup](../architecture/connection-password-v1.md). Running user instances and public release assets were not replaced.

X00-T20 is locally complete for the reproduced long-session sender collapse. The first latency-bounding deployment improved a 45-second trace to 27.411 FPS and two gaps above 300 ms, but a five-minute soak still exposed repeated feedback-driven collapse to 162 kbps / 1.3 FPS and an incorrectly learned 806 ms / 21-frame queue target. The final controller cancels unconfirmed probe increments before penalizing the baseline, requires repeated RTT/media pressure, drains from the median of recent valid delivery samples rather than a single low batch, and excludes token-paced waits from ordinary FIFO learning. The final 45-second trace contains 1256 contiguous sent frames at 27.918 FPS, zero gaps above 300 ms and a 161.99 ms mean keyframe pacer duration. A 300.511-second same-instance soak sustained 27.673 FPS overall; all 31 ten-second windows were 26.2–28.4 FPS, pacing adapted within 6.792–11.826 Mbps, the FIFO remained one frame / 33.333 ms, and loss, deadlines, dependency drops, encode/send failures and session interruptions stayed zero. This is materially better than the original 19.384 FPS / 15 gaps above 300 ms / 440.41 ms mean keyframe pacer baseline and the intermediate 1.3 FPS collapse. One affected automatic target and each final Debug main candidate passed once; no full matrix was repeated. Commits `cf9e368` and `4c1bbb2` are local only. No GOP/VBV/resolution or wire schema changed; broader path diversity and subjective visual assessment remain optional developer evaluation, not an automatic release gate.
X00-T21 delivers an independent Debug candidate for the opt-in current-user workspace API. GUI and scripts share terminal, transfer and clipboard coordination over the existing P2P connection. The main build, 23 automatic suites (323 cases, zero skips, including runtime options), 23 actual API checks, both mixed-version directions and an old-to-candidate Host rolling upgrade passed. The existing user runtime was preserved. Clipboard tests used injected adapters; no actual application paste or GitHub Release binary publication was performed. See the [API contract and examples](../architecture/workspace-control-v1.md) and [qualification summary](../logs/DEVLOG.md#2026-09-21--workspace-control-api-x00-t21).

Source synchronization subsequently combined X00-T21 with the five Host-side commits through `2d9fbca`. The merged Debug main build and nine focused workspace/media regression suites passed with zero skips. The original candidate archive and its GUI/mixed-version qualification retain their earlier source identity; this merge was not repackaged or switched into the user's running instance.

Latest X00-T20 follow-up: adaptive-sender implementation `9324053` is pushed and deployed to the local Host under the operator's subsequent authorization. The existing verified Debug candidate was packaged without repeating build/tests. Independent full-directory upgrade completed; all 337 installed files and the complete rollback manifest verify, and launch settings are preserved except the coordination build revision. The new Host runtime is running and the peer subsequently reconnected: phase=streaming, connected=true, captured=5698, encoded=1901, transmitted=1888 and synthetic=0 at the bounded status readback. Nine new automatic cases and affected regressions remain valid implementation evidence, not proof of field performance. No GOP/VBV/resolution or wire-schema changes. Next: compare bounded matched-scene sender/media metrics; startup/reconnection are confirmed but the performance incident remains open. See the [task ledger](MODULE_KANBAN.md) and [diagnostic handoff](../testing/desktop-latency-quality-investigation-20260915.md).

X00-T20 post-deployment diagnosis found further recovery defects: capture availability/region changes reset transport sequence without a connection epoch reset, while both feedback endpoints retain monotonic gates; NVENC forced I-frame requests were not configured as forced IDR. Same-instance media feedback froze after capture generation changes and pacing fell from 3806 to 638 kbps; transmission dropped from about 22.6 to 4.25 FPS. The follow-up preserves sequence by default and resets it explicitly only at connection-epoch boundaries, and verifies NVENC `forced-idr=1` during initialization. Three focused recovery cases, one local developer-selected NVENC H.264 standalone-IDR case and one Debug NoPublish main build passed; prior clock tests are reused. Implementation `f75ac19` is pushed and deployed to the local Host with a verified complete rollback bundle; the peer reconnected. A 40-second same-instance interval transmitted 853 real frames (21.32 FPS) with ACK +1148 and no additional stream failures or pacer deadline drops. This is not a matched-scene trial or long-session proof; capture generation did not change in the window, and individual 3–4-second stalls remain unclosed. Details are in the [diagnostic handoff](../testing/desktop-latency-quality-investigation-20260915.md).

X00-T20 addresses long-session false media queue accumulation: current Host sampling confirmed repeated media-estimate-driven backoff to 1 FPS / 400 kbps while capture stayed near 60 FPS and sampled loss/DataChannel buffering remained zero. Bounded clock-rate compensation passed the 15-case adaptation/timing suite, media-transport CTest and Debug NoPublish main build. Virtual +30 ppm over 160 minutes now produces 2 ms instead of the former 287–288 ms false queue, while real queue steps remain visible. The operator subsequently authorized immediate Host replacement: the verified full candidate bundle was installed with an intact rollback directory and unchanged launch arguments; the new Host reconnected and resumed media transmission. Long-session field effectiveness remains unverified; restart/reconnection is not incident closure. See X00-T20 in the [task ledger](MODULE_KANBAN.md) and the [diagnostic handoff](../testing/desktop-latency-quality-investigation-20260915.md).

The explicitly authorized Controller restart is now complete: the GUI/runtime uses the published `f5c9bfe` Debug bundle, preserves UDP 55000 and the existing connection settings, and has returned to `streaming`. A five-second sample advanced decoding by 25 and GUI presentation by 24, with zero synthetic frames or decode/presentation failures. Two remote srflx candidates are present; the selected remote port is not exposed by the status receipt. Exact identities and counters are retained in local generated reports. This supersedes the pre-restart state in the publication checkpoint below.

The Controller-side checkout has synchronized `f5c9bfe`, preserving existing local launcher/documentation work. Its prior runtime received remote UDP 55000 candidates while a separate authenticated probe to the peer's mapped UDP 55001 succeeded. Standard Debug build/publication and all five focused candidate/SDP/native mapped-port cases passed with zero skips. Published native files matched the build outputs, required runtime files were present and the command-entry smoke passed. The previous complete Debug directory was retained. The running Controller has not been replaced; no new physical desktop connection is implied. The [cross-LAN runbook](../testing/cross-lan-dual-machine-integration-playbook.md#8-失败分类) records the port distinction and evidence limits.

X00-T19 corrects UPnP external endpoint advertisement without changing wire schemas or requiring a peer upgrade. The Debug main build and five focused local cases passed, including native ICE/control-message delivery through a differently numbered mapped port; one test-only Winsock initialization omission needed an isolated recheck. Physical peer connection is a separate live result, not implied by this local pass. The operator authorized commit/push and local Host deployment; generated run reports retain exact artifact and runtime identities.

The initial M10-T03 implementation checkpoint replaced Controller fixed panels with four owned floating tasks and a movable translucent task bar. Debug NoPublish build and 14 focused local automatic cases passed; the old Host autoresize fixture needed initial asynchronous layout settling and passed an isolated recheck. The final native-activation correction also passed its two directly affected focus/toolbar cases. No full matrix or cross-LAN run was repeated for that implementation checkpoint. A subsequent authorized operation pushed `aec5d42`, deployed the local runtime and switched this machine to Host; peer update preparation was reported complete, but the reversed connection remained at ICE. Published v0.1.3 assets were not replaced. See the [presentation contract](../architecture/remote-workspace-v013.md#floating-presentation-revision-m10-t03) and [development log](../logs/DEVLOG.md).

For v0.1.3, serial Release build/publication and Debug NoPublish build succeeded. Runtime C++ is unchanged from main `88a3803`; this release task changes version metadata, documentation, automatic test registration/runner and packaging. Reuse the recorded functional, local endpoint and supported-version results instead of repeating them for publication. The reorganized 24-suite automatic selection passed with zero case skips; the runner's own regression and syntax checks passed.

A redundant new Release sweep was stopped on the operator's 2026-09-20 instruction not to repeat tests. Before cancellation it recorded four failed DHT listener cases reporting TCP bind error 10013; the sweep is incomplete, not a passing full run. Keep that log and distinguish it from the earlier passing coverage. Do not silently rerun it, suppress the failures or convert cancellation into acceptance. Final package integrity/startup and published-asset checks are separate from rerunning functional tests.

Historical v0.1.2 candidate evidence: serial Debug/Release builds and an earlier 102-target CTest sweep passed. After the Agent approval correction, a full sweep recorded one UI heartbeat failure and a DDA environment skip; the focused UI rerun passed while DDA remained denied. Focused recovery/cursor and isolated rollback/Agent-job-independent upgrade checks passed. Earlier local DDA/WGC/GDI probes, both pre-upgrade Debug directions, and both public v0.1.0/v0.1.1 directions displayed real video with zero synthetic and decode/presentation failures. A DHT mixed-version Host restart recovered; candidate ZIP hashing/extracted startup passed. Preserve the original artifact scope; physical cursor/recovery and actual peer rollout are optional developer evaluations, not release gates.

The controlled local native-size comparison measured 17.71% / 17.53% total CPU and 480.9 / 490.0 MiB working set for the old/new four-process GUI/runtime pair. This is one matched-scene observation, not a performance-improvement claim. Native QSV frame-pool recreation could not run on the local driver: D3D11-to-QSV device derivation failed, and the runtime retains its existing CPU-upload stability policy. Real Provider readiness and diagnostic paint replay were opt-in skips inside the otherwise passing full CTest run.

- Debug and Release builds use `build.ps1` so the matching app-local runtime is staged under `release/<Configuration>`.
- The local two-GUI path has exercised real capture, encode, transport, decode, presentation, authorized input, and Control/Media/Agent channel activity.
- The default ICE UDP port is 55000. GUI, CLI, runtime profiles, and integration scripts propagate the same setting. Local two-process tests use Controller 55001.
- UPnP targets the configured ICE UDP socket; the router-assigned external address/port must also enter ICE as a standard additional srflx candidate. X00-T19 closes the former diagnostic-only mapping result path, including routers that assign a different external port. DHT keeps its independent listening port and does not request a router mapping.
- GitHub Release publication triggers a checksum, archive-content, and packaged command-entry smoke on a fresh hosted Windows runner. Human-dependent capture/GPU/topology/input/Provider evaluations remain optional developer work, not release gates.
- Startup reserves the configured ICE port so an occupied port fails early instead of silently changing the runtime contract.

## Verified cross-LAN checkpoint

The latest recorded physical Controller-to-Host Debug run (2026-09-20) connected through public DHT and a direct NAT path. Real H.264 receive, hardware decode and GUI presentation advanced without failures; one approved Cursor task completed. A temporary target visibly consumed a GUI click and a QA-protocol digit. This does not qualify physical-keyboard capture, TURN, a new Release build or actual workspace capability negotiation. Detailed machine-specific evidence remains outside Git.

## Acceptance policy

Functional correctness, channel continuity, real media progression, input authorization, package integrity, and absence of decode/presentation failures remain release requirements. Strict performance targets are engineering observations because results vary by hardware, driver, resolution, and network. A measured code regression still requires investigation, but an unmet aspirational threshold alone does not block feature development or this Developer Preview.

Use the [automated test matrix](../testing/test-matrix.md): unattended local tests own functional boundaries and local Host/Controller owns cross-component/supported-version compatibility. Only fully unattended cases enter automatic sequences and version-release requirements. Physical keys, actual application paste, real login/UAC/consent, special desktop/topology and visual assessment are developer-selected manual evaluations, not pending release gates. Do not request human completion after an automatic run, and do not claim unperformed physical coverage. Product security/compatibility rules remain unchanged.

## Open work

1. Expand physical cross-LAN coverage across additional NAT types and validate configured TURN fallback.
2. Harden, sign, and validate the unattended service installer before publishing an MSI.
3. Continue GUI scheduling and large Agent-output optimization against the product performance baseline.
4. Resume Android-first portable client work after the Windows connection flow is stable.
5. Add an explicit network-exit model to both Host and Controller launch paths for System default, a selected physical/virtual adapter, and system proxy scope. Keep TURN as the ICE relay fallback and do not present HTTP proxy support as DHT/ICE UDP transport.

## Operator boundary

For cross-machine Agent collaboration, use the [remote Agent result contract](../../.agents/skills/remote-agent-result-contract/SKILL.md). The Controller specifies the authorized objective and acceptance results; the endpoint Agent owns local permission decisions, method selection, execution and verification, returning redacted outcomes only. Keep raw endpoint context local and preserve genuine safety/authorization boundaries; an unrelated stage failure must not block independently authorized work. Replacing a live Host requires a finished build and a rollback task that does not depend on the current session and can relaunch the previous program. Stop the old Host only after a new session record is visible. `connected=false` with `remote_revision=0` and `fetch_hits=0` means the Host is not publishing.

The repository is not a communication or signaling exchange. Cross-machine coordination uses the established Control/Agent channels when connected and explicit operator actions during recovery. Runtime signaling, encrypted blobs, local paths, credentials, and evidence archives remain outside Git.

## Resume point

Current `main` adds the v0.1.9 input-recovery prompt, prompt rearming and Host maintenance safeguards, and retains the v0.1.8 navigation-command separation and D3D11 recovery, the v0.1.7 input/startup/upgrade repairs, X00-T25 audio, accepted X00-T27–T29 optimizations, the T30 expiry refresh and Windows/Linux minimal checks. T30/T31 historical causes remain unknown after their operator-approved temporary closure. The current published checkpoint is v0.1.9 with final automatic coverage, package identity and cloud package smoke verified; its source CI dependency-download failure remains explicit above. The v0.1.8 mixed-version runtime evidence remains a historical baseline, not a new v0.1.9 network sweep. [v0.1.5](https://github.com/70565912/RedClawDesktop/releases/tag/v0.1.5) is the published package from `9a7483b`. The operator verified audible playback on a Debug Controller; the peer Host was not replaced. Physical cursor tracking on the remote peer was not requalified. Continue from this source. Do not stop a publishing Host before a session-independent rollback can relaunch the previous program.

The workspace API implementation/candidate task is complete. The operator explicitly authorized the v0.1.9 source publication, GitHub Release and local Debug replacement; those operations are verified in this checkpoint. Further physical-peer replacements remain separate operations requiring authorization. Concurrent output/file testing preserved bounded memory and sub-250 ms GUI heartbeats, but recorded lower display rates; this is retained evidence, not a performance-fix claim. The periodic-stall investigation below remains open.

The remaining engineering follow-up is periodic video-stall diagnosis (`X00-T20`). The Host-side commits received from GitHub now include feedback continuity, forced-IDR recovery and the adaptive sender, with a recorded Host deployment and reconnection. Preserve the earlier Controller keyframe-gap observations as the incident baseline; continue from the newer [diagnostic handoff](../testing/desktop-latency-quality-investigation-20260915.md) with bounded matched-scene sender/media measurements. Implementation and reconnection do not establish a field performance fix or long-session closure.

The Controller-side synchronization, documentation, local publication and subsequent explicitly requested restart are complete for `f5c9bfe` Debug. The new runtime is connected and its decode/presentation counters are advancing; continue from this running instance and its local receipt instead of repeating publication or restart. No GitHub Release or endpoint role change was performed by these Controller-side operations. Earlier Host-side authorization remains scoped to that endpoint. Do not repeat the earlier input tests or full automated matrix; the separate mapped-port probe and this actual post-switch streaming observation are distinct evidence.

Last observed runtime state (2026-09-20 input test): this machine was the `88a3803` Debug Controller, video connected and remote input paused after the temporary target disappeared. The pending request for the operator to type a digit was withdrawn. This is a recorded checkpoint, not a fresh liveness claim. No subsequent deployment, peer restart or role change is implied by the test-process reorganization.

The target's visible click counter and digit are valid application-consumption evidence. The peer's six received batches and twelve injected events support transport/injection; an additional peer application readback is not a required duplicate gate. Physical-keyboard Hook capture is not proven by software-injected keys. Any physical-key test is now optional developer evaluation, not an automatic follow-up or release condition; the safety filter stays intact.

The v0.1.3 package/tag/publication task is complete; do not rerun completed functional tests. Its 334-file ZIP passed local extraction/startup and published-asset verification. Existing transfer, terminal, upgrade/rollback and mixed-version evidence on `X00-T16` stays scoped to its artifacts. The cancelled sweep's TCP bind diagnostic remains recorded, not a passing result. Do not schedule manual clipboard/key/peer checks to close publication. Developer-selected cross-LAN work is optional and physical deployment remains a separate authorized operation.

The operator's 2026-09-20 decision superseded the former separate v0.1.2-first release boundary. Release completion is on [kanban](MODULE_KANBAN.md); historical role/authorization context and evidence remain in the [development log](../logs/DEVLOG.md), not competing resume instructions. The [latency/quality incident](../testing/desktop-latency-quality-investigation-20260915.md) remains unresolved and requires matched evidence, not another full functional matrix. This release task did not perform a physical peer upgrade or change the active Debug session.
