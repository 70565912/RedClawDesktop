# Numeric-only diagnostics. The shared mapping survives forced shutdown of both GUI and worker.
function New-PeerTimeline {
    $name = 'Local\RedClawTimeline-' + [Guid]::NewGuid().ToString('N')
    $mapping = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateNew($name, 64L * 524289)
    @{ Name = $name; Mapping = $mapping }
}

function Export-PeerTimeline($Timeline, [string]$Path) {
    $view = $Timeline.Mapping.CreateViewStream()
    try {
        $reader = [IO.BinaryReader]::new($view)
        $count = $reader.ReadInt64()
        $length = 64L * (1 + [Math]::Min(524288L, $count))
        $view.Position = 0
        $bytes = $reader.ReadBytes([int]$length)
        [IO.File]::WriteAllBytes($Path, $bytes)
        [ordered]@{ version = 1; attempted = $count; capacity = 524288; overflow = [Math]::Max(0L, $count - 524288L) }
    } finally {
        $view.Dispose()
        $Timeline.Mapping.Dispose()
    }
}


# Only on an ephemeral hosted Host with exclusive ownership of the test endpoint.
# Keep a single byte of each header locally and export only integer ETW metadata.
function Start-CapPacketTrace([string]$Directory, [int]$WorkerId) {
    if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') { return }
    $ports = @(Get-NetUDPEndpoint -LocalPort 55000 -ErrorAction SilentlyContinue)
    if (-not $ports -or ($ports | Where-Object OwningProcess -ne $WorkerId)) { return }
    $filters = & pktmon filter list 2>$null
    if ($LASTEXITCODE -or ($filters -match 'UDP|TCP|IPv[46]|Ethernet|Port|Address')) { return }
    $path = Join-Path $Directory 'cap.etl'
    & pktmon filter add RedClawQA -t UDP -p 55000 *> $null
    if ($LASTEXITCODE) { return }
    & pktmon start --capture --pkt-size 1 --file-name $path --file-size 128 *> $null
    if ($LASTEXITCODE) {
        & pktmon filter remove RedClawQA *> $null
        return
    }
    $path
}

function Export-CapPacketTrace([string]$Path, [string]$OutputPath) {
    & pktmon stop *> $null
    & pktmon filter remove RedClawQA *> $null
    $writer = [IO.StreamWriter]::new($OutputPath)
    try {
        $writer.WriteLine('utc_us,group_id,packet,appearance,direction,component,edge,bytes')
        $fields = @('PktGroupId','PktNumber','AppearanceCount','DirTag','ComponentId','EdgeId','OriginalPayloadSize')
        $layouts = @{}
        foreach ($entry in (Get-WinEvent -ListProvider Microsoft-Windows-PktMon).Events) {
            if ($entry.Template -notmatch 'OriginalPayloadSize') { continue }
            $names = @(([xml]$entry.Template).template.data | ForEach-Object { $_.GetAttribute('name') })
            $layout = @($fields | ForEach-Object { [Array]::IndexOf($names, $_) })
            if ($layout -notcontains -1) { $layouts["$($entry.Id)/$($entry.Version)"] = $layout }
        }
        if (!$layouts.Count) { throw 'No numeric packet event layout.' }
        Get-WinEvent -Path $Path -Oldest -ErrorAction Stop | ForEach-Object {
            $layout = $layouts["$($_.Id)/$($_.Version)"]
            if ($layout -and $_.ProviderName -eq 'Microsoft-Windows-PktMon') {
                $values = $_.Properties
                $utc = [long](($_.TimeCreated.ToUniversalTime().Ticks - 621355968000000000L) / 10)
                $line = [string]$utc
                foreach ($index in $layout) { $line += ',' + [uint64]$values[$index].Value }
                $writer.WriteLine($line)
            }
            $_.Dispose()
        }
    } finally { $writer.Dispose() }
}
