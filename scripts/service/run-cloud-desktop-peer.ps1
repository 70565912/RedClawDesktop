[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('host', 'controller')]
    [string]$Role,
    [Parameter(Mandatory)]
    [ValidateSet('cap','ref1100','ref840','ref1000','curve','curve2','curve3','varying','network','loss','scenes',
        'overview','onefps','recovery','weak')]
    [string]$ProfileName,
    [switch]$Baseline,
    [switch]$Prepare
)

$ErrorActionPreference = 'Stop'
$peerRole = if ($Role -eq 'host') { 'controller' } else { 'host' }
$weak = $ProfileName -eq 'weak'
$rtpRecovery = $weak -or $ProfileName -eq 'recovery'
$Phase = switch ($ProfileName) {
    'loss' { 'RunLoss' }
    'scenes' { 'RunScenes' }
    'recovery' { 'RunScenes' }
    'weak' { 'RunScenes' }
    default { 'RunNetwork' }
}
$caseName = if ($Baseline) { "base-$ProfileName" } else { $ProfileName }
# Keep both arms recording through the Host's motion phase even if the two
# independent streaming notices arrive at different times. The gate still
# requires the original full 40 s before and 60 s after the same link curve.
$exportAfter = if ($env:RTP_STUDY -eq '1') { 206 } else { 190 }
if ($env:RTP_STUDY -eq '1') {
    # Only the frozen reference needs opt-ins. Exercise the installed defaults
    # on both candidate roles, including the separate recovery scene.
    if ($Baseline) {
        $env:REDCLAW_RTP_VIDEO = '1'
        $env:REDCLAW_SRTP_CONTROL_PRIORITY = '1'
        $env:REDCLAW_PROTECTED_BACKPRESSURE = '0'
    } else {
        Remove-Item Env:\REDCLAW_RTP_VIDEO,Env:\REDCLAW_SRTP_CONTROL_PRIORITY,Env:\REDCLAW_PROTECTED_BACKPRESSURE -ErrorAction SilentlyContinue
    }
}
$root = Join-Path $env:RUNNER_TEMP "redclaw-cloud-peer/$caseName"
$privatePath = Join-Path $root 'handshake-private.dpapi'
$keyPath = Join-Path $root 'handshake-public.bin'
$runtimeLogs = Join-Path $root 'runtime'
$evidence = Join-Path $env:RUNNER_TEMP "redclaw-peer-evidence/$caseName"
$context = "$($env:GITHUB_REPOSITORY)/$($env:GITHUB_RUN_ID)/$($env:GITHUB_RUN_ATTEMPT)/$caseName"
New-Item -ItemType Directory -Force -Path $root, $evidence | Out-Null

if ($Prepare) {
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

if ($Role -eq 'host' -and $Phase -eq 'RunScenes') {
    if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
        throw 'This fixture authorizes input only in a disposable GitHub-hosted Windows runner.'
    }
    # The normal Host GUI reads this checkbox from its Qt settings at startup.
    $hostSettings = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\RedClaw\RedClawDesktop\host')
    try {
        $hostSettings.SetValue('allow_remote_control', 1, [Microsoft.Win32.RegistryValueKind]::DWord)
    } finally {
        $hostSettings.Dispose()
    }
}

