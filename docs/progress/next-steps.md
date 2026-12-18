[返回进度索引](../../PROGRESS.md)

## Next steps


Items 1–5 remain open. Item 6 is the publish step after this preparation is on `main`.

1. Leave PR #2 draft and sealed. Do not merge, rebase, or continue Android connect, decode, or input work until Ryan asks for a same-LAN or other free-P2P resume.
2. HEVC (D10): the preferred-codec change landed through PR #10. The remaining check is [HEVC bitrate measurement](../testing/hevc-bitrate-measurement.md), including the on-device cases still listed there. PR #3 was closed without merge on 2026-11-25.
3. Keep the Windows product on direct-first P2P. TURN stays optional and user-provided. Do not add a product-owned relay to paper over the cellular ICE failure.
4. The next phase named in [README.md](../../README.md) — wider cross-site and TURN coverage, unattended install and upgrade, code signing, and lower GUI / Agent scheduling cost — stays backlog. It is not the next edit unless Ryan assigns it.
5. Ryan confirms the open questions in [SPEC.md](../../SPEC.md): Flutter companion versus the sealed spike, and whether `RC7TST01` is still relevant.
6. Use the [GitHub Releases page](https://github.com/70565912/RedClawDesktop/releases) for published Windows ZIPs and their checksums.
