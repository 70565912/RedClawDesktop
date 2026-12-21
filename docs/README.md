# RedClawDesktop 开发文档

首次了解、构建或接手项目时，先阅读根目录 [README.md](../README.md)。它是唯一强制入口；本页提供按需展开的开发文档导航。

## 构建与贡献

- [贡献指南](../CONTRIBUTING.md)
- [编码约定](setup/coding-conventions.md)
- [本机配置](setup/local-machine-config.md)
- [CMake Tools 故障排查](setup/cmake-tools-api-failure-troubleshooting.md)
- [vcpkg 与 FFmpeg 本地化故障排查](setup/vcpkg-ffmpeg-locale-troubleshooting.md)
- [PowerShell 脚本签名与 lint](setup/powershell-script-signing-and-linting.md)
- [v0.1.17 Release notes](releases/v0.1.17.md)
- [v0.1.16 Release notes](releases/v0.1.16.md)
- [v0.1.15 Release notes](releases/v0.1.15.md)
- [v0.1.14 Release notes](releases/v0.1.14.md)
- [v0.1.13 Release notes](releases/v0.1.13.md)
- [v0.1.12 Release notes](releases/v0.1.12.md)
- [v0.1.11 Release notes](releases/v0.1.11.md)
- [v0.1.10 Release notes](releases/v0.1.10.md)
- [v0.1.9 Release notes](releases/v0.1.9.md)
- [v0.1.8 Release notes](releases/v0.1.8.md)
- [v0.1.7 Release notes](releases/v0.1.7.md)
- [v0.1.6 Release notes](releases/v0.1.6.md)
- [v0.1.5 Release notes](releases/v0.1.5.md)
- [v0.1.4 Release notes](releases/v0.1.4.md)
- [v0.1.3 Release notes](releases/v0.1.3.md)
- [v0.1.2 历史候选说明（已并入 v0.1.3）](releases/v0.1.2.md)
- [v0.1.1 Release notes](releases/v0.1.1.md)
- [v0.1.0 Release notes](releases/v0.1.0.md)

发布 Windows x64 便携包使用 PowerShell 7：

```powershell
.\scripts\release\publish-github-release.ps1 -Version 0.1.17 -PackageOnly
```

脚本对最终 ZIP 自动执行哈希、提取文件与命令启动检查，结果保存在 `build/reports/`。去掉 `-PackageOnly` 后，脚本会先校验干净的公开 `main`，包检查成功后才创建注释标签并上传同一个已验证 ZIP 为 GitHub Pre-release。构建/CTest 自动集合遵循 [无人值守验收矩阵](testing/test-matrix.md)；需要人工的评估不作为发布条件。

## 架构

- [解决方案架构](architecture/solution-architecture.md)
- [DHT rendezvous 与本地 helper](architecture/serverless-dht-rendezvous-and-local-helper-design.md)
- [可靠连接协商](architecture/reliable-fast-connection-negotiation-v2.md)
- [独立 P2P SDK 拆分、公共 C API 与桌面迁移方案](architecture/standalone-p2p-sdk-plan.md)
- [压缩 Protobuf 线格式](architecture/compressed-protobuf-wire-v1.md)
- [自适应桌面流控制](architecture/adaptive-desktop-stream-control-v1.md)
- [远程系统音频](architecture/remote-system-audio-v1.md)
- [DirectX 采集兼容性](architecture/directx-capture-compatibility-design.md)
- [采集恢复与 Host 光标](architecture/capture-recovery-and-cursor.md)
- [v0.1.3 文件、剪贴板、终端与自重启实施约定](architecture/remote-workspace-v013.md)
- [本地工作台调用接口与脚本示例](architecture/workspace-control-v1.md)
- [普通桌面输入](architecture/ordinary-desktop-remote-input-v1.md)
- [远端 Agent 桥](architecture/remote-development-agent-bridge-v1.md)
- [P2P Debug Bridge](architecture/p2p-debug-bridge-v1.md)
- [无人值守与开机接入](architecture/unattended-boot-access-design.md)
- [Host 更新重启保护](architecture/host-update-restart-protection.md)
- [网络出口选择与异地联线概率分析](architecture/network-exit-selection-analysis.md)

