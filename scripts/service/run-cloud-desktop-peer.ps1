[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('host', 'controller')]
    [string]$Role,
    [Parameter(Mandatory)]
    [ValidateSet('Prepare', 'RunLoss')]
    [string]$Phase
)

$ErrorActionPreference = 'Stop'
$peerRole = if ($Role -eq 'host') { 'controller' } else { 'host' }
$root = Join-Path $env:RUNNER_TEMP 'redclaw-cloud-peer'
$privatePath = Join-Path $root 'handshake-private.dpapi'
$keyPath = Join-Path $root 'handshake-public.bin'
$runtimeLogs = Join-Path $root 'runtime'
$evidence = Join-Path $env:RUNNER_TEMP 'redclaw-peer-evidence'
$context = "$($env:GITHUB_REPOSITORY)/$($env:GITHUB_RUN_ID)/$($env:GITHUB_RUN_ATTEMPT)"
New-Item -ItemType Directory -Force -Path $root, $evidence | Out-Null

if ($Phase -eq 'Prepare') {
    Add-Type -AssemblyName System.Security
    $parameters = [Security.Cryptography.CngKeyCreationParameters]::new()
    $parameters.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
    $key = [Security.Cryptography.CngKey]::Create(
        [Security.Cryptography.CngAlgorithm]::ECDiffieHellmanP256, [NullString]::Value, $parameters)
    try {
        if (-not $key.IsEphemeral) { throw 'The pairing key must be ephemeral.' }
        $private = $key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
        $protected = [Security.Cryptography.ProtectedData]::Protect(
            $private, [Text.Encoding]::UTF8.GetBytes($context),
            [Security.Cryptography.DataProtectionScope]::CurrentUser)
        [IO.File]::WriteAllBytes($privatePath, $protected)
        [IO.File]::WriteAllBytes($keyPath, $key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob))
    } finally {
        if ($private) { [Array]::Clear($private) }
        $key.Dispose()
    }
    return
}

function Get-PeerStatus {
    try {
        Get-Content -LiteralPath (Join-Path $runtimeLogs 'status.json') -Raw | ConvertFrom-Json
    } catch {
        $null
    }
}

function Read-NumericFields([string]$Line, [string[]]$Fields) {
    $row = [ordered]@{}
    foreach ($field in $Fields) {
        $match = [regex]::Match($Line, ('\b' + $field + '=(\d+)\b'))
        if ($match.Success) { $row[$field] = [long]$match.Groups[1].Value }
    }
    $row
}

