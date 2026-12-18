[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('host','controller')][string]$Role,
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][int]$WorkerId,
    [Parameter(Mandatory)][string]$EvidencePath,
    [Parameter(Mandatory)][ValidateRange(1024,65535)][int]$LocalPort,
    [switch]$InjectExternalLoss,
    [switch]$Varying,
    [ValidateSet(840,1000,1100)][int]$ReferenceKbps
)

$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Run this link fixture on a disposable GitHub-hosted Windows runner.'
}
$identity = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
$receipt = [ordered]@{ role = $Role; local_udp_port = $LocalPort; complete = $false; removed = $false; events = @() }
$policy = 'RedClawLink-' + [guid]::NewGuid().ToString('N')
$oneFps = $null
if ($Role -eq 'host' -and $env:REDCLAW_QA_DESKTOP_LATCH) {
    $oneFps = [Threading.EventWaitHandle]::OpenExisting($env:REDCLAW_QA_DESKTOP_LATCH)
}
function Add-LinkChange([string]$Stage, [long]$BitsPerSecond = 0) {
    $receipt.events += [ordered]@{
        steady_us = [long]([Diagnostics.Stopwatch]::GetTimestamp() * 1000000.0 / [Diagnostics.Stopwatch]::Frequency)
        utc = [DateTimeOffset]::UtcNow.ToString('o')
        stage = $Stage
        bits_per_second = $BitsPerSecond
    }
}

try {
    if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Runner must have a Windows administrator token for the scoped test policies.'
    }
    Start-Sleep -Seconds 22
    $program = (Resolve-Path -LiteralPath $Executable).Path
    $worker = Get-Process -Id $WorkerId
    $bound = @(Get-NetUDPEndpoint -LocalPort $LocalPort -ErrorAction SilentlyContinue)
    if ($worker.Path -ne $program -or -not $bound -or ($bound | Where-Object OwningProcess -ne $WorkerId)) {
        throw 'The intended desktop worker does not own the scoped UDP endpoint.'
    }
    $receipt.matching_udp_endpoint = $true
    if ($Role -eq 'host') {
        # Keep the same baseline length when running the cap without a loss burst.
        Start-Sleep -Seconds 32
        $filters = @{
            Name = $policy
            PolicyStore = 'ActiveStore'
            AppPathNameMatchCondition = $program
            IPProtocolMatchCondition = 'UDP'
            IPSrcPortMatchCondition = $LocalPort
        }
        $rates = @(630784,262144)
        $durationSeconds = @(22,46)
        if ($Varying) {
            $rates = @(1100000,840000,1000000)
            $durationSeconds = @(22,22,22)
        } elseif ($ReferenceKbps) {
            $rates = @($ReferenceKbps * 1000)
            $durationSeconds = @(66)
        }
        New-NetQosPolicy @filters -ThrottleRateActionBitsPerSecond $rates[0] | Out-Null
        for ($index = 0; $index -lt $rates.Count; $index++) {
            $rate = $rates[$index]
            if ($index -gt 0) {
                Set-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ThrottleRateActionBitsPerSecond $rate -Confirm:$false
            }
            $current = Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore
            if ([long]$current.ThrottleRate -ne $rate) { throw 'QoS readback differs from the requested cap.' }
            Add-LinkChange 'cap_active' $rate
            if ($oneFps -and $rate -eq 262144) {
                # Diagnostic only. Keep the whole original 46 s segment and
                # establish the low encoder target for its last 20 s.
                Start-Sleep -Seconds ($durationSeconds[$index] - 20)
                if (-not $oneFps.Set()) { throw 'Unable to arm recovery fixture.' }
                $receipt.one_fps_set = [DateTimeOffset]::UtcNow.ToString('o')
                Start-Sleep -Seconds 20
            } else {
                Start-Sleep -Seconds $durationSeconds[$index]
            }
        }
        Remove-NetQosPolicy -Name $policy -PolicyStore ActiveStore -Confirm:$false
        Add-LinkChange 'cap_released'
        if ($oneFps) {
            if (-not $oneFps.Reset()) { throw 'Unable to release recovery fixture.' }
            $receipt.one_fps_reset = [DateTimeOffset]::UtcNow.ToString('o')
        }
    } elseif ($InjectExternalLoss) {
        $dropExe = Join-Path $env:RUNNER_TEMP 'redclaw-fixture-link-drop.exe'
        $dropObj = Join-Path $env:RUNNER_TEMP 'redclaw-fixture-link-drop.obj'
        & cl.exe /nologo /std:c++20 /EHsc /W4 (Join-Path $PSScriptRoot 'cloud-link-wfp-drop.cpp') `
            "/Fo$dropObj" "/Fe$dropExe" fwpuclnt.lib *> $null
        if ($LASTEXITCODE -ne 0) { throw 'The Windows Filtering Platform fixture did not compile.' }
        Start-Sleep -Seconds 12
        if ($LocalPort -ne 55000) { throw 'The packet filter is fixed to this fixture UDP port.' }
        $result = & $dropExe
        if ($LASTEXITCODE -ne 0) { throw 'The scoped Windows Filtering Platform fixture did not complete.' }
        $drop = $result | ConvertFrom-Json
        $receipt.events = @(
            [ordered]@{ utc = [DateTimeOffset]::FromUnixTimeMilliseconds($drop.active_ms).ToString('o'); stage = 'loss_window_active' },
            [ordered]@{ utc = [DateTimeOffset]::FromUnixTimeMilliseconds($drop.released_ms).ToString('o'); stage = 'loss_window_released' })
        $receipt.dropped_packets = $drop.dropped_packets
        $receipt.removed = $true
    } else {
        $receipt.removed = $true
    }
    $receipt.complete = $true
} catch {
    $receipt.failure_type = $_.Exception.GetType().Name
    $receipt.failure_id = ($_.FullyQualifiedErrorId -split ',')[0]
    throw
} finally {
    if ($oneFps) {
        $null = $oneFps.Reset()
        $oneFps.Dispose()
    }
    if ($Role -eq 'host') {
        $remaining = Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ErrorAction SilentlyContinue
        if ($remaining) { Remove-NetQosPolicy -Name $policy -PolicyStore ActiveStore -Confirm:$false }
        $receipt.removed = -not (Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
    }
    $receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $EvidencePath -Encoding UTF8
}
