[CmdletBinding()]
param(
    [Parameter(Mandatory)][Diagnostics.Process]$Controller,
    [Parameter(Mandatory)][string]$RuntimeLogs,
    [Parameter(Mandatory)][string]$EvidenceDirectory,
    [Threading.EventWaitHandle]$RtpLatch,
    [DateTimeOffset]$StreamingAt,
    [switch]$Weak
)

$ErrorActionPreference = 'Stop'
if ($Controller.HasExited -or -not (Test-Path -LiteralPath $RuntimeLogs -PathType Container)) {
    throw 'The Controller and its runtime logs must be available before exercising desktop scenarios.'
}
$debug = Join-Path $PSScriptRoot 'invoke-cross-lan-debug-control.ps1'
$debugPipe = 'RedClawDesktop.CloudDebug.v1'

function Invoke-TestWindow([string]$Action, [string]$OutputPath = '') {
    $arguments = @('-NoProfile','-ExecutionPolicy','Bypass','-File',
        (Join-Path $PSScriptRoot 'invoke-cloud-test-window.ps1'),'-ProcessId',$Controller.Id,'-Action',$Action)
    if ($OutputPath) { $arguments += @('-OutputPath', $OutputPath) }
    $answer = & powershell.exe @arguments
    if ($LASTEXITCODE -ne 0) { throw 'The owned Controller window action failed.' }
    $answer -eq 'True'
}

function Wait-BoardKey([string]$Key) {
    Add-Type -AssemblyName System.Drawing
    $path = Join-Path $EvidenceDirectory "board-$Key.png"
    $deadline = [DateTimeOffset]::UtcNow.AddSeconds(8)
    do {
        Start-Sleep -Milliseconds 350
        if (Invoke-TestWindow Capture $path) {
            $bitmap = [Drawing.Bitmap]::new($path)
            try {
                # The tile is centered horizontally, 16 of 290 board pixels
                # below the top registration markers. Check the expected color.
                $p = $bitmap.GetPixel([int]($bitmap.Width / 2), [int]($bitmap.Height * 16 / 290))
                if ($p.G -lt 100 -and (($Key -eq 'F23' -and $p.B -gt 160 -and $p.R -lt 100) -or
                    ($Key -eq 'F24' -and $p.R -gt 160 -and $p.B -lt 100))) {
                    return [DateTimeOffset]::UtcNow.ToString('o')
                }
            } finally { $bitmap.Dispose() }
        }
    } until ([DateTimeOffset]::UtcNow -ge $deadline)
    throw "Missing visible response to $Key on the remote board."
}

function Get-Debug([string]$Action, [hashtable]$Extra = @{}) {
    & $debug -Action $Action -Role controller -ControlName $debugPipe -TimeoutMs 2500 -Json @Extra |
        ConvertFrom-Json
}

function Get-ClientStatus {
    $status = Get-Debug 'status'
    if (-not $status.ok) { throw 'Controller status unavailable.' }
    $status
}

function Get-LogMatches([string]$Pattern) {
    @(Get-ChildItem -LiteralPath $RuntimeLogs -File -Filter '*.log*' |
        ForEach-Object { Get-Content -LiteralPath $_.FullName -Tail 6500 -ErrorAction SilentlyContinue } |
        Where-Object { $_ -match $Pattern })
}

function Test-SamePlayback($Before, $After) {
    $Before.status.runtime_pid -eq $After.status.runtime_pid -and
        $Before.status.ice_checks.peer_generation -eq $After.status.ice_checks.peer_generation -and
        $After.status.connected -and $After.status.phase -eq 'streaming'
}

