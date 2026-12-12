[CmdletBinding()]
param(
    [Parameter(Mandatory)][Diagnostics.Process]$Controller,
    [Parameter(Mandatory)][string]$RuntimeLogs,
    [Parameter(Mandatory)][string]$EvidenceDirectory
)

$ErrorActionPreference = 'Stop'
$workspace = Join-Path $PSScriptRoot 'invoke-workspace-control.ps1'
$debug = Join-Path $PSScriptRoot 'invoke-cross-lan-debug-control.ps1'
$workspacePipe = 'RedClawDesktop.CloudWorkspace.v1'
$debugPipe = 'RedClawDesktop.CloudDebug.v1'
function Invoke-TestWindow([string]$Action, [string]$OutputPath = '') {
    $arguments = @('-NoProfile','-ExecutionPolicy','Bypass','-File',
        (Join-Path $PSScriptRoot 'invoke-cloud-test-window.ps1'),'-ProcessId',$Controller.Id,'-Action',$Action)
    if ($OutputPath) { $arguments += @('-OutputPath', $OutputPath) }
    $answer = & powershell.exe @arguments
    if ($LASTEXITCODE -ne 0) { throw 'The owned Controller window action failed.' }
    $answer -eq 'True'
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

function Invoke-HostTestCommand([string]$Command) {
    $operation = & $workspace -PipeName $workspacePipe -Operation terminal.exec -Parameters @{ command = $Command } -WaitSeconds 12
    if ($operation.state -ne 'succeeded' -or -not $operation.powershell_success) {
        throw 'The Host test command did not complete.'
    }
    $matched = & $workspace -PipeName $workspacePipe -Operation operation.result -Parameters @{ operation_id = $operation.operation_id }
    if (-not $matched.ok) { throw 'The Host test receipt was unavailable.' }
    $matched.output
}

function Set-BoardMode([ValidateSet('static','input')][string]$Mode) {
    $command = @'
Set-Content -LiteralPath (Join-Path $env:RUNNER_TEMP 'redclaw-cloud-peer/mode.txt') -Value '__MODE__' -Encoding ascii
'@
    $null = Invoke-HostTestCommand ($command.Replace('__MODE__', $Mode))
}

function Get-HostBoard {
    $command = @'
$dir = Join-Path $env:RUNNER_TEMP 'redclaw-cloud-peer'
$status = Get-Content -LiteralPath (Join-Path $dir 'runtime/status.json') -Raw | ConvertFrom-Json
$board = Get-Content -LiteralPath (Join-Path $dir 'fixture-state.json') -Raw | ConvertFrom-Json
$lines = @(Get-ChildItem -LiteralPath (Join-Path $dir 'runtime') -Filter '*.log*' -File |
    ForEach-Object { Get-Content -LiteralPath $_.FullName -Tail 4500 -ErrorAction SilentlyContinue } | Sort-Object)
$adaptation = $lines | Where-Object { $_ -like '*Runtime stream adaptation stats role=host *' } | Select-Object -Last 1
$fps = [regex]::Match([string]$adaptation, '\bapplied_fps=(\d+)')
$keyPath = Join-Path $dir 'fixture-input.log'
$keyCount = if (Test-Path -LiteralPath $keyPath) {
    @(Get-Content -LiteralPath $keyPath | Where-Object { $_ -match '\bF24_up\b' }).Count
} else { 0 }
@{
    phase = $status.phase
    generation = $status.ice_checks.peer_generation
    runtime_pid = $status.runtime_pid
    transmitted = $status.stream.transmitted
    synthetic = $status.stream.synthetic
    displays = $board.displays
    mode = $board.mode
    static_paints = $board.static_paints
    applied_fps = if ($fps.Success) { [int]$fps.Groups[1].Value }
    quality_refreshes = @($lines | Where-Object { $_ -match 'Runtime static still refresh source_revision=' }).Count
    resume_requests = @($lines | Where-Object { $_ -match 'keyframe request accepted reason=presentation_resumed' }).Count
    input_key_ups = $keyCount
} | ConvertTo-Json -Compress
'@
    Invoke-HostTestCommand $command | ConvertFrom-Json
}

function Test-SamePlayback($Before, $After) {
    $Before.status.runtime_pid -eq $After.status.runtime_pid -and
        $Before.status.ice_checks.peer_generation -eq $After.status.ice_checks.peer_generation -and
        $After.status.connected -and $After.status.phase -eq 'streaming'
}

$receipt = [ordered]@{
    transport = 'public_dht_ice'
    setup = 'await_workspace'
    static_scene = [ordered]@{ measured = $false }
    pause_resume = [ordered]@{ passed = $false }
    input_lease = [ordered]@{ passed = $false; start_requests = 0 }
    display_switch = [ordered]@{ tested = $false }
}
try {
    $open = & $workspace -PipeName $workspacePipe -Operation terminal.open -WaitSeconds 12
    if ($open.state -ne 'succeeded') { throw 'The connected terminal did not open.' }
    $initial = Get-ClientStatus
    $board = Get-HostBoard
    $receipt.host_display_count = $board.displays
    $receipt.display_switch.reason = if ($board.displays -lt 2) { 'host_has_one_display' } else { 'fixture_does_not_drive_navigation' }
    if (-not $initial.status.stream.gui_presented -or $initial.status.stream.synthetic) {
        throw 'No real Controller presentations at the start of the field tests.'
    }
    $Controller.Refresh()
    $window = $Controller.MainWindowHandle
    if ($window -eq [IntPtr]::Zero) { throw 'Controller has no visible main window.' }
    $receipt.setup = 'streaming'

    try {
        $receipt.static_scene.checkpoint = 'set_static'
        Set-BoardMode static
        Start-Sleep -Seconds 9
        $before = Get-HostBoard
        $beforeGui = Get-ClientStatus
        $receipt.static_scene.checkpoint = 'capture_board'
        $staticImage = Invoke-TestWindow Capture (Join-Path $EvidenceDirectory 'board-static.png')
        Start-Sleep -Seconds 16
        $after = Get-HostBoard
        $afterGui = Get-ClientStatus
        $receipt.static_scene = [ordered]@{
            measured = ($before.mode -eq 'static' -and $after.mode -eq 'static')
            board_pixels_captured = $staticImage
            readable_text_requires_visual_review = $staticImage
            same_session = Test-SamePlayback $beforeGui $afterGui
            host_sent_delta = [long]$after.transmitted - [long]$before.transmitted
            host_quality_refresh_delta = $after.quality_refreshes - $before.quality_refreshes
            applied_fps_before = $before.applied_fps
            applied_fps_after = $after.applied_fps
            settled_without_periodic_refresh = ($after.transmitted - $before.transmitted -le 1 -and
                $after.quality_refreshes - $before.quality_refreshes -le 1)
        }
    } catch {
        $receipt.static_scene.error = $_.Exception.GetType().Name
    }

    try {
        $receipt.pause_resume.checkpoint = 'minimize'
        $before = Get-HostBoard
        $beforeGui = Get-ClientStatus
        $pauseEvidenceStart = @(Get-LogMatches 'GUI playback pause telemetry .* paused=1 ').Count
        if (-not (Invoke-TestWindow Minimize)) {
            throw 'Could not minimize the Controller window.'
        }
        try {
            Start-Sleep -Seconds 8
            $paused = Invoke-TestWindow IsMinimized
            $pauseEvidence = @(Get-LogMatches 'GUI playback pause telemetry .* paused=1 ').Count -gt $pauseEvidenceStart
            $duringGui = Get-ClientStatus
        } finally {
            $null = Invoke-TestWindow Restore
        }
        $receipt.pause_resume.checkpoint = 'await_recovery'
        $deadline = [DateTimeOffset]::UtcNow.AddSeconds(16)
        do {
            Start-Sleep -Milliseconds 450
            $afterGui = Get-ClientStatus
            $newPresentation = $afterGui.status.stream.gui_presented -gt $duringGui.status.stream.gui_presented
            $displayableAck = $afterGui.status.stream.decoder_recovery_displayable_acks_total -gt
                $beforeGui.status.stream.decoder_recovery_displayable_acks_total
        } until (($newPresentation -and $displayableAck) -or [DateTimeOffset]::UtcNow -ge $deadline)
        $after = Get-HostBoard
        $restoredImage = Invoke-TestWindow Capture (Join-Path $EvidenceDirectory 'board-resumed.png')
        $stillSource = $before.mode -eq 'static' -and $after.mode -eq 'static' -and $before.static_paints -eq $after.static_paints
        $same = Test-SamePlayback $beforeGui $afterGui
        $receipt.pause_resume = [ordered]@{
            passed = $paused -and $pauseEvidence -and $newPresentation -and $displayableAck -and $stillSource -and $same
            minimized = $paused
            decoder_pause_logged = $pauseEvidence
            new_gui_presentations = $afterGui.status.stream.gui_presented - $duringGui.status.stream.gui_presented
            new_displayable_recovery_ack = $displayableAck
            static_board_unchanged = $stillSource
            host_resume_requests_delta = $after.resume_requests - $before.resume_requests
            same_session = $same
            board_pixels_captured_after_resume = $restoredImage
        }
    } catch {
        $receipt.pause_resume.error = $_.Exception.GetType().Name
    }

    try {
        $receipt.input_lease.checkpoint = 'activate_host_board'
        Set-BoardMode input
        $null = Invoke-TestWindow Activate
        $receipt.input_lease.start_requests++
        $receipt.input_lease.checkpoint = 'initial_start'
        $start = Get-Debug 'remote_control_start'
        if (-not $start.ok -or -not $start.result.remote_input.active) { throw 'Input Start did not activate.' }
        $click = Get-Debug 'remote_input_mouse_click' @{ NormalizedX = 32768; NormalizedY = 32768 }
        if (-not $click.ok) { throw 'Could not focus the owned Host test board.' }
        $key = @{ ScanCode = 118; VirtualKey = 135 }
        $receipt.input_lease.checkpoint = 'baseline_key'
        $hostBefore = Get-HostBoard
        $beforeGui = Get-ClientStatus
        $first = Get-Debug 'remote_input_key_press' $key
        Start-Sleep -Milliseconds 700
        $primed = Get-HostBoard
        if (-not $first.ok -or $primed.input_key_ups -ne $hostBefore.input_key_ups + 1) {
            throw 'The first test key did not reach the Host board.'
        }
        $pauseStart = @(Get-LogMatches 'Remote input status state=paused reason=lease_expired ').Count
        $recoveredStart = @(Get-LogMatches 'Remote input recovered without a new user request').Count
        $receipt.input_lease.checkpoint = 'hold_renewals'
        $null = Invoke-TestWindow LeaseHold
        $deadline = [DateTimeOffset]::UtcNow.AddSeconds(12)
        do {
            Start-Sleep -Milliseconds 400
            $state = Get-ClientStatus
            $automatic = @(Get-LogMatches 'Remote input recovered without a new user request').Count -gt $recoveredStart
        } until (($automatic -and $state.result.remote_input.active) -or [DateTimeOffset]::UtcNow -ge $deadline)
        $expired = @(Get-LogMatches 'Remote input status state=paused reason=lease_expired ').Count -gt $pauseStart
        $receipt.input_lease.checkpoint = 'recovery_key'
        $hostBetween = Get-HostBoard
        $second = Get-Debug 'remote_input_key_press' $key
        Start-Sleep -Milliseconds 700
        $hostAfter = Get-HostBoard
        $same = (Test-SamePlayback $beforeGui $state) -and
            $hostBefore.runtime_pid -eq $hostAfter.runtime_pid -and $hostBefore.generation -eq $hostAfter.generation
        $quietDuringPause = $hostBetween.input_key_ups -eq $primed.input_key_ups
        $deliveredAfter = $second.ok -and $hostAfter.input_key_ups -eq $hostBetween.input_key_ups + 1
        $receipt.input_lease = [ordered]@{
            passed = $expired -and $automatic -and $quietDuringPause -and $deliveredAfter -and $same
            start_requests = $receipt.input_lease.start_requests
            lease_expired_received = $expired
            automatic_resume_logged = $automatic
            same_session = $same
            host_key_ups_before_start_of_pause = $primed.input_key_ups
            host_key_ups_before_sending_after_pause = $hostBetween.input_key_ups
            host_key_ups_after_recovery = $hostAfter.input_key_ups
            post_recovery_key_applied = $deliveredAfter
        }
    } catch {
        $receipt.input_lease.error = $_.Exception.GetType().Name
    }
} finally {
    $receipt | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $EvidenceDirectory 'scenes.json') -Encoding utf8
    if ($receipt.setup -eq 'streaming') {
        $finished = @'
New-Item -ItemType File -Path (Join-Path $env:RUNNER_TEMP 'redclaw-cloud-peer/finished.request') -Force | Out-Null
'@
        try { $null = Invoke-HostTestCommand $finished } catch { }
    }
}

if (-not ($receipt.static_scene.measured -and $receipt.static_scene.board_pixels_captured -and
          $receipt.static_scene.same_session -and $receipt.static_scene.settled_without_periodic_refresh -and
          $receipt.pause_resume.passed -and $receipt.input_lease.passed)) {
    throw 'At least one of the desktop scenario conditions did not pass. See scenes.json.'
}