## 测试与联调

- [测试分层、自动化入口与验收矩阵](testing/test-matrix.md)
- [双机桌面流运行手册](testing/p0-dual-machine-desktop-stream-runbook.md)
- [跨 LAN 双机联调](testing/cross-lan-dual-machine-integration-playbook.md)
- [画面排队迟缓与静止模糊诊断交接](testing/desktop-latency-quality-investigation-20260915.md)
- [独立运行目录升级](testing/runtime-directory-upgrade.md)
- [远端 Agent 联调](testing/remote-development-agent-integration-runbook.md)
- [Debug Bridge 联调](testing/p2p-debug-bridge-integration-runbook.md)
- [产品性能基线](testing/product-performance-baseline-v1.md)
- [HEVC 与 H.264 码率对比测量](testing/hevc-bitrate-measurement.md)
- [T29–T31 Linux 最小联测与有界排查](testing/video-link-linux-checks-20261001.md)
- [GitHub Actions 验证范围](testing/github-actions-validation.md)
- [特权输入与 DirectX 检查表](testing/e2e-privileged-directx-checklist.md)

本地或双机证据应写入被 Git 忽略的 `build/reports/` 或 `reports/`。运行信令、密钥、机器路径、真实网络地址和完整日志不得提交。

## 项目执行状态

操作者与专用 Agent 的章程（目标、2026-11-06 进度、决策、Agent 门禁）在仓库根目录，不替代下面的长日志和模块账本：

- [SPEC.md](../SPEC.md)
- [PROGRESS.md](../PROGRESS.md)（日期和摘要；正文在 [progress/](progress/)）
- [DECISIONS.md](../DECISIONS.md)
- [AGENTS.md](../AGENTS.md)
- [当前状态](runtime/PROJECT_STATE.md)
- [任务看板](runtime/MODULE_KANBAN.md)
- [Agent 执行协议](runtime/AGENT_EXECUTION_PROTOCOL.md)
- [模块规格](modules/module-specs.md)
- [阶段日志](logs/DEVLOG.md)
- [v0.1.17 发布说明](releases/v0.1.17.md)
- [v0.1.16 发布说明](releases/v0.1.16.md)
- [v0.1.15 发布说明](releases/v0.1.15.md)
- [v0.1.14 发布说明](releases/v0.1.14.md)
- [v0.1.13 发布说明](releases/v0.1.13.md)
- [v0.1.12 发布说明](releases/v0.1.12.md)
- [v0.1.11 发布说明](releases/v0.1.11.md)
- [v0.1.10 发布说明](releases/v0.1.10.md)
- [v0.1.9 发布说明](releases/v0.1.9.md)
- [v0.1.8 发布说明](releases/v0.1.8.md)
- [v0.1.7 发布说明](releases/v0.1.7.md)
- [v0.1.6 发布说明](releases/v0.1.6.md)
- [v0.1.5 发布说明](releases/v0.1.5.md)
- [v0.1.4 发布说明](releases/v0.1.4.md)
- [v0.1.3 发布说明](releases/v0.1.3.md)
- [v0.1.1 发布说明](releases/v0.1.1.md)
- [v0.1.0 发布说明](releases/v0.1.0.md)

## AI coding 配置

- [仓库 Agent 规则](../AGENTS.md)
- [远端自主执行与结果回执 Skill](../.agents/skills/remote-agent-result-contract/SKILL.md)
- [文档维护规则](../.github/instructions/docs-tree-maintainer.instructions.md)
- [计划模板](../.github/prompts/plan-template.prompt.md)

任何 GitHub 联网操作都必须先向用户说明，并取得当前任务中的明确授权。