function Get-PeerStatus {
    try {
        # QSaveFile replaces status.json while this peer is sampling it.
        # Keep the old snapshot readable without blocking the next commit.
        $path = Join-Path $runtimeLogs 'status.json'
        $stream = [IO.FileStream]::new($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
            ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
        try {
            $reader = [IO.StreamReader]::new($stream)
            try { $snapshot = $reader.ReadToEnd() }
            finally { $reader.Dispose() }
        } finally { $stream.Dispose() }
        $snapshot | ConvertFrom-Json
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

function Get-RuntimeLines {
    $files = @(Get-ChildItem -LiteralPath $runtimeLogs -File -Filter '*.log*' -ErrorAction SilentlyContinue)
    $files | ForEach-Object {
        Get-Content -LiteralPath $_.FullName -Tail 6500 -ErrorAction SilentlyContinue
    } | Sort-Object
}

function Get-StartupEvidence($Snapshot) {
    # Only export fixed markers and the worker exit number. The original
    # errors and runtime lines can contain local addresses or credentials.
    $lines = @(Get-RuntimeLines)
    $exitCode = $null
    if ($Snapshot.phase -eq 'failed' -and
        $Snapshot.last_error -cmatch '^(?:Stopped|Crashed) \(exit=(-?[0-9]{1,10})\)$') {
        $exitCode = [long]$Matches[1]
    }
    [ordered]@{
        worker_exit = $exitCode
        credential_rejected = [bool]($lines -match 'Runtime connection_auth rejected')
        port_reservation_failed = [bool]($lines -match 'Runtime ICE UDP port reservation failed')
        runtime_started = [bool]($lines -match 'RedClawDesktop runtime mode started')
        signaling_init_failed = [bool]($lines -match 'Runtime signaling init failed')
        dht_init_failed = [bool]($lines -match 'Runtime DHT (listener startup|publisher instance initialization) failed')
        dht_initialized = [bool]($lines -match 'Runtime DHT setup complete')
        pacer_failed = [bool]($lines -match 'Runtime desktop media pacer failed to start')
        gathering_requested = [bool]($lines -match 'Runtime ICE gathering start requested')
        gathering_started = [bool]($lines -match 'Runtime ICE gathering started')
        offer_failed = [bool]($lines -match 'Runtime persistent Host DHT offer failed')
    }
}

function Get-LossCounters {
    $lines = @(Get-RuntimeLines)
    # The runtime can still be appending the last line. Use one complete
    # stats record from this role. Never merge counters across observations.
    $desktop = $lines | Where-Object {
        $_ -like "*Runtime desktop stream stats role=$Role *" -and
            $_ -match '\bcaptured=\d+\b' -and $_ -match '\breceived=\d+\b' -and
            $_ -match '\bqa_media_recovery_keyframe_id=\d+\b'
    } | Select-Object -Last 1
    $transport = $lines | Where-Object { $_ -like "*Runtime media transport feedback stats role=$Role *" } |
        Select-Object -Last 1
    $adaptation = $lines | Where-Object { $_ -like "*Runtime stream adaptation stats role=$Role *" } |
        Select-Object -Last 1
    $incomplete = @($lines | Where-Object { $_ -match 'incomplete media frame (reported|evidence observed)' } |
        Sort-Object -Unique | ForEach-Object {
            $marker = [regex]::Match($_, '\b(?:freshness|classification)=(fresh|delayed|expired|stale_revision|unknown_frame)\b')
            $cause = [regex]::Match($_, '\breason=(incomplete_frame_superseded|fragment_reassembly_failure|incomplete_frame_expired)\b')
            [ordered]@{
                fields = Read-NumericFields $_ @('frame_id','count','feedback_age_ms','observed_revision','current_revision')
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
                'feedback_invalid_total','transport_probe_total','pacer_deadline_drops',
                'expired_in_flight_packets','transport_acked_packets_total')
        adaptation = Read-NumericFields $adaptation @(
            'rate_revision','feedback_age_ms','feedback_fresh_total','feedback_delayed_total',
            'feedback_expired_total','feedback_stale_revision_total','feedback_unknown_frame_total')
        incomplete = $incomplete
    }
}

function Get-BoardState {
    try {
        Get-Content -LiteralPath (Join-Path $root 'fixture-state.json') -Raw | ConvertFrom-Json
    } catch {
        $null
    }
}

function Get-ControllerPresentationTrace($result) {
    if (-not $result.ok) { throw 'Controller trace export failed.' }
    $stage = [Array]::IndexOf(@($result.result.measurement.stage_names), 'displayed_frame')
    $before = [Diagnostics.Stopwatch]::GetTimestamp()
    $utc = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() * 1000L
    $after = [Diagnostics.Stopwatch]::GetTimestamp()
    $clock = [long](($before + ($after - $before) / 2.0) * 1000000.0 / [Diagnostics.Stopwatch]::Frequency)
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($result.result.trace_path))
    try {
        if ([Text.Encoding]::ASCII.GetString($reader.ReadBytes(8)) -ne 'RCDTRC01' -or $stage -lt 0) {
            throw 'Unexpected presentation trace format.'
        }
        $count = $reader.ReadUInt32()
        $overflow = $reader.ReadUInt64()
        $armed = $reader.ReadUInt64()
        if ($count -gt 262144 -or $reader.BaseStream.Length -ne 28L + 28L * $count) {
            throw 'Unexpected presentation trace length.'
        }
        $frames = [Collections.Generic.List[long]]::new()
        [long]$last = $armed
        for ($index = 0; $index -lt $count; $index++) {
            $kind = $reader.ReadUInt32()
            $null = $reader.ReadUInt64()
            [long]$end = $reader.ReadUInt64()
            $null = $reader.ReadUInt64()
            $last = [Math]::Max($last, $end)
            if ($kind -eq $stage) { $frames.Add($end - $clock) }
        }
        [ordered]@{ anchor_utc_us = $utc; anchor_steady_us = $clock; overflow = $overflow; armed_offset_us = [long]$armed - $clock;
            last_offset_us = $last - $clock; frame_offsets_us = $frames.ToArray() }
    } finally { $reader.Dispose() }
}

function Get-HostSceneEvidence {
    $events = @(Get-Content -LiteralPath (Join-Path $root 'fixture-input.log') -ErrorAction SilentlyContinue |
        ForEach-Object {
            if ($_ -match '^(?<utc>[0-9T:.+Z-]+) (?<event>F(?:1[3-9]|2[0-4])_(?:down|up)|click) display=(?<display>\d+) (?:steady_us=(?<stamp>\d+) )?') {
                [ordered]@{ utc = $Matches.utc; event = $Matches.event; display = [int]$Matches.display; steady_us = [long]$Matches.stamp }
            }
        })
    $lines = @(Get-RuntimeLines | Sort-Object -Unique)
    $captureFields = @('source_revision','submission_fps','held_bitrate_kbps','still_bitrate_kbps')
    $timestamped = '^\[(?<utc>\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d+)\]'
    [ordered]@{
        input_events = $events
        static_refresh = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime static still refresh ')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; fields = Read-NumericFields $_ $captureFields }
            }
        })
        reference_frames = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime static reference frame ')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; fields = Read-NumericFields $_ @('bytes','width','height') }
            }
        })
        still_pictures = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime static still (?<stage>admitted|presented) ')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; stage = $Matches.stage; fields = Read-NumericFields $_ @('frame_id','bytes') }
            }
        })
        playback = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime stream adaptation stats role=host .* peer_playback_paused=[01]\b')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; fields = Read-NumericFields $_ @('applied_fps','peer_playback_paused','peer_playback_version','peer_presented_total','peer_presented_frame_id','peer_presented_keyframe_id') }
            }
        })
        input_lease_expired = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime remote input first_pause role=host .* reason=lease_expired ')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; fields = Read-NumericFields $_ @('last_sync_age_ms','applied_sequence','capture_generation') }
            }
        })
        transport = @($lines | ForEach-Object {
            if ($_ -match ($timestamped + '.*Runtime media transport feedback stats role=host ')) {
                [ordered]@{ utc = $Matches.utc + 'Z'; fields = Read-NumericFields $_ @('transport_acked_packets_total','transport_lost_packets_total','expired_in_flight_packets') }
            }
        })
    }
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Security
$receipt = [ordered]@{
    commit = $env:GITHUB_SHA
    profile = $ProfileName
    run_id = $env:GITHUB_RUN_ID
    attempt = $env:GITHUB_RUN_ATTEMPT
    role = $Role
    topology = 'independent_github_windows_runners'
    runner_public_key_sha256 = (Get-FileHash -LiteralPath $keyPath).Hash
    display_count = @([Windows.Forms.Screen]::AllScreens).Count
    user_interactive = [Environment]::UserInteractive
    stage = 'peer_key'
    session_samples = @()
}
$runtime = $null
$scene = $null
$linkFixture = $null
$traceJob = $null
$inputJob = $null
$timeline = $null
$packetTraceJob = $null
$packetTrace = $null
$timelineScript = Join-Path $PSScriptRoot 'cloud-peer-timeline.ps1'
. $timelineScript
try {
    $peerDirectory = Join-Path $root 'peer-key'
    # Each public key is available only after its Runner finishes staging the candidate.
    # A cold Runner may still be compiling FFmpeg while its peer is ready.
    # Synchronize once, before any scenario clock starts. Never start the next
    # arm on just one peer because the other build took more than ten minutes.
    $firstPair = $env:RTP_STUDY -eq '1' -and $Baseline -and $ProfileName -eq 'cap'
    $keyWaitMinutes = if ($firstPair) { 120 } else { 10 }
    $keyDeadline = [DateTimeOffset]::UtcNow.AddMinutes($keyWaitMinutes)
    $peerKeyName = "desktop-key-$($env:GITHUB_RUN_ATTEMPT)-$peerRole"
    do {
        & gh run download $env:GITHUB_RUN_ID --repo $env:GITHUB_REPOSITORY --name $peerKeyName --dir $peerDirectory *> $null
        $received = $LASTEXITCODE -eq 0
        if (-not $received) {
            if ($firstPair) { Start-Sleep -Seconds 20 } else { Start-Sleep -Seconds 5 }
        }
    } until ($received -or [DateTimeOffset]::UtcNow -ge $keyDeadline)
    if (-not $received) { throw 'The peer public key was unavailable.' }
    Remove-Item Env:\GH_TOKEN -ErrorAction SilentlyContinue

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
        $peerPublicPath = Join-Path $peerDirectory "$caseName/handshake-public.bin"
        if (-not (Test-Path -LiteralPath $peerPublicPath)) {
            # Single-file artifacts may omit the root directory.
            $peerPublicPath = Join-Path $peerDirectory 'handshake-public.bin'
        }
        $peerPublic = [IO.File]::ReadAllBytes($peerPublicPath)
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
        $password = [Security.SecureString]::new()
        for ($index = 8; $index -lt $secret.Length; ++$index) {
            $password.AppendChar($secret[$index])
        }
        $password.MakeReadOnly()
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
    $reference = $Baseline -and $env:RTP_STUDY -eq '1'
    $buildRoot = if ($reference) { 'r32/release' } else { 'release' }
    $executable = (Resolve-Path -LiteralPath "$buildRoot/Debug/redclaw_desktop.exe").Path
    $receipt.source_commit = if ($reference) { $env:R32_COMMIT } else { $env:GITHUB_SHA }
    $receipt.runtime_sha256 = (Get-FileHash -LiteralPath $executable).Hash
    New-Item -ItemType Directory -Force -Path $runtimeLogs | Out-Null
    $options = @('--gui-auto-start','--gui-role',$Role,'--connection-credential-file',$credentialPath,
        '--session-code',$code,'--signal-transport','dht','--signal-timeout-seconds','0',
        '--run-seconds','0','--signal-dir',(Join-Path $root 'signal'),
        '--stream-smoke','--ice-udp-port','55000',
        '--ice-server','stun:stun.l.google.com:19302','--ice-server','stun:stun.cloudflare.com:3478',
        '--log-dir',$runtimeLogs,'--enable-debug-control','--debug-control-name','RedClawDesktop.CloudDebug.v1')
    if ($Phase -ne 'RunNetwork') { $options += '--enable-ice-tcp' }
    if ($Role -eq 'host') {
        $options += @('--gui-persist-host-wait','--stream-require-capture')
        $sceneOptions = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File')
        if ($Phase -in @('RunScenes','RunNetwork')) {
            $sceneOptions += @((Join-Path $PSScriptRoot 'run-cloud-desktop-test-board.ps1'), '-Directory', $root)
            if ($weak) { $sceneOptions += '-WeakKeys' }
        } else {
            $sceneOptions += @(
                (Resolve-Path 'scripts/capture/run-local-high-motion-scene.ps1').Path,
                '-Width', '640', '-Height', '480', '-DurationSeconds', '600',
                '-ReportFile', (Join-Path $root 'motion.json'))
        }
        $scene = Start-Process -FilePath powershell.exe -WindowStyle Hidden -PassThru -ArgumentList $sceneOptions -RedirectStandardError (Join-Path $root 'motion-error.txt')
        if ($Phase -in @('RunScenes','RunNetwork')) {
            $fixtureDeadline = [DateTimeOffset]::UtcNow.AddSeconds(20)
            while (-not $scene.HasExited -and -not (Test-Path -LiteralPath (Join-Path $root 'fixture-state.json')) -and
                   [DateTimeOffset]::UtcNow -lt $fixtureDeadline) { Start-Sleep -Milliseconds 200 }
            if (-not (Test-Path -LiteralPath (Join-Path $root 'fixture-state.json'))) {
                $receipt.stage = 'fixture_startup'
                throw 'The Host did not create the visible test board.'
            }
        }
    } elseif ($Phase -ne 'RunNetwork' -and -not $rtpRecovery) {
        $options += @('--stream-qa-drop-one-media-fragment','--stream-qa-incomplete-feedback-class','fresh')
    }

    $traceHost = $Role -eq 'host' -and $ProfileName -in @('cap','overview')
    if ($Phase -eq 'RunNetwork' -and ($Role -eq 'controller' -or $traceHost)) {
        # Resolve and initialize the thread-job module before timing the session.
        $warmup = Start-ThreadJob -ScriptBlock { $true }
        if (-not (Receive-Job -Job $warmup -Wait -AutoRemoveJob)) { throw 'Trace worker unavailable.' }
    }
    $launch = [Diagnostics.ProcessStartInfo]::new($executable)
    $launch.WorkingDirectory = Split-Path $executable -Parent
    $launch.UseShellExecute = $false
    $launch.RedirectStandardOutput = $true
    $launch.RedirectStandardError = $true
    $null = $launch.Environment.Remove('REDCLAW_QA_DESKTOP_LATCH')
    $null = $launch.Environment.Remove('REDCLAW_QA_RTP_SCENE')
    if ($rtpRecovery -and $Role -eq 'controller') {
        $launch.Environment['REDCLAW_QA_RTP_SCENE'] = if ($weak) { 'weak' } else { '135145' }
    }
    if (($Phase -eq 'RunScenes' -and $Role -eq 'controller') -or
        ($ProfileName -eq 'onefps' -and $Role -eq 'host')) {
        $latchName = 'Local\RedClaw.CloudFixture.' + [guid]::NewGuid().ToString('N')
        $latch = [Threading.EventWaitHandle]::new($false, [Threading.EventResetMode]::ManualReset, $latchName)
        $launch.Environment['REDCLAW_QA_DESKTOP_LATCH'] = $latchName
    }
    if ($Phase -eq 'RunNetwork' -or $rtpRecovery) {
        $timeline = New-PeerTimeline
        $launch.Environment['REDCLAW_QA_TIMELINE_V1'] = $timeline.Name
        if ($Role -eq 'controller' -and $ProfileName -eq 'overview') {
            $launch.Environment['REDCLAW_QA_OVERVIEW'] = $ProfileName
        }
    }
    foreach ($option in $options) { $launch.ArgumentList.Add($option) }
    $runtime = [Diagnostics.Process]::Start($launch)
    $null = $runtime.StandardOutput.BaseStream.CopyToAsync([IO.Stream]::Null)
    $null = $runtime.StandardError.BaseStream.CopyToAsync([IO.Stream]::Null)
    $code = $null
    $options = $null
    $receipt.stage = 'await_streaming'
    # Public DHT propagation is separate from the timed impairment and can
    # cross several publication cycles on hosted Windows networks.
    $deadline = [DateTimeOffset]::UtcNow.AddMinutes(7)
    $activeAt = $null
    $fixturePath = Join-Path $root 'mode.txt'
    $samples = [Collections.Generic.List[object]]::new()
    while (-not $runtime.HasExited -and [DateTimeOffset]::UtcNow -lt $deadline) {
        $now = [DateTimeOffset]::UtcNow
        $board = $null
        if ($Phase -in @('RunScenes','RunNetwork') -and $Role -eq 'host') {
            $staticAfterSeconds = if ($Phase -eq 'RunNetwork') { 202 } else { 50 }
            if ($rtpRecovery -and $activeAt) {
                # Reassert the board's z-order and read the baseline key tile before motion.
                # Freeze again for the independent lease-expiry check after the faults.
                $age = ($now - $activeAt).TotalSeconds
                $motionEnd = if ($weak) { 106 } else { 68 }
                $mode = if ($age -ge 24 -and $age -lt $motionEnd) { 'motion' } else { 'static' }
                if ($lastBoardMode -ne $mode) {
                    Set-Content -LiteralPath $fixturePath -Value $mode -Encoding ascii
                    $lastBoardMode = $mode
                }
            } elseif ($activeAt -and -not $receipt.static_requested_utc -and $now -ge $activeAt.AddSeconds($staticAfterSeconds)) {
                Set-Content -LiteralPath $fixturePath -Value 'static' -Encoding ascii
                $receipt.static_requested_utc = $now.ToString('o')
            }
            $board = Get-BoardState
        }
        $status = Get-PeerStatus
        if ($status) {
            $samples.Add([ordered]@{
                utc = $now.ToString('o')
                phase = $status.phase
                connected = $status.connected
                channel_open = $status.channel_open
                ice_state = $status.ice_state
                dht_ready = $status.dht_listener.ready
                dht_reachable = $status.dht_reachable
                fetch_hits = $status.dht.fetch_hits
                remote_revision_present = [long]$status.dht.remote_revision -gt 0
                generation = $status.ice_checks.peer_generation
                worker_id = $status.runtime_pid
                gui_presented = $status.stream.gui_presented
                gui_present_failures = $status.stream.gui_present_failures
                gui_decode_failures = $status.stream.gui_decode_failures
                captured = $status.stream.captured
                transmitted = $status.stream.transmitted
                synthetic = $status.stream.synthetic
                decoder_recovery_displayable_acks = $status.stream.decoder_recovery_displayable_acks_total
                transport_path = $status.transport_path
                board_mode = $board.mode
                board_static_paints = $board.static_paints
            })
            if (-not $activeAt -and $status.phase -eq 'streaming' -and $status.connected -and $status.channel_open) {
                $activeAt = [DateTimeOffset]::UtcNow
                $receipt.stage = if ($Phase -eq 'RunLoss') { 'observe_loss' } else { 'observe_desktop' }
                $observationSeconds = if ($Phase -eq 'RunLoss') {
                    if ($Role -eq 'host') { 78 } else { 55 }
                } elseif ($weak) {
                    if ($Role -eq 'host') { 185 } else { 155 }
                } elseif ($rtpRecovery) {
                    if ($Role -eq 'host') { 135 } else { 110 }
                } elseif ($Phase -eq 'RunNetwork') {
                    # Leave enough common quiet time even if the Controller
                    # enters streaming before the next Host status publication.
                    if ($Role -eq 'host') { 268 } else { 252 }
                } elseif ($Role -eq 'host') { 185 } else { 70 }
                $deadline = $activeAt.AddSeconds($observationSeconds)
                if ($Phase -eq 'RunNetwork') {
                    $linkLaunch = [Diagnostics.ProcessStartInfo]::new('powershell.exe')
                    $linkLaunch.CreateNoWindow = $true
                    $linkLaunch.UseShellExecute = $false
                    $linkLaunch.RedirectStandardOutput = $true
                    $linkLaunch.RedirectStandardError = $true
                    $null = $linkLaunch.Environment.Remove('REDCLAW_QA_DESKTOP_LATCH')
                    if ($ProfileName -eq 'onefps' -and $Role -eq 'host') {
                        $linkLaunch.Environment['REDCLAW_QA_DESKTOP_LATCH'] = $latchName
                    }
                    $linkArguments = @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',
                        (Join-Path $PSScriptRoot 'test-cloud-desktop-link.ps1'),$Role,$executable,$status.runtime_pid,
                        (Join-Path $evidence "link-$Role.json"),'55000')
                    if ($ProfileName -in @('network','varying')) { $linkArguments += '-InjectExternalLoss' }
                    if ($ProfileName -like 'curve*' -or $ProfileName -eq 'varying') { $linkArguments += '-Varying' }
                    if ($ProfileName -like 'ref*') { $linkArguments += @('-ReferenceKbps', $ProfileName.Substring(3)) }
                    foreach ($argument in $linkArguments) { $linkLaunch.ArgumentList.Add($argument) }
                    $linkFixture = [Diagnostics.Process]::Start($linkLaunch)
                    $null = $linkFixture.StandardOutput.BaseStream.CopyToAsync([IO.Stream]::Null)
                    $null = $linkFixture.StandardError.BaseStream.CopyToAsync([IO.Stream]::Null)
                    if ($traceHost) {
                        # Endpoint enumeration and PktMon startup on a cold runner
                        # can take longer than the status sampling deadline.
                        try {
                            $workerId = $status.runtime_pid
                            $packetTraceJob = Start-ThreadJob -ScriptBlock {
                                . $using:timelineScript
                                Start-CapPacketTrace $using:root $using:workerId
                            }
                        } catch { $receipt.packet_trace_started = $false }
                    }
                }
            }
        }
        # Wait for pre-loss status and several Host telemetry intervals. Never
        # synthesize the initial zero or move the scorer's observation window.
        if ($rtpRecovery -and $Role -eq 'controller' -and $activeAt -and -not $inputJob -and
            $now -ge $activeAt.AddSeconds(7) -and $status.stream.gui_presented -gt 0) {
            # Keep the status sampler independent of window capture and lease holds.
            $scenario = Join-Path $PSScriptRoot 'test-cloud-desktop-scenes.ps1'
            $inputJob = Start-ThreadJob -ScriptBlock {
                & $using:scenario -Controller $using:runtime -RuntimeLogs $using:runtimeLogs `
                    -EvidenceDirectory $using:evidence -RtpLatch $using:latch -StreamingAt $using:activeAt -Weak:$using:weak
            }
        }
        if ($Phase -eq 'RunScenes' -and -not $rtpRecovery -and $Role -eq 'controller' -and $activeAt -and
            -not $receipt.loss_armed_utc -and $now -ge $activeAt.AddSeconds(14) -and
            $status.connected -and $status.channel_open -and $status.stream.gui_presented -gt 0) {
            $receipt.loss_armed_utc = [DateTimeOffset]::UtcNow.ToString('o')
            $receipt.pre_loss_draws = $status.stream.gui_presented
            $receipt.pre_loss_acks = $status.stream.decoder_recovery_displayable_acks_total
            if (-not $latch.Set()) { throw 'Unable to arm the single-fragment injection.' }
        }
        if ($Phase -eq 'RunNetwork' -and $Role -eq 'controller' -and $activeAt) {
            # The first pipe request can take several seconds on a cold Runner.
            # Keep sampling the independent status file while the request runs.
            if ($traceJob -and $traceJob.State -in @('Completed','Failed','Stopped')) {
                try {
                    $traceStage = $request
                    $response = Receive-Job -Job $traceJob -Wait -ErrorAction Stop
                    if (-not $response.ok) {
                        $receipt.trace_failure_code = if ($null -eq $response) { 'missing_response' }
                            elseif ($response.error_code -eq 'diagnostic_barrier_failed') { 'diagnostic_barrier_failed' }
                            else { 'request_rejected' }
                        if ($response.status.diagnostic_writer) {
                            $receipt.trace_writer_failures = [long]$response.status.diagnostic_writer.failures
                            $receipt.trace_writer_dropped = [long]$response.status.diagnostic_writer.log_dropped
                            $failedStage = $response.status.diagnostic_writer.first_failure_stage
                            if ($failedStage -cin @('status','log','barrier_work','runtime_diagnostics')) {
                                $receipt.trace_writer_first_failure = $failedStage
                            }
                        }
                        throw 'Trace request failed.'
                    }
                    if ($receipt.trace_armed) {
                        $traceStage = 'read_export'
                        $receipt.presentation_trace = Get-ControllerPresentationTrace $response
                    } else {
                        $receipt.trace_armed = $true
                    }
                } catch {
                    $receipt.trace_failure_type = $_.Exception.GetType().Name
                    $receipt.trace_failure_stage = $traceStage
                    $receipt.trace_failure_line = $_.InvocationInfo.ScriptLineNumber
                }
                Remove-Job -Job $traceJob
                $traceJob = $null
            }
            if (-not $traceJob -and -not $receipt.Contains('trace_failure_type') -and
                -not $receipt.Contains('presentation_trace') -and
                ((-not $receipt.trace_armed -and $now -ge $activeAt.AddSeconds(2)) -or
                 $now -ge $activeAt.AddSeconds($exportAfter))) {
                $request = if ($receipt.trace_armed) { 'measurement_export' } else { 'measurement_arm' }
                $controlScript = Join-Path $PSScriptRoot 'invoke-cross-lan-debug-control.ps1'
                $traceJob = Start-ThreadJob -ScriptBlock {
                    & $using:controlScript -Action $using:request `
                        -Role controller -ControlName 'RedClawDesktop.CloudDebug.v1' -TimeoutMs 20000 -Json | ConvertFrom-Json
                }
            }
        }
        $elapsedMs = ([DateTimeOffset]::UtcNow - $now).TotalMilliseconds
        Start-Sleep -Milliseconds ([Math]::Clamp([int](1500 - $elapsedMs), 100, 1500))
    }
    $receipt.session_samples = $samples.ToArray()
    $receipt.loss = Get-LossCounters
    if ($Role -eq 'controller') {
        $receipt.loss_injected = [long]$receipt.loss.desktop.qa_media_fragment_drops -eq 1
        $receipt.recovery_keyframe_completed = $receipt.loss_injected -and
            [long]$receipt.loss.desktop.qa_media_recovery_keyframe_id -gt [long]$receipt.loss.desktop.qa_media_loss_frame_id
    }
    if (-not $activeAt) {
        $receipt.startup = Get-StartupEvidence (Get-PeerStatus)
        throw 'The cross-runner pair did not enter streaming.'
    }
    if ($rtpRecovery -and $Role -eq 'controller') {
        $receipt.stage = 'verify_rtp_recovery'
        if (-not $inputJob) { throw 'The input fixture never saw a presentation.' }
        Receive-Job -Job $inputJob -Wait -ErrorAction Stop
        $receipt.stage = 'recovery_recorded'
    } elseif ($Phase -eq 'RunScenes') {
        if ($Role -eq 'controller') {
            $receipt.stage = 'desktop_scenarios'
            $sceneOptions = @{
                Controller = $runtime
                RuntimeLogs = $runtimeLogs
                EvidenceDirectory = $evidence
            }
            & (Join-Path $PSScriptRoot 'test-cloud-desktop-scenes.ps1') @sceneOptions
            $receipt.stage = 'desktop_scenarios_recorded'
        } else {
            $receipt.host_scenes = Get-HostSceneEvidence
            $receipt.stage = 'host_desktop_observed'
        }
    } elseif ($Phase -eq 'RunNetwork') {
        $receipt.stage = 'link_observation'
        if ($Role -eq 'host') {
            $receipt.host_scenes = Get-HostSceneEvidence
        } else {
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'invoke-cloud-test-window.ps1') `
                -ProcessId $runtime.Id -Action Capture -OutputPath (Join-Path $evidence 'board-static.png') *> $null
            $receipt.board_pixels = Test-Path (Join-Path $evidence 'board-static.png')
        }
        $receipt.runtime_events = @(Get-RuntimeLines | Where-Object {
            $_ -like "*Runtime stream adaptation stats role=$Role *" -or
            $_ -like "*Runtime media transport feedback stats role=$Role *" -or
            $_ -like '*Runtime media transport timing role=host v=1 *' -or
            $_ -like "*Runtime desktop stream stats role=$Role *" -or
            $_ -like '*Runtime stream adaptation decision *' -or
            $_ -like '*Runtime ICE check stats *'
        } | Sort-Object -Unique | ForEach-Object {
            if ($_ -match '^\[(?<utc>\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d+)\]') {
                $utc = $Matches.utc + 'Z'
                $reason = [regex]::Match($_, '\btrial_rollback=(none|playback_interrupted|transport_pressure|rtt_pressure|media_queue_growth|confirmation_timeout|insufficient_evidence|sender_underfilled)\b')
                [ordered]@{ utc = $utc; fields = Read-NumericFields $_ @(
                    'captured','transmitted','received','encoded_frames_reassembled','media_fragments_received',
                    'video_track_active','media_fragments_sent','fragment_parse_failures','reassembly_failures',
                    'feedback_payload_bytes','receiver_stats_payload_bytes','transmit_failures',
                    'srtp_control_priority','protected_backpressure','control_deferrals','qa_one_fps','pacer_outstanding_bytes',
                    'serviced_sequence','natural_backpressure','encoded_waiting','active_frames','pacer_pending_depth','cut_bitrate',
                    'thumbnail_submitted','thumbnail_sent','thumbnail_failed','thumbnail_discarded',
                    'decision_ms','rtt_sample','sequence','frame_id','delivery_valid','measured_delivery_kbps','matched_packet_kbps',
                    'trial_active','trial_initial_queue_ms','media_queue_ms','queue_excess_ms','queue_allowance_us',
                    'matched_feedback','feedback_fresh','revision_consistent','sent_known','sent_delta','decoded_delta',
                    'presented_delta','backoff','reduce_fps','starvation','ping_timeouts','blocked','encoder_pressure',
                    'wire_bytes_per_frame','budget_cut','clear_probe_budget','draining_probe_budget','congestion_ceiling_fps',
                    'hot_rc','bitrate_first','bitrate_before','bitrate_after','network_pressure','displayable_caught_up',
                    'media_age_ms','loss_per_mille','in_flight','recovery_healthy','queue_trial_feedback',
                    'target_fps','applied_fps','peer_presented_total','rtt_queue_delay_ms','transport_queue_delay_ms',
                    'transport_lost_packets_total','transport_acked_packets_total','expired_in_flight_packets',
                    'delivery_bitrate_kbps','acked_bitrate_kbps','pacer_deadline_drops','reassembly_failures',
                    'fps_before','fps_after','budget_fps','media_budget_kbps','rtt_queue_ms','rtt_fresh','rtt_new',
                    'check_timeout','socket_rx_peer','pacing_bitrate_kbps','pacing_kbps','rate_revision','source_revision','trial_confirmed',
                    'trial_observed_ms','trial_sent_frames','trial_delivered_frames','trial_landed','transport_feedback_sample_id',
                    'in_flight_bytes','transport_loss_per_mille','feedback_age_ms','feedback_round_trip_us',
                    'feedback_id','sent_revision','feedback_revision','send_us','recv_us','ack_host_us','log_host_us',
                    'anchor_send_us','anchor_recv_us','queue_ms','raw_queue_ms','feedback_bound_ms','handoff_to_feedback_us',
                    'probe_phase','probe_packets_sent','probe_end_sequence','probe_feedback_generation',
                    'probe_stop','retry_remaining_ms','intermediate_retry','rtt_state',
                    'probe_ack_bytes','probe_delivery_kbps','probe_rate_valid','latest_ack_sequence',
                    'budget_probed','probe_generation','cadence_probe_kbps','buffered');
                    rollback = $_ -match '\btrial_rollback=(?!none\b)\w+'
                    rollback_reason = $reason.Groups[1].Value
                    control_protection = $_ -match '\bpacing_cap_reason=protect_control_path\b' }
            }
        })
        if (-not $linkFixture.WaitForExit(5000) -or $linkFixture.ExitCode -ne 0) {
            throw 'The scoped link policy did not complete. See the policy receipt.'
        }
        if ($Role -eq 'controller' -and (-not $receipt.presentation_trace -or $receipt.presentation_trace.overflow)) {
            throw 'Missing or incomplete Controller GUI presentation trace.'
        }
        $receipt.stage = 'link_observation_complete'
    } else {
        if ($Role -eq 'host') { $receipt.host_scenes = Get-HostSceneEvidence }
        $receipt.stage = 'loss_sampling_complete'
    }
} finally {
    if ($packetTraceJob) {
        try {
            $packetTrace = Receive-Job -Job $packetTraceJob -Wait -AutoRemoveJob -ErrorAction Stop
            $receipt.packet_trace_started = [bool]$packetTrace
            if ($packetTrace) {
                $receipt.qos_components = @(& pktmon list --all 2>$null | ForEach-Object {
                    if ($_ -match '^\s*(\d+)\s+.*(?:QoS Packet Scheduler|ms_pacer|psched)') { [int]$Matches[1] }
                })
            }
        } catch { $receipt.packet_trace_started = [bool]$packetTrace }
    }
    if ($traceJob) { Remove-Job -Job $traceJob -Force }
    if ($inputJob) { Remove-Job -Job $inputJob -Force }
    if (-not $receipt.Contains('loss')) { $receipt.loss = Get-LossCounters }
    if (($env:RTP_STUDY -eq '1' -or $rtpRecovery) -and $runtime) {
        $receipt.media_defaults = -not ($launch.Environment.ContainsKey('REDCLAW_RTP_VIDEO') -or
            $launch.Environment.ContainsKey('REDCLAW_SRTP_CONTROL_PRIORITY') -or
            $launch.Environment.ContainsKey('REDCLAW_PROTECTED_BACKPRESSURE'))
        $receipt.requested_rtp = if ($Baseline) {
            $env:REDCLAW_RTP_VIDEO -eq '1'
        } else {
            [bool](Get-RuntimeLines | Where-Object { $_ -match '\bvideo_track_requested=1\b' } | Select-Object -First 1)
        }
        if ($Role -eq 'host') {
            $receipt.priority_modes = @(Get-RuntimeLines | ForEach-Object {
                if ($_ -match '\bprotected_backpressure=0 srtp_control_priority=([01])\b') {
                    [int]$Matches[1]
                }
            } | Sort-Object -Unique)
        }
        # Only lengths and counts. Do not export SDP, addresses, identities or tags.
        $receipt.initial_records = @(Get-RuntimeLines | Where-Object {
            $_ -like "*Runtime DHT signal published role=$Role *" -and
                $_ -notmatch '\bphase=(connect-request|answer-ack)\b'
        } | Select-Object -First 12 | ForEach-Object {
            Read-NumericFields $_ @('generation','candidates','encrypted_blob_bytes')
        })
        # Counters remain cumulative when the Controller has already exited
        # and the persistent Host is idle. Keep teardown observations separate.
        $pathSamples = @(Get-RuntimeLines | ForEach-Object {
            if ($_ -match '\bvideo_track_active=([01])\s+media_fragments_sent=(\d+)\s+received=\d+\s+media_fragments_received=(\d+)' -and
                    ([long]$Matches[2] + [long]$Matches[3]) -gt 0) {
                $mode = [int]$Matches[1]
                $open = $_ -match '\bchannel_open=true media_channel_open=true control_channel_open=true\b'
                [pscustomobject]@{ mode = $mode; open = $open }
            }
        })
        $receipt.media_paths = @($pathSamples | Where-Object open | ForEach-Object mode | Sort-Object -Unique)
        $receipt.open_path_samples = @($pathSamples | Where-Object open).Count
        $receipt.closed_path_samples = @($pathSamples | Where-Object { -not $_.open }).Count
        $receipt.video_codecs = @(Get-RuntimeLines | ForEach-Object {
            if ($_ -match 'Runtime desktop video encoder started role=host codec=(h264|hevc)\b') { $Matches[1] }
        } | Sort-Object -Unique)
    }
    if ($runtime -and -not $runtime.HasExited) {
        $runtime.Kill($true)
        $runtime.WaitForExit()
    }
    if ($latch) { $latch.Dispose() }
    if ($scene -and -not $scene.HasExited) {
        $scene.Kill()
        $scene.WaitForExit()
    }
    if ($timeline) {
        $receipt.timeline = Export-PeerTimeline $timeline (Join-Path $evidence "timeline-$Role.bin")
    }
    if ($packetTrace) {
        try {
            Export-CapPacketTrace $packetTrace (Join-Path $evidence 'packet-stages.csv')
            $receipt.packet_trace_exported = $true
        } catch {
            $receipt.packet_trace_exported = $false
            $receipt.packet_trace_error_line = $_.InvocationInfo.ScriptLineNumber
        }
    }
    $receipt | ConvertTo-Json -Depth 9 | Set-Content -LiteralPath (Join-Path $evidence "$Role.json") -Encoding utf8
}
