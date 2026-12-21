# Decisions

Recorded 2026-11-06 (Asia/Shanghai) for operator Ryan and the dedicated agent 小龙虾 · RedClawDesktop.

A decision is attributed to Ryan when this agent's brief or an operator comment on the repository says so. This file does not invent quotations. Comment text is paraphrased; the comment URL is the record.

Product intent: [SPEC.md](SPEC.md). Dated status: [PROGRESS.md](PROGRESS.md).

## D1 — Direct-first free P2P; TURN is optional and user-provided

The product prefers a direct P2P path. Public DHT is rendezvous. ICE/STUN is the connection check. TURN is a user-supplied compatibility path, not a RedClaw-hosted default and not a requirement to ship.

Rationale already in the tree: a path with no reachable rendezvous or relay cannot succeed on every NAT, and the no-project-server design refuses a RedClaw-owned signaling server or a default relay dependency. See [solution architecture](docs/architecture/solution-architecture.md) (hard constraints and the 2026-04-02 signaling update) and Direct-first in root [AGENTS.md](AGENTS.md).

Ryan's brief for this agent restates that choice. The operator comment on PR #2 (2026-11-06, login `70565912`) says the cellular ICE failure used no TURN, by product choice, and that free P2P is preferred. That failure does not authorize a product-owned TURN service.

## D2 — Android Controller spike stays sealed pending LAN or another free direct path

Draft PR #2 (https://github.com/70565912/RedClawDesktop/pull/2) stays unmerged. S0.1 (scaffold and debug APK) is recorded as done by the operator comment. S0.2 reached DHT answer exchange and `ice_connecting` on a cellular path, then ICE failed with no media. Resume later on the same LAN or another free direct path. Do not merge until S0.2–S0.5 pass. Do not continue the spike until Ryan asks.

Source: operator comment on PR #2, 2026-11-06 00:56 UTC, login `70565912`, and Ryan's brief. The spike is absent from `main` at `40b80cc`.

This decision seals that native Controller spike. It does not, by itself, cancel or approve the separate Flutter companion plan. That distinction is an open question in [SPEC.md](SPEC.md).

## D3 — HEVC is not the default until capability, forced IDR, and tests land in phases

