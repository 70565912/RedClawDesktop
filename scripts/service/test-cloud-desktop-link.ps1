[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('host','controller')][string]$Role,
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][int]$WorkerId,
    [Parameter(Mandatory)][string]$EvidencePath,
    [Parameter(Mandatory)][ValidateRange(1024,65535)][int]$LocalPort
)

$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Run this link fixture on a disposable GitHub-hosted Windows runner.'
}
$identity = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
$receipt = [ordered]@{ role = $Role; local_udp_port = $LocalPort; complete = $false; removed = $false; events = @() }
$policy = 'RedClawLink-' + [guid]::NewGuid().ToString('N')
function Record-Change([string]$Stage, [long]$BitsPerSecond = 0) {
    $receipt.events += [ordered]@{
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
    $bound = Get-NetUDPEndpoint -LocalPort $LocalPort -OwningProcess $WorkerId -ErrorAction SilentlyContinue
    if ($worker.Path -ne $program -or -not $bound) {
        throw 'The intended desktop worker does not own the scoped UDP endpoint.'
    }
    $receipt.matching_udp_endpoint = $true
    if ($Role -eq 'host') {
        # The Controller injects the loss burst during the uncapped baseline.
        Start-Sleep -Seconds 32
        $filters = @{
            Name = $policy
            PolicyStore = 'ActiveStore'
            AppPathNameMatchCondition = $program
            IPProtocolMatchCondition = 'UDP'
            IPSrcPortMatchCondition = $LocalPort
        }
        $rates = @(1100000,840000,1000000)
        New-NetQosPolicy @filters -ThrottleRateActionBitsPerSecond $rates[0] | Out-Null
        for ($index = 0; $index -lt $rates.Count; $index++) {
            $rate = $rates[$index]
            if ($index -gt 0) {
                Set-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ThrottleRateActionBitsPerSecond $rate -Confirm:$false
            }
            $current = Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore
            if ([long]$current.ThrottleRate -ne $rate) { throw 'QoS readback differs from the requested cap.' }
            Record-Change 'cap_active' $rate
            Start-Sleep -Seconds 22
        }
        Remove-NetQosPolicy -Name $policy -PolicyStore ActiveStore -Confirm:$false
        Record-Change 'cap_released'
    } else {
        Start-Sleep -Seconds 12
        New-NetFirewallRule -Name $policy -DisplayName $policy -Direction Inbound -Action Block `
            -Program $program -Protocol UDP -LocalPort $LocalPort -Enabled False | Out-Null
        Enable-NetFirewallRule -Name $policy
        Record-Change 'loss_window_active'
        Start-Sleep -Milliseconds 600
        Disable-NetFirewallRule -Name $policy
        Record-Change 'loss_window_released'
    }
    $receipt.complete = $true
} catch {
    $receipt.failure_type = $_.Exception.GetType().Name
    $receipt.failure_id = ($_.FullyQualifiedErrorId -split ',')[0]
    throw
} finally {
    if ($Role -eq 'host') {
        $remaining = Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ErrorAction SilentlyContinue
        if ($remaining) { Remove-NetQosPolicy -Name $policy -PolicyStore ActiveStore -Confirm:$false }
        $receipt.removed = -not (Get-NetQosPolicy -Name $policy -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
    } else {
        $remaining = Get-NetFirewallRule -Name $policy -ErrorAction SilentlyContinue
        if ($remaining) { Remove-NetFirewallRule -Name $policy }
        $receipt.removed = -not (Get-NetFirewallRule -Name $policy -ErrorAction SilentlyContinue)
    }
    $receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $EvidencePath -Encoding UTF8
}
