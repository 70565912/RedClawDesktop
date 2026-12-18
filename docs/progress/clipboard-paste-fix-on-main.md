[返回进度索引](../../PROGRESS.md)

## Clipboard paste fix, on main


Squash-merged as `c8ec2a2` (PR #5), from `ce0990fd`. Decision: [D7](../../DECISIONS.md#d7--capability-5-clipboard-requests-always-end-visibly). [Release notes](../releases/v0.1.12.md).

- Root cause. With capability 5, the Host injects the fixed Ctrl+V right after it installs the offer, before any bulk transfer exists. Injection went through `RemoteInputSession::paste_verified_clipboard`, which only works while a transfer gate is held. So every Host shortcut paste failed with `clipboard_input_revoked`. The Controller only showed the error in the hidden file panel. That is why no four-key paste inject reached the Host.
- Contributing liveness defects, all silent before:
  - A stopped native port (listener failure, queue overflow, exception) stayed dead for the whole session.
  - Clipboard capture and `OleSetClipboard` were not retried while another program held the clipboard open, so the Host kept a stale `RedClaw.ClipboardOffer.v5`.
  - A Host demand with a stale token, or one that hit a busy slot, was dropped without a reply.
  - Unanswered reservations and shortcut waits had no bound.
- Fix:
  - `paste_shortcut_clipboard` injects the shortcut paste. It is bound to the eligibility revision and refused while a transfer gate is held.
  - Every request the session cannot serve gets a `kCancel` with an error code.
  - A text or image reservation with no peer reply is released after 15 s, which ends a blocked `GetData`.
  - A shortcut capture that does not answer fails after 5 s.
  - Failed offer sends are retried.
  - A dead native port restarts with a 1 s to 30 s backoff.
  - The native port retries capture, install, and listener registration.
  - The Controller UI shows every refusal.
  - Runtime lines starting `Runtime clipboard role=` and the GUI line `Clipboard shortcut intercepted` log state changes, never payloads.
- Automated: `redclaw_clipboard_demand_liveness_tests` (11 cases) and `RemoteInputSessionTests.ShortcutClipboardPasteNeedsNoTransferGateButStaysRevisionBound`. Both run in the unit CI. On Linux with a capability shim, all 11 liveness cases passed on the fix, and 10 failed against the previous session code. PR #5 CI jobs `build-and-test`, `hint`, and `docs-guard` passed (Actions runs [42169935054](https://github.com/70565912/RedClawDesktop/actions/runs/42169935054), [42169935102](https://github.com/70565912/RedClawDesktop/actions/runs/42169935102), and [42169935053](https://github.com/70565912/RedClawDesktop/actions/runs/42169935053)). Ryan confirmed bidirectional Controller-to-Host clipboard paste on live two-machine Debug builds of `ce0990fd`, now on main as `c8ec2a2`. The Windows Release portable package and its publish-step smoke are produced later and are not part of this preparation.
- Run locally: `cmake --build --preset debug-local --target redclaw_clipboard_demand_liveness_tests redclaw_remote_input_session_tests`, then `ctest --test-dir build/vs2022-x64 -C Debug --output-on-failure -R "clipboard_demand_liveness|remote_input_session"`.
- Procedure written with the fix:
  1. Copy text on the Controller. The Host log shows `event=offer_received`, and then `event=port offer_installed`.
  2. Focus a Host text field, take input control, and press Ctrl+V, right Ctrl+V, and Shift+Insert. The text appears on the Host. The Host log shows `event=paste_inject ... result=ok`.
  3. Use Host right-click paste. The text appears, or the app returns within 15 s.
  4. Any failure is shown in the Controller file/clipboard panel with a reason.
- Rollback: revert `c8ec2a2`, or redeploy the previous Debug binaries on both machines. The wire messages are unchanged, so mixed old and new builds still connect. Shortcut paste needs the new Host build. With an old Host it still fails as before, but a new Controller times out and shows the failure.