$receipt = [ordered]@{
    transport = 'public_dht_ice'
    setup = 'await_debug_status'
    static_scene = [ordered]@{ measured = $false }
    pause_resume = [ordered]@{ passed_on_controller = $false }
    input_lease = [ordered]@{ passed_on_controller = $false; start_requests = 0 }
    display_switch = [ordered]@{ tested = $false }
}
function Invoke-PlaybackScenarios {
    try {
        $receipt.static_scene.checkpoint = 'capture_board'
        $before = Get-ClientStatus
        $start = [DateTimeOffset]::UtcNow
        $staticImage = Invoke-TestWindow Capture (Join-Path $EvidenceDirectory 'board-static.png')
        Start-Sleep -Seconds 16
        $after = Get-ClientStatus
        $receipt.static_scene = [ordered]@{
            measured = $true
            start_utc = $start.ToString('o')
            end_utc = [DateTimeOffset]::UtcNow.ToString('o')
            board_pixels_captured = $staticImage
            readable_text_requires_visual_review = $staticImage
            same_session = (Test-SamePlayback $initial $before) -and (Test-SamePlayback $initial $after)
            gui_presented_delta = $after.status.stream.gui_presented - $before.status.stream.gui_presented
        }
    } catch {
        $receipt.static_scene.error = $_.Exception.GetType().Name
    }

    try {
        $receipt.pause_resume.checkpoint = 'minimize'
        $before = Get-ClientStatus
        $pauseEvidenceStart = @(Get-LogMatches 'GUI playback pause telemetry .* paused=1 ').Count
        $pauseAt = [DateTimeOffset]::UtcNow
        if (-not (Invoke-TestWindow Minimize)) { throw 'Could not minimize the Controller window.' }
        try {
            Start-Sleep -Seconds 8
            $paused = Invoke-TestWindow IsMinimized
            $pauseEvidence = @(Get-LogMatches 'GUI playback pause telemetry .* paused=1 ').Count -gt $pauseEvidenceStart
            $during = Get-ClientStatus
        } finally {
            $restoreAt = [DateTimeOffset]::UtcNow
            $null = Invoke-TestWindow Restore
        }
        $receipt.pause_resume.checkpoint = 'await_recovery'
        $deadline = [DateTimeOffset]::UtcNow.AddSeconds(16)
        do {
            Start-Sleep -Milliseconds 450
            $after = Get-ClientStatus
            $newPresentation = $after.status.stream.gui_presented -gt $during.status.stream.gui_presented
            $displayableAck = $after.status.stream.decoder_recovery_displayable_acks_total -gt
                $before.status.stream.decoder_recovery_displayable_acks_total
        } until (($newPresentation -and $displayableAck) -or [DateTimeOffset]::UtcNow -ge $deadline)
        $restoredImage = Invoke-TestWindow Capture (Join-Path $EvidenceDirectory 'board-resumed.png')
        $same = (Test-SamePlayback $initial $before) -and (Test-SamePlayback $initial $during) -and
            (Test-SamePlayback $initial $after)
        $receipt.pause_resume = [ordered]@{
            passed_on_controller = $paused -and $pauseEvidence -and $newPresentation -and $displayableAck -and $same
            minimized = $paused
            minimize_utc = $pauseAt.ToString('o')
            restore_utc = $restoreAt.ToString('o')
            observed_utc = [DateTimeOffset]::UtcNow.ToString('o')
            decoder_pause_logged = $pauseEvidence
            gui_presentations_while_paused = $during.status.stream.gui_presented - $before.status.stream.gui_presented
            new_gui_presentations = $after.status.stream.gui_presented - $during.status.stream.gui_presented
            new_displayable_recovery_ack = $displayableAck
            same_session = $same
            board_pixels_captured_after_resume = $restoredImage
        }
    } catch {
        $receipt.pause_resume.error = $_.Exception.GetType().Name
    }

}

function Get-SteadyMicroseconds {
    [long]([Diagnostics.Stopwatch]::GetTimestamp() * 1000000.0 / [Diagnostics.Stopwatch]::Frequency)
}

