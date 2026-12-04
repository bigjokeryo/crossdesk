<#
.SYNOPSIS
    Runs one S5 profile: launches the desktop app with transport knobs pinned,
    captures just this run's slice of the log, and summarises it.

.DESCRIPTION
    The knobs are read once at startup from the environment (see
    ConfigCenter::ApplyTransportTuning), so each profile is one process launch.

    The app writes to %LOCALAPPDATA%\CrossDesk\logs\crossdesk.log; the repo logs\
    holds copies written by other processes.  The log is appended across runs,
    so this script records the file length
    before launching and copies only the bytes written afterwards.  That keeps
    every run comparable without hand-editing the log.

.EXAMPLE
    .\s5_capture.ps1 -Profile short-gop -Seconds 60

.EXAMPLE
    .\s5_capture.ps1 -Profile default -Seconds 60 -DryRun
#>
[CmdletBinding()]
param(
    [string]$Profile = 'default',
    [int]$Seconds = 60,
    [string]$OutDir = 's5',
    [string]$LogPath = "$env:LOCALAPPDATA\CrossDesk\logs\crossdesk.log",
    [string]$ExePath = 'build\windows\x64\release\crossdesk.exe',
    [string[]]$Env = @(),
    [switch]$DryRun,
    [switch]$NoReport
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Path $PSScriptRoot -Parent
Set-Location $repo

# Values are what `TransportTuning` accepts; 0 means "keep the built-in
# heuristic", so `default` really is the shipped behaviour.
$profiles = @{
    'default'      = @{}
    'short-gop'    = @{ CROSSDESK_TRANSPORT_KEYFRAME_INTERVAL = '120' }
    'smooth-pacer' = @{
        CROSSDESK_TRANSPORT_PACER_BURST_INTERVAL_MS   = '8'
        CROSSDESK_TRANSPORT_PACER_QUEUE_TIME_LIMIT_MS = '60'
    }
}

if (-not $profiles.ContainsKey($Profile)) {
    throw ("unknown profile '{0}'; known: {1}" -f $Profile, (($profiles.Keys | Sort-Object) -join ', '))
}

$allKnobs = @(
    'CROSSDESK_TRANSPORT_KEYFRAME_INTERVAL',
    'CROSSDESK_TRANSPORT_NACK_MAX_RETRIES',
    'CROSSDESK_TRANSPORT_FRAME_ASSEMBLY_TIMEOUT_MS',
    'CROSSDESK_TRANSPORT_SOFT_RECOVERY_DEADLINE_MS',
    'CROSSDESK_TRANSPORT_HARD_RECOVERY_DEADLINE_MS',
    'CROSSDESK_TRANSPORT_PACER_BURST_INTERVAL_MS',
    'CROSSDESK_TRANSPORT_PACER_QUEUE_TIME_LIMIT_MS',
    'CROSSDESK_TRANSPORT_ADAPTIVE_RECOVERY_RETRIES',
    'CROSSDESK_TRANSPORT_RECOVERY_EPOCH_EXTENSION'
)

$resolved = @{}
foreach ($k in $allKnobs) { $resolved[$k] = $null }
foreach ($pair in $profiles[$Profile].GetEnumerator()) { $resolved[$pair.Key] = $pair.Value }
foreach ($raw in $Env) {
    $split = $raw.Split('=', 2)
    if ($split.Count -ne 2) { throw "bad -Env entry '$raw'; expected NAME=VALUE" }
    if (-not $resolved.ContainsKey($split[0])) { throw "unknown knob '$($split[0])'" }
    $resolved[$split[0]] = $split[1]
}

Write-Host ("profile={0} seconds={1}" -f $Profile, $Seconds)
foreach ($k in ($resolved.Keys | Sort-Object)) {
    $v = $resolved[$k]
    $shown = if ($null -eq $v) { '(unset)' } else { $v }
    Write-Host ("  {0,-46} {1}" -f $k, $shown)
}

if ($DryRun) {
    Write-Host 'dry run: nothing launched'
    return
}

if (-not (Test-Path $ExePath)) { throw "missing $ExePath" }

# The knobs are read once at startup, so a profile is only meaningful on a fresh
# process.  An already running instance would make this run inherit its settings
# and write nothing of its own.
$running = Get-Process -Name 'crossdesk', 'CrossDesk' -ErrorAction SilentlyContinue
if ($running) {
    throw ("CrossDesk is already running (pid {0}); close it first - this script " -f (($running | ForEach-Object { $_.Id }) -join ', ') + 'needs a fresh launch per profile')
}

# Pin every knob explicitly: an inherited value from an earlier shell would
# otherwise leak into this run and make the profiles non-comparable.
foreach ($k in $allKnobs) {
    if ($null -eq $resolved[$k]) {
        [Environment]::SetEnvironmentVariable($k, $null)
    } else {
        [Environment]::SetEnvironmentVariable($k, [string]$resolved[$k])
    }
}

$logFull = if ([IO.Path]::IsPathRooted($LogPath)) { $LogPath } else { Join-Path $repo $LogPath }
$offset = 0
if (Test-Path $logFull) { $offset = (Get-Item $logFull).Length }

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$runDir = Join-Path (Join-Path $repo $OutDir) ("{0}\{1}" -f $Profile, $stamp)
New-Item -ItemType Directory -Path $runDir -Force | Out-Null

$proc = Start-Process -FilePath (Join-Path $repo $ExePath) -PassThru
Write-Host ("launched pid={0}; start the session now, collecting {1}s" -f $proc.Id, $Seconds)

$resolved | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $runDir 'knobs.json') -Encoding UTF8
Start-Sleep -Seconds $Seconds

foreach ($name in @('crossdesk', 'crossdesk_session_helper')) {
    Get-Process -Name $name -ErrorAction SilentlyContinue | ForEach-Object {
        try { $_.Kill() } catch { }
    }
}
Start-Sleep -Milliseconds 500

$segment = Join-Path $runDir 'segment.log'
if (Test-Path $logFull) {
    $bytes = [IO.File]::ReadAllBytes($logFull)
    $slice = if ($bytes.Length -gt $offset) { $bytes[$offset..($bytes.Length - 1)] } else { @() }
    $text = if ($slice.Count -gt 0) { [Text.Encoding]::UTF8.GetString($slice) } else { '' }
    Set-Content -LiteralPath $segment -Value $text -Encoding UTF8
    Write-Host ("segment: {0} bytes -> {1}" -f $text.Length, $segment)
} else {
    Write-Warning "no log at $logFull; nothing captured (did the app run?)"
}

if (-not $NoReport -and (Test-Path $segment)) {
    & (Join-Path $PSScriptRoot 'latency_report.ps1') -Path $segment
}
