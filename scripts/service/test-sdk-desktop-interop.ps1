#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$CandidateExe,
    [Parameter(Mandatory)][string]$PreviousExe,
    [string]$ReportRoot = 'build/reports/sdk-desktop-interop',
    [ValidateRange(1,65534)][int]$FirstUdpPort = 43287,
    [ValidateRange(30,300)][int]$TimeoutSeconds = 60
)
$ErrorActionPreference = 'Stop'
$candidate = (Resolve-Path -LiteralPath $CandidateExe).Path
$previous = (Resolve-Path -LiteralPath $PreviousExe).Path
$run = Join-Path ([IO.Path]::GetFullPath($ReportRoot)) ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run | Out-Null
$credentialScript = Join-Path $PSScriptRoot 'new-connection-credential.ps1'
$password = ConvertTo-SecureString ([guid]::NewGuid().ToString('N')) -AsPlainText -Force
$results = @()
function Start-TestPeer([string]$Exe, [string]$Role, [string]$CaseDir) {
    $dir = Join-Path $CaseDir $Role
    New-Item -ItemType Directory -Path $dir | Out-Null
    $signal = Join-Path $CaseDir 'signal'
    $credential = Join-Path $run "$Role.dpapi"
    $port = if ($Role -eq 'host') { $FirstUdpPort } else { $FirstUdpPort + 1 }
    $video = if ($Role -eq 'host') { '--stream-require-capture' } else { '--desktop-video' }
    $arguments = @('--cli','--role',$Role,'--signal-transport','file','--signal-dir',('"{0}"' -f $signal),
        '--network-bind-address','127.0.0.1','--ice-udp-port',$port,'--signal-timeout-seconds',$TimeoutSeconds,
        '--run-seconds',($TimeoutSeconds+10),'--log-dir',('"{0}"' -f $dir),
        '--connection-credential-file',('"{0}"' -f $credential),$video)
    Start-Process -FilePath $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList $arguments -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $dir 'stdout.txt') -RedirectStandardError (Join-Path $dir 'stderr.txt')
}
try {
    foreach ($role in 'host','controller') {
        & $credentialScript -Role $role -Password $password -OutputPath (Join-Path $run "$role.dpapi") | Out-Null
    }
    foreach ($case in 'candidate-host','candidate-controller','both-candidates') {
        $dir = Join-Path $run $case
        New-Item -ItemType Directory -Path (Join-Path $dir 'signal') -Force | Out-Null
        $hostExe = if ($case -eq 'candidate-controller') { $previous } else { $candidate }
        $clientExe = if ($case -eq 'candidate-host') { $previous } else { $candidate }
        $owned = @()
        try {
            $owned += Start-TestPeer $hostExe host $dir
            $owned += Start-TestPeer $clientExe controller $dir
            $until = [datetime]::UtcNow.AddSeconds($TimeoutSeconds)
            do {
                Start-Sleep -Milliseconds 500
                $hostLog = Get-Content -LiteralPath (Join-Path $dir 'host/stdout.txt') -Raw -ErrorAction SilentlyContinue
                $clientLog = Get-Content -LiteralPath (Join-Path $dir 'controller/stdout.txt') -Raw -ErrorAction SilentlyContinue
                $auth = ($hostLog -match 'connection_auth accepted') -and ($clientLog -match 'connection_auth accepted')
                $captured = $hostLog -match 'Runtime desktop stream stats[^\r\n]*\bcaptured=[1-9]'
                $sent = $hostLog -match 'Runtime desktop stream stats[^\r\n]*\btransmitted=[1-9]'
                $decoded = $clientLog -match 'Runtime desktop stream stats[^\r\n]*\bdecoded=[1-9]'
                $passed = $auth -and $captured -and $sent -and $decoded
            } while (!$passed -and !($owned | Where-Object HasExited) -and [datetime]::UtcNow -lt $until)
            $results += [pscustomobject]@{case=$case; authenticated=$auth; real_capture=$captured; sent=$sent; decoded=$decoded; passed=$passed}
        } finally {
            foreach ($process in $owned) {
                if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
                $process.Dispose()
            }
        }
    }
} finally {
    $password.Dispose()
    foreach ($role in 'host','controller') {
        Remove-Item -LiteralPath (Join-Path $run "$role.dpapi") -ErrorAction SilentlyContinue
    }
}
$receipt = [ordered]@{topology='local file signaling, loopback ICE'; previous_sha256=(Get-FileHash $previous).Hash;
    candidate_sha256=(Get-FileHash $candidate).Hash; cases=$results}
$receipt | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $run 'result.json')
$results | Format-Table
Write-Host "Receipt: $run/result.json"
if ($results.passed -contains $false) { exit 1 }