function Get-LossCounters {
    $files = @(Get-ChildItem -LiteralPath $runtimeLogs -File -Filter '*.log*' -ErrorAction SilentlyContinue)
    $lines = @($files | ForEach-Object {
        Get-Content -LiteralPath $_.FullName -Tail 6500 -ErrorAction SilentlyContinue
    } | Sort-Object)
    $desktop = $lines | Where-Object { $_ -like "*Runtime desktop stream stats role=$Role *" } |
        Select-Object -Last 1
    $transport = $lines | Where-Object { $_ -like "*Runtime media transport feedback stats role=$Role *" } |
        Select-Object -Last 1
    $adaptation = $lines | Where-Object { $_ -like "*Runtime stream adaptation stats role=$Role *" } |
        Select-Object -Last 1
    $incomplete = @($lines | Where-Object { $_ -match 'incomplete media frame (reported|evidence observed)' } |
        ForEach-Object {
            $marker = [regex]::Match($_, '\b(?:freshness|classification)=(fresh|delayed|expired|stale_revision|unknown_frame)\b')
            $cause = [regex]::Match($_, '\breason=(incomplete_frame_superseded|fragment_reassembly_failure|incomplete_frame_expired)\b')
            [ordered]@{
                fields = Read-NumericFields $_ @('frame_id','count','age_ms','feedback_age_ms','observed_rate_revision','current_rate_revision','frame_rate_revision')
                classification = $marker.Groups[1].Value
                reason = $cause.Groups[1].Value
            }
        } | Select-Object -Last 12)
    [ordered]@{
        desktop = Read-NumericFields $desktop @(
            'captured','encoded','transmitted','synthetic','received','reassembly_failures',
            'incomplete_frames_dropped','incomplete_frame_feedback_sent_total',
            'incomplete_frame_feedback_received_total','qa_media_fragment_drops',
            'qa_media_loss_frame_id','qa_media_recovery_keyframe_id')
        transport = Read-NumericFields $transport @(
            'transport_lost_packets_total','feedback_received_total','feedback_sent_total',
            'feedback_invalid_total','transport_probe_total','pacer_deadline_drops')
        adaptation = Read-NumericFields $adaptation @(
            'rate_revision','feedback_age_ms','feedback_fresh_total','feedback_delayed_total',
            'feedback_expired_total','feedback_stale_revision_total','feedback_unknown_frame_total')
        incomplete = $incomplete
    }
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Security
$receipt = [ordered]@{
    commit = $env:GITHUB_SHA
    role = $Role
    topology = 'independent_github_windows_runners'
    instance = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData(
        [Text.Encoding]::UTF8.GetBytes("$context/$env:COMPUTERNAME"))).Substring(0, 16)
    display_count = @([Windows.Forms.Screen]::AllScreens).Count
    user_interactive = [Environment]::UserInteractive
    stage = 'peer_key'
    session_samples = @()
}
$runtime = $null
$scene = $null
try {
    $peerDirectory = Join-Path $root 'peer-key'
    $keyDeadline = [DateTimeOffset]::UtcNow.AddSeconds(90)
    $peerKeyName = "desktop-key-$($env:GITHUB_RUN_ATTEMPT)-$peerRole"
    do {
        & gh run download $env:GITHUB_RUN_ID --repo $env:GITHUB_REPOSITORY --name $peerKeyName --dir $peerDirectory *> $null
        $received = $LASTEXITCODE -eq 0
        if (-not $received) { Start-Sleep -Seconds 3 }
    } until ($received -or [DateTimeOffset]::UtcNow -ge $keyDeadline)
    if (-not $received) { throw 'The peer public key was unavailable.' }

    $localKey = $null
    $peerKey = $null
    $ecdh = $null
    $peerEcdh = $null
    $shared = $null
    $rawPrivate = $null
    try {
        $rawPrivate = [Security.Cryptography.ProtectedData]::Unprotect(
            [IO.File]::ReadAllBytes($privatePath), [Text.Encoding]::UTF8.GetBytes($context),
            [Security.Cryptography.DataProtectionScope]::CurrentUser)
        $localKey = [Security.Cryptography.CngKey]::Import(
            $rawPrivate, [Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
        $peerPublic = [IO.File]::ReadAllBytes((Join-Path $peerDirectory 'handshake-public.bin'))
        $peerKey = [Security.Cryptography.CngKey]::Import(
            $peerPublic, [Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
        if ($peerKey.Algorithm -ne [Security.Cryptography.CngAlgorithm]::ECDiffieHellmanP256) {
            throw 'The peer key is not a P-256 ECDH key.'
        }
        $ecdh = [Security.Cryptography.ECDiffieHellmanCng]::new($localKey)
        $peerEcdh = [Security.Cryptography.ECDiffieHellmanCng]::new($peerKey)
        $shared = $ecdh.DeriveKeyFromHash($peerEcdh.PublicKey,
            [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Text.Encoding]::UTF8.GetBytes('redclaw-cloud-desktop-v1'), [Text.Encoding]::UTF8.GetBytes($context))
        $secret = [Convert]::ToHexString($shared)
        $code = $secret.Substring(0, 8)
        $password = ConvertTo-SecureString $secret.Substring(8) -AsPlainText -Force
        $credentialPath = Join-Path $root 'connection-credential.dpapi'
        & (Join-Path $PSScriptRoot 'new-connection-credential.ps1') -Role $Role -Password $password -OutputPath $credentialPath | Out-Null
    } finally {
        if ($rawPrivate) { [Array]::Clear($rawPrivate) }
        if ($shared) { [Array]::Clear($shared) }
        if ($password) { $password.Dispose() }
        $secret = $null
        if ($peerEcdh) { $peerEcdh.Dispose() }
        if ($ecdh) { $ecdh.Dispose() }
        if ($localKey) { $localKey.Dispose() }
        if ($peerKey) { $peerKey.Dispose() }
        Remove-Item -LiteralPath $privatePath -Force -ErrorAction SilentlyContinue
    }

    $receipt.stage = 'startup'
    $executable = (Resolve-Path -LiteralPath 'release/Debug/redclaw_desktop.exe').Path
    $receipt.runtime_sha256 = (Get-FileHash -LiteralPath $executable).Hash
    New-Item -ItemType Directory -Force -Path $runtimeLogs | Out-Null
    $options = @('--gui-auto-start','--gui-role',$Role,'--connection-credential-file',$credentialPath,
        '--session-code',$code,'--signal-transport','dht','--signal-timeout-seconds','0',
        '--run-seconds','0','--signal-dir',(Join-Path $root 'signal'),
        '--stream-smoke','--enable-ice-tcp','--ice-udp-port','55000',
        '--ice-server','stun:stun.l.google.com:19302','--ice-server','stun:stun.cloudflare.com:3478',
        '--log-dir',$runtimeLogs,'--enable-debug-control','--debug-control-name','RedClawDesktop.CloudDebug.v1',
        '--enable-workspace-control','--workspace-control-name','RedClawDesktop.CloudWorkspace.v1')
    if ($Role -eq 'host') {
        $options += @('--gui-persist-host-wait','--stream-require-capture','--allow-remote-input')
        $scene = Start-Process -FilePath powershell.exe -WindowStyle Hidden -PassThru -ArgumentList @(
            '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
            (Resolve-Path 'scripts/capture/run-local-high-motion-scene.ps1').Path,
            '-Width', '640', '-Height', '480', '-DurationSeconds', '600',
            '-ReportFile', (Join-Path $root 'motion.json')
        ) -RedirectStandardError (Join-Path $root 'motion-error.txt')
    } else {
        $options += @('--stream-qa-drop-one-media-fragment','--stream-qa-incomplete-feedback-class','fresh')
    }

    $launch = [Diagnostics.ProcessStartInfo]::new($executable)
    $launch.WorkingDirectory = Split-Path $executable -Parent
    $launch.UseShellExecute = $false
    foreach ($option in $options) { $launch.ArgumentList.Add($option) }
    $runtime = [Diagnostics.Process]::Start($launch)
    $code = $null
    $options = $null
    $receipt.stage = 'await_streaming'
    $deadline = [DateTimeOffset]::UtcNow.AddSeconds(195)
    $activeAt = $null
    $samples = [Collections.Generic.List[object]]::new()
    while (-not $runtime.HasExited -and [DateTimeOffset]::UtcNow -lt $deadline) {
        $status = Get-PeerStatus
        if ($status) {
            $samples.Add([ordered]@{
                utc = [DateTimeOffset]::UtcNow.ToString('o')
                phase = $status.phase
                connected = $status.connected
                channel_open = $status.channel_open
                ice_state = $status.ice_state
                dht_ready = $status.dht_listener.ready
                dht_reachable = $status.dht_reachable
                fetch_hits = $status.dht.fetch_hits
                remote_revision_present = [long]$status.dht.remote_revision -gt 0
                generation = $status.ice_checks.peer_generation
                gui_presented = $status.stream.gui_presented
                gui_present_failures = $status.stream.gui_present_failures
                gui_decode_failures = $status.stream.gui_decode_failures
                captured = $status.stream.captured
                transmitted = $status.stream.transmitted
                synthetic = $status.stream.synthetic
                decoder_recovery_displayable_acks = $status.stream.decoder_recovery_displayable_acks_total
                transport_path = $status.transport_path
            })
            if (-not $activeAt -and $status.phase -eq 'streaming' -and $status.connected -and $status.channel_open) {
                $activeAt = [DateTimeOffset]::UtcNow
                $receipt.stage = 'observe_loss'
                $deadline = $activeAt.AddSeconds($(if ($Role -eq 'host') { 78 } else { 55 }))
            }
        }
        Start-Sleep -Seconds 2
    }
    $receipt.session_samples = $samples.ToArray()
    $receipt.loss = Get-LossCounters
    if (-not $activeAt) { throw 'The cross-runner pair did not enter streaming.' }
    $receipt.stage = 'loss_observed'
} finally {
    if (-not $receipt.Contains('loss')) { $receipt.loss = Get-LossCounters }
    $receipt | ConvertTo-Json -Depth 9 | Set-Content -LiteralPath (Join-Path $evidence "$Role.json") -Encoding utf8
    if ($runtime -and -not $runtime.HasExited) { $runtime.Kill($true) }
    if ($scene -and -not $scene.HasExited) { $scene.Kill() }
}