function Invoke-WeakKeyStream {
    if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or -not $RtpLatch) {
        throw 'The weak-link fixture requires an isolated, latched runner.'
    }
    $receipt.input_lease.checkpoint = 'weak_key_stream'
    while ([DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(13)) { Start-Sleep -Milliseconds 150 }
    $path = Join-Path $RuntimeLogs 'board-counters.txt'
    $options = [Diagnostics.ProcessStartInfo]::new('powershell.exe')
    $options.UseShellExecute = $false
    $options.CreateNoWindow = $true
    foreach ($item in @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',
        (Join-Path $PSScriptRoot 'invoke-cloud-test-window.ps1'),'-ProcessId',$Controller.Id,
        '-Action','ObserveKeys','-OutputPath',$path)) {
        $options.ArgumentList.Add([string]$item)
    }
    $observer = [Diagnostics.Process]::Start($options)
    $samples = [Collections.Generic.List[object]]::new()
    try {
        while ([DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(26)) { Start-Sleep -Milliseconds 100 }
        $due = Get-SteadyMicroseconds
        $start = $due
        $armed = $false
        while ($due -lt $start + 77000000) {
            $delay = $due - (Get-SteadyMicroseconds)
            if ($delay -gt 0) { Start-Sleep -Milliseconds ([int][Math]::Ceiling($delay / 1000)) }
            if (-not $armed -and $due -ge $start + 5000000) {
                if (-not $RtpLatch.Set()) { throw 'RTP latch unavailable.' }
                $armed = $true
            }
            # One outstanding debug request at a time. Never replay a delayed
            # press or issue a second Start, even if the Controller rejects it.
            $slot = $samples.Count % 10
            $keyArgs = @{ ScanCode = 100 + $slot; VirtualKey = 124 + $slot }
            $row = [ordered]@{ key = 'F' + (13 + $slot); submitted = $false }
            $samples.Add($row)
            $row.request_utc = [DateTimeOffset]::UtcNow.ToString('o')
            $row.request_us = Get-SteadyMicroseconds
            try {
                $reply = Get-Debug 'remote_input_key_press' $keyArgs
                $row.submitted = [bool]$reply.ok
                if (-not $reply.ok) {
                    $state = (Get-ClientStatus).result.remote_input
                    $row.active = [bool]$state.active
                    $row.forwarding = [bool]$state.input_forwarding
                    $row.keyboard_target = [bool]$state.keyboard_target_active
                }
            } catch {
                $row.transport_error = $true
            }
            $due = [Math]::Max([long]($due + 80000), [long](Get-SteadyMicroseconds))
        }
    } finally {
        $null = $RtpLatch.Reset()
        $receipt.presses = $samples.ToArray()
    }
    $receipt.same_session = Test-SamePlayback $initial (Get-ClientStatus)
    $receipt.observer_completed = $observer.WaitForExit(18000) -and $observer.ExitCode -eq 0
    $receipt.visible = @(Get-Content -LiteralPath $path -ErrorAction SilentlyContinue | ForEach-Object {
        if ($_ -match '^(\d{1,4}) (\d+)$') { [ordered]@{ count = [int]$Matches[1]; us = [long]$Matches[2] } }
    })
    while ([DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(114)) { Start-Sleep -Milliseconds 150 }
    $post = Get-Debug 'remote_input_key_press' @{ ScanCode = 110; VirtualKey = 134 }
    if (-not $post.ok) { throw 'Post-loss key rejected.' }
    $receipt.post_fault_tile = Wait-BoardKey 'F23'
}

function Invoke-RtpKeyChecks {
    $receipt.faults = @()
    $receipt.input_lease.checkpoint = 'rtp_faults'
    while ([DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(29)) { Start-Sleep -Milliseconds 200 }
    if (-not $RtpLatch.Set()) { throw 'Unable to arm the native RTP fixture.' }
    $pattern = 'Runtime QA RTP fault=(reorder|loss) frame_id=(\d+) steady_us=(\d+)'
    $seen = 0L
    while ($receipt.faults.Count -lt 6 -and [DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(66)) {
        Start-Sleep -Milliseconds 200
        $pending = @(Get-ChildItem -LiteralPath $RuntimeLogs -File -Filter '*.log*' |
            Select-String -Pattern $pattern -ErrorAction SilentlyContinue |
            ForEach-Object {
                $groups = $_.Matches[0].Groups
                if ([long]$groups[3].Value -gt $seen) {
                    [ordered]@{ kind = $groups[1].Value; frame = [long]$groups[2].Value; fault_us = [long]$groups[3].Value }
                }
            } | Sort-Object { $_.fault_us })
        if (-not $pending.Count) { continue }
        $item = $pending[0]
        $seen = $item.fault_us
        $receipt.faults += $item
        # Let playback advance first. The offline check compares the exact GUI
        # draw and request clocks and rejects a key issued before recovery.
        Start-Sleep -Milliseconds 550
        $state = Get-ClientStatus
        $item.same_session = Test-SamePlayback $initial $state
        $item.key = if ($receipt.faults.Count % 2) { 'F24' } else { 'F23' }
        $params = if ($item.key -eq 'F24') { @{ ScanCode = 118; VirtualKey = 135 } }
            else { @{ ScanCode = 110; VirtualKey = 134 } }
        $item.request_us = Get-SteadyMicroseconds
        $item.request_utc = [DateTimeOffset]::UtcNow.ToString('o')
        $reply = Get-Debug 'remote_input_key_press' $params
        $item.submitted = [bool]$reply.ok
        $remote = $reply.result.remote_input
        if (-not $remote) { $remote = (Get-ClientStatus).result.remote_input }
        $item.active = [bool]$remote.active
        $item.forwarding = [bool]$remote.input_forwarding
        $item.keyboard_target = [bool]$remote.keyboard_target_active
        if ($remote.local_suspension_reason -match '^[a-z_]{1,48}$') {
            $item.suspension = $remote.local_suspension_reason
        }
    }
    $null = $RtpLatch.Reset()
    if ($receipt.faults.Count -ne 6) { throw 'Incomplete RTP fault sequence.' }
    while ([DateTimeOffset]::UtcNow -lt $StreamingAt.AddSeconds(75)) { Start-Sleep -Milliseconds 200 }
    $receipt.post_fault_tile = Wait-BoardKey 'F23'
}

try {
    $initial = Get-ClientStatus
    if (-not $initial.status.stream.gui_presented -or $initial.status.stream.synthetic) {
        throw 'No real Controller presentations at the start of the field tests.'
    }
    $receipt.setup = 'streaming'
    $receipt.generation = $initial.status.ice_checks.peer_generation
    if (-not $RtpLatch) { Invoke-PlaybackScenarios }

    try {
        $null = Invoke-TestWindow Activate
        $receipt.input_lease.start_requests++
        $receipt.input_lease.checkpoint = 'initial_start'
        $start = Get-Debug 'remote_control_start'
        if (-not $start.ok -or -not $start.result.remote_input.active) {
            $receipt.input_lease.start_error = $start.error_code
            $receipt.input_lease.host_state = $start.result.remote_input.state
            $receipt.input_lease.host_reason = $start.result.remote_input.reason
            throw 'Input Start did not activate.'
        }
        $click = Get-Debug 'remote_input_mouse_click' @{ NormalizedX = 32768; NormalizedY = 32768 }
        if (-not $click.ok) { throw 'Could not focus the owned Host test board.' }
        $before = Get-ClientStatus
        $receipt.input_lease.checkpoint = 'baseline_key'
        $firstAt = [DateTimeOffset]::UtcNow
        $first = Get-Debug 'remote_input_key_press' @{ ScanCode = 110; VirtualKey = 134 }
        if (-not $first.ok) { throw 'Controller did not submit the first test key.' }
        $receipt.input_lease.checkpoint = 'visible_baseline_key'
        $blue = Wait-BoardKey 'F23'
        $receipt.input_lease.visible_F23_utc = $blue
        if ($Weak) { Invoke-WeakKeyStream }
        elseif ($RtpLatch) { Invoke-RtpKeyChecks }
        $pauseStart = @(Get-LogMatches 'Remote input status state=paused reason=lease_expired ').Count
        $recoveredStart = @(Get-LogMatches 'Remote input recovered without a new user request').Count
        $receipt.input_lease.checkpoint = 'hold_renewals'
        $holdAt = [DateTimeOffset]::UtcNow
        $null = Invoke-TestWindow LeaseHold
        $releaseAt = [DateTimeOffset]::UtcNow
        $deadline = $releaseAt.AddSeconds(12)
        do {
            Start-Sleep -Milliseconds 400
            $state = Get-ClientStatus
            $automatic = @(Get-LogMatches 'Remote input recovered without a new user request').Count -gt $recoveredStart
        } until (($automatic -and $state.result.remote_input.active) -or [DateTimeOffset]::UtcNow -ge $deadline)
        $expired = @(Get-LogMatches 'Remote input status state=paused reason=lease_expired ').Count -gt $pauseStart
        $receipt.input_lease.checkpoint = 'recovery_key'
        $secondAt = [DateTimeOffset]::UtcNow
        $second = if ($state.result.remote_input.active) {
            Get-Debug 'remote_input_key_press' @{ ScanCode = 118; VirtualKey = 135 }
        }
        $receipt.input_lease.checkpoint = 'visible_recovered_key'
        if (-not $second.ok) { throw 'Recovery input was not submitted.' }
        $red = Wait-BoardKey 'F24'
        $same = (Test-SamePlayback $initial $before) -and (Test-SamePlayback $initial (Get-ClientStatus))
        $receipt.input_lease = [ordered]@{
            passed_on_controller = $expired -and $automatic -and $second.ok -and $same
            start_requests = $receipt.input_lease.start_requests
            lease_expired_received = $expired
            automatic_resume_logged = $automatic
            same_session = $same
            baseline_F23_utc = $firstAt.ToString('o')
            hold_utc = $holdAt.ToString('o')
            release_utc = $releaseAt.ToString('o')
            recovery_F24_utc = $secondAt.ToString('o')
            recovery_key_submitted = [bool]$second.ok
            visible_F23_utc = $blue
            visible_F24_utc = $red
        }
    } catch {
        $receipt.input_lease.error = $_.Exception.GetType().Name
        $receipt.input_lease.error_line = $_.InvocationInfo.ScriptLineNumber
    }
} finally {
    $receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $EvidenceDirectory 'scenes.json') -Encoding utf8
}

if (-not $receipt.input_lease.passed_on_controller -or
    (-not $RtpLatch -and -not ($receipt.static_scene.measured -and $receipt.static_scene.board_pixels_captured -and
          $receipt.static_scene.same_session -and $receipt.pause_resume.passed_on_controller))) {
    throw 'At least one Controller scenario condition did not pass. See scenes.json.'
}