Superseded on 2026-11-11 by [D10](#d10--hevc-is-preferred-when-both-peers-have-hardware-hevc-h264-stays-the-fallback). Kept for history.

Do not switch the default codec to HEVC now. H.264 stays what the Host sends. Optional HEVC, if Ryan later accepts it, waits on a phased change: separate capability probes, a Controller decoder report before the Host may choose HEVC, forced IDR on every HEVC backend, and tests. A default of `auto` waits on measured LAN and remote results. The sealed Android spike is not the place to start that work.

Source: Ryan's brief, and the recommendation in open PR #3 (https://github.com/70565912/RedClawDesktop/pull/3), which is documentation only and is not merged. On `main`, `src/main.cpp` assigns `EncoderCodec::kH264` in the three Host codec sites named in [PROGRESS.md](PROGRESS.md). Kanban `M02-T01` marked done means the code paths exist; it does not mean HEVC is selected or tested. PR #3's risk table beyond those two checks was not re-run for this record.

PR #3 also leaves bitrate-versus-quality, hardware coverage, and default software x265 undecided. Those stay open.

## D4 — WCT and image_linux_rfevm are out of scope for this agent

Ryan's brief for 小龙虾 · RedClawDesktop places WCT and `image_linux_rfevm` outside this agent's work. A search of `main` at `40b80cc` found neither name. This agent does not investigate, document, or change them. What they refer to outside this repository is unknown here.

## D5 — Root charter, branch and pull request, scriptable acceptance, fresh reviewers

For this operator and this agent:

- [SPEC.md](SPEC.md), [PROGRESS.md](PROGRESS.md), and [DECISIONS.md](DECISIONS.md) are the charter and the dated snapshot. Chat history is not project state.
- [PROJECT_STATE.md](docs/runtime/PROJECT_STATE.md) and [MODULE_KANBAN.md](docs/runtime/MODULE_KANBAN.md) stay the long-form stage log and the module task ledger. Cite them. Do not copy them into the root files. On the items covered in [PROGRESS.md](PROGRESS.md), the root files win until Ryan edits them.
- Updated 2026-11-24 by Ryan: implementation may take place in the current working branch, including `main`. A separate branch and pull request are optional, and no separate per-push or merge approval from Ryan is required. Publication to `main` remains gated by D11 and authorized task scope; destructive Git operations and platform permissions remain unchanged.
- Updated 2026-12-10 by Ryan: [PROGRESS.md](PROGRESS.md) keeps the date and a short summary. The entry body lives in the linked file under [docs/progress](docs/progress/). The index remains the dated status snapshot.
- Acceptance that can be scripted should be scripted. Existing gates are [test-matrix.md](docs/testing/test-matrix.md), the P0 runbook, and `scripts/security/check_debug_credentials.py`. An unrun manual case is not a pass.
- Reviewers are invited when needed. They are not assumed to share a previous development session. A review should be possible from the diff, these three files, and the docs they link.

Source: Ryan's brief for this agent.

## D6 — Root AGENTS.md is the agent onboarding gate

On 2026-11-06 Ryan approved, via 小程, a short gate at the top of root [AGENTS.md](AGENTS.md). Before any code or process change, an agent must read [SPEC.md](SPEC.md), [PROGRESS.md](PROGRESS.md), and [DECISIONS.md](DECISIONS.md) and follow them. The seven discipline points (single resident owner, on-demand reviewers, those three files as the only status source, scriptable acceptance, branch plus pull request, WCT / `image_linux_rfevm` out of scope, free direct P2P before TURN) are stated there. The longer build, security, and protocol rules already in that file stay below the gate.

This approval added the gate to the open pull request; it was not a merge. The historical branch/PR and separate approval requirements were superseded on 2026-11-24 by the updated D5.

## D7 — Capability-5 clipboard requests always end visibly

Made 2026-11-06 for the Controller-to-Host paste fix. The behavior is on main as `c8ec2a2` (PR #5).

- Shortcut paste is input the user just typed in the authorized remote view. It does not need a transfer gate. It still needs the unchanged eligibility revision: same input lease, focus, and ordinary desktop. It is refused while a transfer gate is held. `paste_verified_clipboard` keeps its gate requirement for the older paste-after-transfer modes.
- A side that cannot serve a demand or an invoke replies with `kCancel` and an error code. Silence is not allowed. Examples are a stale token, a busy slot, or no native port.
- A text or image reservation the peer has not answered within 15 s is released. That also ends a blocked native `GetData`. After the peer answers, the old rule stands: only completion, cancel, or session loss ends it. File flows keep explicit-cancel semantics, because enumeration and confirmation can take long.
- Controller feedback (Ryan, 2026-11-16). Connected paste failures use a timed playback hint that leaves keyboard focus in place. A connection loss or session change records the interrupted paste in File/Clipboard and leaves the panel in its current open or closed state. The Connection overlay reports reconnection. Confirmed file paste still opens progress once, and an uncertain move result remains available in File/Clipboard.
- A dead native clipboard port is restarted with a 1 s to 30 s backoff instead of staying off for the session.
- Updated 2026-11-20: a shortcut for an unchanged clipboard sequence reuses its published offer identity. An obsolete native demand is cancelled without replacing an active shortcut installation. Re-advertisement of a cancelled native object waits for the paste reservation and shared transfer slot to become idle, and completed or cancelled installs cannot erase a newer pending install. Capability 5 and the wire messages remain unchanged.
- A Controller-to-Host text/image shortcut itself expresses paste intent. The Host requests the content on that operation, waits for verified payload and the shared transfer slot to be released, then rechecks native clipboard ownership/sequence and the original input/focus authorization before submitting one paste. A native read started before submission cannot confirm that shortcut. Missing local readiness or post-submit read confirmation releases the reservation after a bounded wait and reports the result as unconfirmed. Files keep the native descriptor, confirmation, and stream path; copying alone still does not start an explicit transfer.
- Clipboard diagnostics carry only events, short id prefixes, format bits, sequence numbers, and error codes. They never carry payload contents or paths.
- No wire change. Old peers ignore the new behavior; the existing fields carry the cancels.
- Updated 2026-11-24: capability-5 offers normalize a native copy containing both image and file representations to image content unless the source explicitly selects a file move. File-only copies and cuts retain confirmation, and a selected image snapshot never includes incidental file roots. Every advertised image representation is captured (including DIB alongside DIBV5). Windows `PNG` and `image/png` are aliases for the existing PNG wire format; both may be offered to native consumers without sending PNG twice. Native image query/read diagnostics contain format names and outcomes only; an unsupported direct GDI bitmap query is reported once per object. No wire change.

## D8 — Reader-specific agent rules and on-demand subtask reviews

On 2026-11-06 Ryan decided, via 小程 · 工程专家, that collaboration rules are split by reader. This refines the later reader-specific part of [D5](#d5--root-charter-branch-and-pull-request-scriptable-acceptance-fresh-reviewers) and [D6](#d6--root-agentsmd-is-the-agent-onboarding-gate): who the lead is, and how a review is invited. D6 remains the historical record that Ryan approved an onboarding gate at the top of root [AGENTS.md](AGENTS.md). That gate landed on `main` through PR #4 as `eca4b31`.

Checked on `main` at `3eec53b4` (tag `v0.1.12`): the repository root has [AGENTS.md](AGENTS.md). `AGENTS.codex.md` and `AGENTS.grok.md` are not in that tree. This branch does not add them. What follows is how Ryan wants each reader instructed.

Where each reader is instructed:

- `AGENTS.codex.md` is for Codex and Cursor.
- `AGENTS.grok.md` is for Grok Bot.
- [AGENTS.md](AGENTS.md) keeps only pointers and the shared engineering constraints.

Codex and Cursor:

- A Codex or Cursor session has only its own current session. It must not seek, wait for, or hand work to 小龙虾, and it must not apply Grok Bot teammate or handoff rules.
- When Ryan names Codex or Cursor as lead, that session's reader is the current lead.

Grok Bot:

- The default resident lead remains 小龙虾 · RedClawDesktop.
- When the reader is Grok Bot, development and scriptable acceptance stay with 小龙虾 unless Ryan named someone else.

Every reader:

- Only one lead at a time.
- Updated 2026-11-17 at Ryan's request: milestone, pull-request and post-acceptance reviews go to an independent read-only subtask. The reviewer only finds issues and must not change code. The lead supplies the diff, the three root fact files and acceptance criteria, verifies the findings, and retains ownership of development and scriptable acceptance.
- Updated 2026-11-26 by Ryan: those reviews are not required to use Codex CLI or to reach OpenAI/ChatGPT. This confirms the 2026-11-17 change. The earlier working convention that independent reviews must go to Codex CLI remains withdrawn.
- Updated 2026-12-10 by Ryan: `AGENTS.codex.md` and `AGENTS.grok.md` are removed. Every reader follows root [AGENTS.md](AGENTS.md). The current lead is the session assigned to the task. On-demand read-only review subtasks are unchanged.

## D9 — Show connection status and write runtime logs to files

On 2026-11-10 Ryan asked to remove the runtime log display. Connection pages and the workspace show connection progress, actionable errors, and controls. The existing file logger records diagnostics and applies its usual redaction and rotation. Explicit Debug log requests remain available to diagnostic tools.

## D10 — HEVC is preferred when both peers have hardware HEVC; H.264 stays the fallback

Ryan decided on 2026-11-11 that the PR #3 work is to be implemented and that the product should move to HEVC to save bitrate. His words: "#3需要实现，改用HEVC节约码率". The goal is lower bitrate at comparable picture quality, not higher quality at the same bitrate. This supersedes D3 and answers SPEC open question 2.

What that means in the implementation:

- Default `stream_video_codec=auto`. The Host picks HEVC only when its NVENC or QSV HEVC hardware encoder passes an open probe with forced IDR configured and the Controller reports a hardware (D3D11VA) HEVC decoder. Otherwise it sends H.264. Every decision is logged as `Runtime video codec negotiated ... codec=... reason=...`.
- The Controller reports decode capabilities in optional `StreamControlMessageV1` fields 92–94. A peer that omits them is an older build and gets H.264, so mixed versions keep connecting in both directions. An older Host ignores the fields and keeps sending H.264.
- Automatic mode never uses software x265. Software x265 runs only with an explicit `hevc` preference, as a diagnostic. If an HEVC hardware encoder fails to open, the Host records that for the process and uses H.264.
- If a reconnecting Controller cannot decode HEVC, the Host rebuilds its encoder as H.264. The reverse also holds (added 2026-11-12): when a peer report that makes HEVC eligible arrives after the encoder started as H.264 (after the wait for the report, or on a reconnect that kept the pipeline), the Host rebuilds the encoder as HEVC. It does this at most once per negotiation change and not within 2 s of the last encoder start. An eligible codec change wakes the worker and moves a settled source to `kStaticPending` for a retained-capture IDR; the source can settle again after acknowledgement. The rebuilt encoder starts on an IDR. The log line is `Runtime video codec renegotiation ... from=h264 to=hevc reason=...`.
- Requested HEVC keyframes must be Annex B IDR pictures (NAL type 19 or 20). NVENC, QSV and diagnostic x265 must accept forced IDR before open. FFmpeg 7.1 AMF HEVC does not honor this refresh path and is excluded; H.264 AMF is unchanged. If a configured HEVC encoder emits a non-IDR for a forced submission, discard the output and latch H.264 fallback. A CRA or generic keyframe flag cannot reset references or acknowledge recovery.
- For QSV HEVC, use NV12 for the Host probe and initial encoder open. Request a WGC frame pool on Intel after QSV HEVC opens. Resolve the monitor on its original display adapter and convert the BGRA texture to NV12 with the D3D11 video processor. Keep the guarded capture/encoder fallback when the GPU route is unavailable.
- HEVC bitrate targets and floors scale to 80% of the H.264 budget for the same pixels and FPS, subject to the 400 kbps interactive floor. Small viewports such as 400×300 at 30 FPS can therefore use 400 kbps for both codecs. The scale applies after the H.264 budget is capped at 20,000 kbps, giving HEVC a 16,000 kbps target and floor ceiling. The encoder rate-control maximum is set separately. On 2026-12-01 Ryan raised the target from 70% after reporting softer desktop detail. Comparable quality at 80% awaits visual evaluation. [HEVC bitrate measurement](docs/testing/hevc-bitrate-measurement.md) is the procedure that confirms or adjusts it on Ryan's machines.
- A Controller whose decoder keeps falling behind on HEVC while the network is clean withdraws HEVC, with at most one later hardware trial under the policy amendment below. The Host then renegotiates to H.264 and logs `reason=controller_hevc_decode_overload`. The current codec report and ordered message ID are applied together at reliable-channel send time, so queued audio updates cannot reverse a withdrawal. This note was added on 2026-11-11 after Ryan's laptop retest. The thresholds (5 ring overruns in 30 s, no loss in the last 5 s) are planning values and have not been measured. "Loss" means frames lost on the network. Frames the Controller itself discards while waiting for the IDR after a ring gap or busy drop do not count (2026-11-12).
- HEVC advertisement requires an explicit, enumerated presenter-adapter LUID, a successful hardware probe on that adapter, and a decoder pinned to it. The D3D11 GUI supplies a LUID only when DXGI identifies the monitor owner and it matches the actual presenter device. Fallback devices can paint without authorizing HEVC. A CLI Controller with an explicit LUID pins its own decoder and transfers frames to CPU memory for output. Qt/OpenGL, LUID 0, unknown adapters, and pin failures advertise H.264 only. An adapter without hardware HEVC reports `hevc_decode_reason=display_adapter_no_hevc`. The presenter rechecks its window's adapter at session start and recreates its device if needed. A move to another adapter during a session requires a session restart to probe again (2026-11-12).
- Decode stays on the display adapter for the whole session (2026-11-12). If the shared-texture hand-over to the presenter fails, the decoder keeps the display adapter's device and copies frames to the CPU, or decodes in software. It never opens a QSV, CUDA, DXVA2 or default D3D11VA device, which could sit on another GPU. If the decode device cannot be created on the display adapter at session start, the Controller advertises H.264 only.
- Shared decode textures (2026-11-12): a published slot is not overwritten until the presenter has released that frame. With all three slots held, the new frame is dropped for display only. Playback pauses decoding and presentation together under the amendment below.
- Policy amendment (Ryan's local implementation brief, 2026-11-12). D3D11 display-off, hidden, minimized and fully occluded playback pauses both decoding and presentation. Visibility events and a 250 ms timer check DWM cloaking and subtract bounding rectangles in Z order, independently of frame delivery. A layered window counts as opaque only when Win32 reports alpha 255 and no color key. The poll can overcount shaped windows with holes and undercount non-opaque, per-pixel-alpha or color-keyed layered covers. It also does not detect a non-layered `WS_EX_TRANSPARENT` window that still paints an opaque rectangle as a full cover. These limits are accepted. DXGI occlusion remains a separate signal and clears on a successful visible DXGI test. Playback resumes once coverage, display power, window visibility and any DXGI occlusion allow it. Raster Qt/OpenGL explicitly handle hide/minimize.
- The GUI acknowledges/discards through one captured ring latest sequence while paused, without payload copies, dependency scans or decode. Local shared layout v5 carries a synchronized typed session/revision/state/reason/boundary snapshot. Pause discards and stale outputs have separate counters. Runtime writing and real network accounting continue. Pause and resume resynchronization clear overrun episodes/history without undoing a latched fallback or erasing real loss history; stalled draining cannot trigger overload while ineligible.
- Resume discards unpresented work, establishes a sequence boundary and invalidates decoder references. D3D11 redraws the last successfully presented picture, retaining one decoded surface lease or the last successful CPU upload; redraw does not acknowledge recovery. This also covers an old Host that stays static until the next capture change. The worker resets the decoder once when accepting a current codec/geometry IDR. The 500 ms coalescer prioritizes the initial `presentation_resumed_<trigger>` request. If the notification is missing, runtime recovery starts after one minimum retry interval and retries with bounded 500–2000 ms delays until displayable acknowledgement. A Host keyframe request moves a settled desktop from `kStatic` to `kStaticPending` and encodes a reference IDR from the retained capture. Pausing cancels queued GUI work and suspends runtime retries. Successful IDR submission permits dependencies before first output. Session/revision fences bind requests, submissions and ACKs to the sampled playback identity across rapid toggles/reconnects. Viewport and capture-region requests preserve pending IDR and displayable ACK retries; a duplicate request might not produce a replacement IDR. Audio and input authorization are independent.
- Optional feedback-validity fields 96–100 (version 1, paused, revision, local session, sample-valid) exclude paused, recovering and transition-spanning intervals from an updated Host's decode-capacity controller. Complete access units remain in reassembled counts even when discarded locally during pause or IDR wait. Such discards neither inflate wire loss nor become decoded frames. Missing fields retain legacy behavior. An older Host may temporarily reduce FPS, potentially to 1, and gradually recover after wake; mixed-version on-device acceptance must record that behavior.
- HEVC retry is a trial, using monotonic time: 120 s continuously visible with fresh feedback and real output progress, no overruns, decode failures or recovery breaks; at least 5 min after fallback. A pause/transition or stale progress resets eligibility. One automatic attempt per runtime also guarantees at least 5 min between attempts. Restore the original eligible display-adapter hardware report only while the current backend is healthy and forced-H.264 is off; a software fallback prevents automatic recovery. Explicitly rearm the monitor. Observe 30 s starting with actual HEVC recovery output; publication alone or an older Host staying H.264 is not success. A second overload withdraws HEVC for the remainder of the runtime. Defaults remain unmeasured.
- Item 4.4 is deferred: only the typed local snapshot and runtime integration point exist. No Host pause, throttle, expiry or sender-pacing command ships here, so an old Controller cannot leave a new Host paused.
- Rollback and diagnosis: `--stream-video-codec h264`, profile key `stream_video_codec=h264`, or the GUI "Video codec" selector forces H.264 on the side that sets it. A Controller set to `h264` stops advertising HEVC.

Source: Ryan's 2026-11-11 instruction relayed in this agent's task brief. The assessment it accepts is PR #3 (https://github.com/70565912/RedClawDesktop/pull/3).

Updated 2026-11-25 by Ryan: PR #3 stays unmerged. The assessment described the 2026-11-06 baseline, and the HEVC path it led to is already on `main` through this decision and PR #10. The pull request is closed and `cursor/hevc-migration-assessment-6a79` is deleted. The assessment file is not added to the tree. The 70% bitrate measurement and HEVC licensing question remain open.

## D11 — Merges are gated on local build/tests; GitHub build-and-test is advisory

Made 2026-11-12. Ryan decided that GitHub ruleset 27011669 requires only `docs-guard`. The `build-and-test` workflow may still run, but it is not a required check.

Updated 2026-11-16 with Ryan's approval. The validation scope follows the change.

Updated 2026-11-20 at Ryan's request. Ordinary Debug/Release builds, candidate updates and pull requests run directly relevant automated tests. Full CTest is reserved for explicit requests or separately agreed release acceptance. Record the selected suites and their results; broad shared changes widen the relevant scope as needed.

Publication to `main` (a direct push or a merge) needs all of the following at the final head:

- A reproducible local Windows build and passing relevant automated tests on one representative machine for ordinary changes, including Controller-only UI fixes.
- A clean independent read-only review subtask on the final head, after the lead sanity-checks any findings. Real blockers or majors block the merge; dismissed false positives are recorded with a reason. Minors do not block. Updated 2026-11-26 by Ryan: this subtask is not required to be Codex CLI.
- Passing dual-machine acceptance when behavior depends on both endpoints. For codec, hardware, driver, installation, or rolling-upgrade changes, verify the relevant devices and configurations. Include mixed-version tests when peer or upgrade compatibility is affected.
- `docs-guard` green on GitHub.

Build and test evidence carries forward across a verified documentation-only delta. The read-only re-review and `docs-guard` cover the final head.

`build-and-test` is advisory. A failure already visible there should be noted, but the merge does not wait for that job to finish.

Source: Ryan, 2026-11-12 and 2026-11-16.

## D12 — Keep the Host input recovery prompt modeless

The ordinary-desktop recovery prompt runs on the Host thread that handles remote input. Use a fixed window with a client-area close button. System menus and caption interactions can hold that thread in a modal loop while the remote input needed to dismiss it waits. Keep the existing recovery trigger and foreground behavior so the user can switch away from an unresponsive window.

The **关闭原窗口** action requires a click in the active prompt and addresses the original foreground window. The Host rechecks its identity and posts one normal Windows close request without waiting on the application. Process termination requires a separate product decision because it can close other windows or discard work.

## D13 — Debug Host ICE ports are machine-specific

The desktop uses ICE UDP port 43000. The laptop does not use that port. Store an
optional port override in the ignored local configuration or pass it explicitly;
the shared launcher retains the supervisor default when no override is present.
This does not create a router mapping or require TURN.

## D14 — Separate planned display waits from input pauses

An accepted display switch may wait up to five seconds for the new capture and presentation. While waiting, Host keeps the active grant and filters input to empty state syncs and Stop. Only first-frame timeouts on the requested capture generation receive this treatment. A real failure, display removal, deadline expiry, or invalid input lease still pauses control. Controller refreshes the control button when the relevant frame and geometry confirmation complete. The wire protocol and three-second input lease are unchanged. Both sides record the first pause with its local trigger and recent input timing to investigate any separate idle exit.

The December 8 follow-up separates the Controller's Start request from the Host's input lease. The Host advertises a versioned recovery token in the existing optional request ID for an authorized lease-expiry or queue-overflow pause. The Controller offers it only within the same authenticated Host epoch, and waits for a matching Active receipt before reinstating capture. A later pause, Stop or revocation retires the token. Local congestion keeps unsent ordinary input blocked until an ordered Start can be sent. A legacy peer continues to use manual Start.

## D15 — Desktop video is a session default, not a startup action

Opening the GUI does not start either role. Once a session is explicitly started, desktop video is enabled without any QA flag; authentication, capture availability, input consent and codec negotiation are unchanged. `--no-desktop-video` is a local opt-out, not a wire capability. On a headless Controller, normal decoding does not request a diagnostic desktop image on disk.

`--stream-smoke` keeps its timed frame checks and QA prerequisites; `--stream-require-capture` includes those checks and requires a real Host capture. On the same command line, disabling video conflicts with enabling it or requesting either check, in either order. CLI flags can enable a disabled profile or disable a smoke-only profile. Enabling video retains the strongest requested check, and disabling video cannot cancel a required capture gate. Legacy `stream_smoke=false` without a capture requirement retains its old no-video meaning; use `desktop_video=false` in new diagnostic profiles.

Host maintenance keeps the v1 container. Without `video_arguments_version`, replay resolves the old worker arguments and referenced profile with the old **off** default. Version 2 stores the effective local video flag explicitly. The legacy argument view uses smoke for normal video, keeps strict capture, and omits video for a plain disabled Host. For a disabled Host with a referenced profile it retains the explicit disable flag: an old binary which cannot enforce that override must refuse rather than capture. Unknown video argument versions are rejected.

GUI launchers must use an explicit disable that an unsupported binary rejects before opening the GUI. In particular, the supervisor refuses an explicitly selected Host with manual Wait and `-NoDesktopVideo`; the legacy-readable signaling-only profile remains appropriate for the CLI DHT validators. A supervised smoke receipt means a successful native present or a completed canvas draw, not a repaint request. Only the worker's dedicated local control channel may activate or retire its file-preview generation; diagnostic loss must not change that authority.

Ryan authorized a local Debug-only Controller test profile on 2026-11-26. The application exclusively creates a fresh owner-only directory and selects file-backed GUI settings before binding consumers. The profile admits an explicit private control start, regular DPAPI credentials and the ordinary video selection. Its one-machine acceptance follows independent full-diff review. Host maintenance and the mixed-version launcher issue are outside this change.

For this profile, set and verify `WS_EX_NOACTIVATE` on the native Tool before its nonactivating Qt show. While hidden, lower it behind the foreground window and its root owner if necessary. Verify their order before and after show and preserve it on later placement requests. Suppress playback hints in the private shell. A covered private presenter skips the top-level Z-order scan so D3D11 can attempt a real present while the user works. D10's other pause conditions still apply. Ordinary presenters retain the full scan and ordinary playback hints remain enabled.

Before Qt startup, discard inherited logging rule settings and exclude the ordinary user configuration directory using Qt test mode; refuse an existing `QtProject/qtlogging.ini` in the remaining search paths. The private Controller always forwards `--no-system-clipboard`; specify it on the separate test CLI Host too. Both advertise and negotiate clipboard version zero without a native demand port. Forward admitted private time limits directly, not through editable widgets. Ordinary clipboard and Qt logging behavior remain unchanged.

## D16 — Bound media queue estimates with matched packet feedback

The matched-feedback, congestion, continuity, static quality and input protections remain in force. The [R33 decision](#r33-acceptance) supersedes the historical frame-rate mechanism and method-specific acceptance rules below. Keep the original numbers with their original results.

The Host uses a common media budget for packet-feedback peers with valid playback reports. It divides a congestion drain or a fresh confirmed probe rate by the smoothed wire cost of completed frames. Persistent congestion can reapply a lower budget target when new matched queue or RTT evidence supports it. A repeated feedback observation cannot reapply the same cut. The pacer tests available headroom with one generation of real media and at most 64 KiB of tagged packets. The applied cadence and queue state bound both the request and the trial granted by its acknowledgement. A draining queue allows a quarter-step rounded up with a minimum of two FPS. A clear queue allows a half-step rounded up with a minimum of two FPS, or a ceiling of 14 FPS when recovering from 1–3 FPS. Only an intact, timely, matching packet train supplies an increased budget. The receiver verifies each cadence jump with five seconds of actual send, decode and presentation at the applied revision. A jump to 24 FPS or higher must deliver at least 24 FPS. After a partial recovery the Host can retest the intermediate measured delivery rate. The earlier one-FPS path remains for peers lacking usable frame-cost or presentation feedback. Media policy does not own the capture cadence or input lease.

During recovery, a clear RTT trend and three distinct matched packet observations can authorize one early cadence probe per elevated media queue episode. The queue must fall by at least 12 ms across two decreases over at least 250 ms. Require live playback, no loss or local backpressure, and at most one media fragment already in flight before probing. The early train limits both tagged bytes and concurrent in-flight bytes to 32 KiB. Queue growth, loss, invalid feedback, source or rate changes, or renewed RTT pressure cancel provisional headroom. An intact matched train still needs the existing receiver playback confirmation before the cadence is accepted.

At 1 FPS the early train may measure up to the first 14 FPS probe ceiling. Its result stays provisional while the old queue drains and is released only with matching clear-path feedback. During recovery from a measured 1 FPS congestion episode, the clear-path probe after 12 FPS may test enough capacity to reach the 24 FPS gate. A fresh clear-path probe generation can open one reversible trial above the older congestion ceiling. When an unconfirmed lower trial is replaced, keep its prior confirmed rollback point and start a fresh delivery window for the new applied revision.

A settled desktop does not climb back to 30 FPS. Silence is the bandwidth policy for an unchanged screen. If the held picture was encoded below the nominal interactive-desktop bitrate, and RTT is clear with playback running and the native send queue empty, the Host sends one IDR and then stops. An extra one-second encode budget requires verification of the backend and input path. The current Host uses ordinary IDRs. Recovery uses the ordinary recovery deadline and takes priority over optional quality, including at the next fragment boundary after recovery admission. The encoded packet's original input determines which refresh ticket it can complete. The Host records a still-quality acknowledgement only for a matching presented keyframe in the current playback, capture, and geometry identity. The submission cadence remains reduced. Motion recovery still requires delivered playback.

A full encoder submission ledger triggers a restart using the current negotiated codec. Codec negotiation handles backend open and forced-IDR failures through the existing fallback policy.

Budget trials evaluate confirmation over the most recent 5-second sliding steady-state window rather than a whole-trial cumulative average, and require 24.0 FPS delivered playback for 24+ FPS trials. When a budget trial tracks sender delivery cleanly on a healthy path without reaching the full candidate rate, it lands at measured delivered throughput with zero penalty cooldown instead of rolling back to 1 FPS. A fast jump that immediately encounters network congestion lowers the remembered recovery ceiling to 75% until a mature stable window clears it. When the active encoder supports live rate-control updates, mild and moderate congestion reduces encoder target bitrate first toward the measured budget while keeping an 8 FPS floor; severe limits below the 400 kbps interactive floor, decoder lag, or backends without hot rate-control fall back to cadence cuts down to 1 FPS without encoder reopen churn.

Use the Host monotonic interval from transport handoff to feedback arrival as a conservative limit on the corresponding forward delay. Apply the limit across distinct matched feedback batches with the same smoothing as transit. Keep the clock model and the independent RTT, loss, resource and send-pressure signals. A reversible one-FPS trial may use the existing pacing budget when the measured contradiction exceeds the queue allowance and playback and transport are healthy. Confirm it with delivered playback before another increase. Retain congestion backoff when the observations are ambiguous.

The native send queue continues to throttle admission while ACKs and RTT observations are stale. A continuous blocked queue alone may initiate one cadence cut. A rebuilt peer session starts with a fresh rate revision and the normal 30 FPS submission target. Encoder geometry, codec and their bitrate budget stay with the retained encoder.

The December 8 candidate backs off consecutive failed recovery trials at 1–3 FPS by 5, 10, 20 and at most 30 seconds. Confirmed delivery and peer-session reset clear the failure streak. Playback or source transitions can cancel a trial without using a retry step. The policy counts healthy observations during cooldown and requires an empty native send queue and fresh eligible playback feedback before retrying.

Receiver capacity uses reassembled and decoded frame counts over two deficit windows. A caught-up displayable frame can clear pressure. With playback-aware peers, the usual window closes on the third or later decode update. The candidate can lower the target one step after a 30-second window of continuing reassembly with sparse decode feedback on a stable path. Physical verification of the new policy is tracked in [PROGRESS.md](PROGRESS.md).

The Host frame-rate trial uses the latest five distinct valid Ping ACKs in a six-second window. The estimate expires after three seconds without a fresh ACK. The trend is the median of pairwise slopes using the actual ACK times. Two observations below 40 ms of excess RTT clear the recovery gate. Two observations at or above 60 ms, two at or above 40 ms with a slope of at least 15 ms/s, or one at or above 200 ms confirm pressure. An isolated mild increase pauses confirmation while the original deadline advances. A budget trial can retain same-source, same-rate delivery samples during that observation when new matched feedback and healthy transport are present. At expiry the log identifies insufficient sender output when the matched receiver kept up on a healthy path. The existing media pacing and input lease policies continue to use their own signals. Reconnect clears the RTT history with the other congestion state.

The 21 to 22 FPS field trial showed that a Controller can keep up with actual Host sends while the streams remain below the nominal encoder target. A one-FPS trial now needs at least five seconds of rate- and source-matched delivery evidence and at least 0.5 FPS of delivered gain over the measured stable baseline. Delivered frames must track at least 95 percent of full-frame sends with a one-frame sampling allowance. Fresh matched feedback and existing queue, loss, playback and RTT gates remain required. Above the 1–3 FPS band, an inconclusive trial can consume one 5-second cooldown while RTT is clear. Later failures use the existing 30-second cooldown until a trial confirms. The deadline, low-FPS retry schedule and wire format remain unchanged.

The December 8 capture budget limits ordinary full-frame acquisition to 30 FPS in the Host worker before dispatch to the capture backend. It uses the capture worker's monotonic cadence and waits on the existing work signal. Initial capture, accepted geometry changes and recovery can open the next slot immediately. Authenticated repeated peer refreshes are coalesced at 500 ms. Measure capture costs and presentation with fixed-scene A/B before coupling the capture budget to the applied encoder rate.

## D17 — Independent SDK with a C ABI

2026-12-21 — Use the published RedClawP2P 0.3.1 C ABI 1 for native video.
Desktop pins the development archive and SHA-256. Both Windows comparison
builds use that archive, with only the dependency lock refreshed in the
temporary R32 checkout. SDK implementation changes belong in RedClawP2P.
[Integration record](docs/progress/2026-12-21--p2p-sdk-031.md).

Ryan selected an independently maintained C++20 networking SDK with a pure C
interface. Its first deliverable extracts the authenticated one-to-one DHT/ICE
data path. Two C consumers must exchange binary data across different networks
using the installed package. Desktop migration follows that evidence and retains
the existing password, mixed-version, presentation, and capability contracts.
Multi-client discovery remains a subsequent SDK milestone.

The desktop adapter consumes the installed `RedClawP2P::p2p` target and its C
peer and discovery headers. Each WebRTC channel keeps its wire label, delivery
policy and generation-bound senders. The Host and Controller use the same
adapter. Upgrades deploy the executable with its matching SDK runtime directory
and restart the relevant processes. Isolated acceptance instances can run
alongside the live pair when signaling topics, local ports and control pipes differ.

Updated 2026-12-10 by Ryan: local development tracks the SDK source at
`F:\RedClawP2P`. Desktop finds the package installed from that tree into
`F:\RedClawP2P\out\install`. A frozen copy under `RedClawDesktop\local` is not
the current dependency. The path layout is recorded in
[AGENTS.md](AGENTS.md) and [local machine configuration](docs/setup/local-machine-config.md).

## D18 — Validate the cadence design before changing runtime policy

2026-12-18 — Desktop video now requests native SRTP on both capable roles by default. Keep reliable Host control priority on. The installed SDK must expose `RCP2P_VIDEO_TRACK_V1` to offer the native track. If either endpoint lacks video support, retain authenticated DataChannel media. A forced request with a legacy local SDK keeps its explicit diagnostic. This change does not set machine or user environment variables. [Default launch verification](docs/testing/github-actions-validation.md#native-desktop-defaults) is separate from the previous explicit-mode replay.

2026-12-21 — [R35](docs/progress/2026-12-14--frame-rate-model.md#r35-cloud) counts each visible recovery once when several dropped packets affect one interval. Count complete application key pairs and measure visible counter progress separately. Scope controlled packet loss to the native video receive path and use a separate lease hold in the same session. No change to retry policy or release gates.

<a id="r34-receipts"></a>

[R34 · 13:51:45 incident](docs/progress/2026-12-14--frame-rate-model.md#rtp-r34) — A decoder rejection cannot prove that the network lost a packet. Serialize native RTP reordering, feedback submission and timer expiry. A repeated observation of one gap cannot cast another congestion vote. A recent exact ACK may remove redundant pacing delays within the existing flight window. Pressure, stale feedback, unresolved probes and unavailable control retain the conservative path. Preserve negotiated wire formats and input authorization. Treat the local paired fault exercise as a focused regression. D11 and the R33 release coverage still apply.

2026-12-21 — The [R34 cloud fixture](docs/progress/2026-12-14--frame-rate-model.md#r34-cloud) times presentation on the Controller monotonic clock. Count input delivery from the Host application's ordered key events. Check lease expiry separately in that same session. Keep controlled receive-side omissions distinct from physical network loss and retain the R33 matrix.

<a id="r33-acceptance"></a>

2026-12-18 — [R33](docs/progress/2026-12-14--frame-rate-model.md#natural-r33) removes the frame-rate actuator and encoded successor queue from the Host. Retain the 30 FPS supply ceiling and event-driven raw capture, live bitrate adjustment, byte pacing, confirmed service accounting, control priority and dependency recovery. Both arms use the same SDK, native SRTP and reliable DataChannel. Freeze R32 at f5ab9f6 and identify each executable separately. No wire or capability changes.

2026-12-18 — [R33 automatic acceptance](scripts/service/rtp-study/check_communication.py) uses `r33-communication-recovery-v2` for the paired native SRTP suite. Keep the original network loads. Test exclusive encoding, a fixed supply ceiling, the H.264 path through actual GUI presentation, reliable replies and session continuity. Reject missing cases or traces, a session change, queued encoding, failed visible delivery or incomplete recovery. The separate scene still requires single-fragment discard and recovery, a successful resume and applied input after lease expiry.

Allow transient media loss. For each contiguous range of submitted sequence numbers missing after RTP parsing, require a newer frame encoded after the final submission and shown by the Controller, followed by another later frame. Apply the same proof to removal of the cap using the remaining moving desktop. Check frame identity and presentation order. Exclude the later static refresh from proof of motion recovery. The 40-second lead-in and 60-second follow-up define control observation coverage only. Record missing packets, interruptions and control RTT as diagnostics, without using a zero-loss requirement, deadline to a target rate, forced start, trial, rollback or reference ratio.

The original GitHub run retains its historical status. [The offline decision](docs/progress/2026-12-14--frame-rate-model.md#natural-r33) uses both Windows archives and the original job identity. This scope leaves the release rules unchanged.

## Not decided in this file

- Whether the Flutter companion plan is paused along with the native spike ([SPEC.md](SPEC.md) open question 1).
- Whether the revised 80% HEVC budget stays, after the measurement in D10.
- Licensing for shipping HEVC encode/decode in the Windows package (PR #3 risk R11). Hardware encoders and the OS decoder are used; software x265 is diagnostic only.
- Whether machine code `RC7TST01` is still a debug Host to use if the spike resumes.
- Starting the README next-phase backlog (cross-site coverage, unattended install, code signing, GUI / Agent scheduling).
