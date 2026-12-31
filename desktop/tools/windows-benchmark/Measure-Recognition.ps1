# SPDX-License-Identifier: GPL-3.0-or-later
# Native Windows, Windows PowerShell 5.1 or PowerShell 7. No Python or SDK required.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$After,
    [string]$Before,
    [string]$Photos = (Get-Location).Path,
    [string]$Cases = '0708,0807,09301712,0804,north,south,copernicus',
    [ValidateRange(1,99)][int]$Rounds,
    [ValidateSet('cpu','auto')][string]$Compute = 'cpu',
    [ValidateSet('unknown','physical','vm','ci')][string]$HostKind = 'unknown',
    [ValidateRange(1,3600)][int]$TimeoutSeconds = 300,
    [string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($env:OS -ne 'Windows_NT') { throw 'Run this script in native Windows.' }
$utf8 = [Text.UTF8Encoding]::new($false,$true)
if (-not ('MoonProcessMeasurement' -as [type])) {
    $source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'MoonProcessMeasurement.cs'),$utf8)
    Add-Type -TypeDefinition $source -Language CSharp
}
[MoonProcessMeasurement]::RequireWindows()
$Compute = $Compute.ToLowerInvariant()

function Resolve-MoonInput([string]$Name) {
    $item = Get-Item -LiteralPath $Name -ErrorAction Stop
    if ($item.PSIsContainer) { throw "Expected a file: $Name" }
    return $item.FullName
}
function Get-MoonMedian([double[]]$Values) {
    $sorted = @($Values | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    $mid = [int][math]::Floor($sorted.Count/2)
    if ($sorted.Count % 2) { return $sorted[$mid] }
    return ($sorted[$mid-1] + $sorted[$mid])/2
}
function Write-MoonCsv($Rows,[string]$Path) {
    $thread = [System.Threading.Thread]::CurrentThread
    $saved = $thread.CurrentCulture
    try {
        $thread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
        $Rows | Export-Csv -LiteralPath $Path -NoTypeInformation -Encoding UTF8 -Append
    } finally { $thread.CurrentCulture = $saved }
}
# Same photo paths, UTC timestamps and default round counts as build/peak/run.sh.
$fixtures = @{
    '0708' = @('0708.jpg','2026-07-08T15:00:00Z',5)
    '0807' = @('0807.jpg','2026-08-07T15:00:00Z',5)
    '09301712' = @('09301712.jpg','2026-09-30T17:12:00Z',5)
    '0804' = @('0804.jpg','2026-08-04T21:32:00Z',3)
    'north' = @('250914.jpg','2025-09-14T15:05:59Z',3)
    'south' = @('250914-2.jpg','2025-09-14T15:22:06Z',3)
    'copernicus' = @('examples\auto-online-20261011\copernicus-original.jpg','2024-05-18T17:35:00Z',3)
    '1222' = @('20261222.jpg','2026-12-22T15:00:00Z',3)
    '1001' = @('1001.jpg','2026-10-01T15:00:00Z',3)
    '0503' = @('20250503.jpg','2025-05-03T11:36:15Z',3)
}
$apps = @{ after = (Resolve-MoonInput $After) }
if ($Before) { $apps.before = Resolve-MoonInput $Before }
$jobs = [ordered]@{}
$lastRound = 0
foreach ($raw in $Cases.Split(',')) {
    $id = $raw.Trim().ToLowerInvariant()
    if (-not $fixtures.ContainsKey($id) -or $jobs.Contains($id)) { throw "Unknown or duplicate case '$id'." }
    $entry = $fixtures[$id]
    $count = if ($Rounds) { $Rounds } else { $entry[2] }
    $jobs[$id] = @{ photo = (Resolve-MoonInput (Join-Path $Photos $entry[0])); utc = $entry[1]; rounds = $count }
    $lastRound = [math]::Max($lastRound,[int]$count)
}
if (-not $Output) { $Output = 'moon-windows-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') }
$Output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if (Test-Path -LiteralPath $Output) { throw "Choose a new output directory: $Output" }
[void][IO.Directory]::CreateDirectory($Output)
$csv = Join-Path $Output 'release.csv'
$records = [Collections.Generic.List[object]]::new()
$reference = @{}
$metadata = [ordered]@{
    host = $HostKind
    windows_version = [Environment]::OSVersion.VersionString
    powershell = $PSVersionTable.PSVersion.ToString()
    logical_processors = [Environment]::ProcessorCount
    compute_requested = $Compute
    qt_platform = 'offscreen'
    time_source = 'GetProcessTimes exit minus creation'
    memory_source = 'GetProcessMemoryInfo PeakWorkingSetSize in MiB'
    cases = $Cases
}
[IO.File]::WriteAllText((Join-Path $Output 'environment.json'),($metadata | ConvertTo-Json),$utf8)
Write-Host "Output directory: $Output"
for ($round = 1; $round -le $lastRound; ++$round) {
    $order = @('after')
    if ($Before) {
        $order = @('before','after')
        if ($round % 2 -eq 0) { [array]::Reverse($order) }
    }
    foreach ($id in $jobs.Keys) {
        $job = $jobs[$id]
        if ($job.rounds -lt $round) { continue }
        foreach ($version in $order) {
            $project = Join-Path $Output "$id-$version-$round.moonlabel"
            $measured = [MoonProcessMeasurement]::Run($apps[$version],$job.photo,$job.utc,$project,$Compute,$TimeoutSeconds)
            $doc = [IO.File]::ReadAllText($project,$utf8) | ConvertFrom-Json
            if (-not $doc.matrix -or -not $doc.automatic_recognition.method) { throw "Invalid registration: $project" }
            $same = $true
            if ($reference.ContainsKey($id)) {
                $same = [MoonProcessMeasurement]::SameProject($reference[$id],$project)
            } else { $reference[$id] = $project }
            $peak = [math]::Round($measured.PeakMiB,2)
            $row = [pscustomobject][ordered]@{
                version = $version
                round = $round
                case = $id
                wall_ms = [math]::Round($measured.WallMs,3)
                peak_mib = $(if ($measured.CompletePeak) { $peak })
                peak_lower_bound_mib = $(if (-not $measured.CompletePeak) { $peak })
                user_ms = [math]::Round($measured.UserMs,3)
                kernel_ms = [math]::Round($measured.KernelMs,3)
                pid = $measured.Pid
                host_cpu = $measured.HostCpu
                target_cpu = $measured.TargetCpu
                compute_requested = $Compute
                utc = $job.utc
                matches = $doc.automatic_recognition.matches
                rms_px = $doc.automatic_recognition.rms_px
                method = $doc.automatic_recognition.method
                same_project = $same
            }
            $records.Add($row)
            Write-MoonCsv $row $csv
            Write-Host "$version round $round $id  $($row.wall_ms) ms  $peak MiB"
            if (-not $measured.CompletePeak) { Write-Warning 'Peak is a lower bound and excluded from peak_mib.' }
            if (-not $same) { throw "Project bytes differ for $id. Inspect $project and $($reference[$id])." }
        }
    }
}
$summary = foreach ($group in ($records | Group-Object -Property @('version','case'))) {
    $lines = $group.Group
    $peaks = @($lines | Where-Object { $null -ne $_.peak_mib } | ForEach-Object { $_.peak_mib })
    [pscustomobject][ordered]@{
        version = $lines[0].version
        case = $lines[0].case
        rounds = $lines.Count
        median_ms = (Get-MoonMedian $lines.wall_ms)
        median_peak_mib = $(if ($peaks.Count -eq $lines.Count) { Get-MoonMedian $peaks })
        exact_peaks = $peaks.Count
    }
}
Write-MoonCsv $summary (Join-Path $Output 'summary.csv')
$summary | Format-Table -AutoSize
