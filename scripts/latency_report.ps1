<#
.SYNOPSIS
  Summarises the MiniRTC latency gauges from a CrossDesk log.

.DESCRIPTION
  The gauges are written as ordinary INFO lines every few seconds; reading
  them by hand means scrolling a lot of unrelated output. This script picks
  out the six lines that matter and prints one block per channel:

    Send egress frame age        capture -> wire, per path
    DXGI capture path            GPU/CPU split and per-stage cost
    NVENC upload                 texture upload cost (CUDA builds only)
    Decode pipeline              receiver submit -> decoded output
    Awaiting keyframe            how long the receiver waited for an IDR
    Recovery retry budget        adaptive retry switches
    Recovery hard deadline ...   schedules truncated by the deadline cap
    Link setup                   ICE / DTLS / total connect time
    First frame ...              encoder warm-up (sender) and wire-to-frame (receiver)

.EXAMPLE
  .\latency_report.ps1 -Path "$env:LOCALAPPDATA\CrossDesk\logs\crossdesk.log"

.EXAMPLE
  .\latency_report.ps1 -Path "$env:LOCALAPPDATA\CrossDesk\logs\crossdesk.log" -Channel video-1
#>
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [string]$Channel = ''
)

if (-not (Test-Path -LiteralPath $Path)) {
    Write-Error "log not found: $Path"
    exit 1
}

$lines = Get-Content -LiteralPath $Path
$culture = [Globalization.CultureInfo]::InvariantCulture

function To-Num([string]$text, [double]$fallback = 0) {
    $value = 0.0
    if ([double]::TryParse($text, [Globalization.NumberStyles]::Float, $culture, [ref]$value)) {
        return $value
    }
    return $fallback
}

# Path -> last egress sample, and the worst average seen for that path.
$egress = @{}
$decode = @{}
$capture = $null
$upload = $null
$keyframe = $null
$retrySwitches = 0
$retryLast = $null
$clamped = 0
$link = $null
$firstFrame = $null
$epochChanges = 0
$epochLast = $null
$epochWaits = 0
$epochWaitSamples = 0

foreach ($line in $lines) {
    $m = [regex]::Match($line, 'Send egress frame age: channel=(\S+) avg_ms=([\d.]+) p95_ms=([\d.]+) samples=(\d+)')
    if ($m.Success) {
        $name = $m.Groups[1].Value
        if ($Channel -ne '' -and $name -ne $Channel) { continue }
        $avg = To-Num $m.Groups[2].Value
        $p95 = To-Num $m.Groups[3].Value
        $count = [int]$m.Groups[4].Value
        if (-not $egress.ContainsKey($name)) {
            $egress[$name] = [pscustomobject]@{
                Channel = $name; AvgMs = $avg; P95Ms = $p95; Samples = $count; PeakAvgMs = $avg; PeakP95Ms = $p95
            }
        }
        else {
            $row = $egress[$name]
            $row.AvgMs = $avg
            $row.P95Ms = $p95
            $row.Samples = $count
            if ($avg -gt $row.PeakAvgMs) { $row.PeakAvgMs = $avg }
            if ($p95 -gt $row.PeakP95Ms) { $row.PeakP95Ms = $p95 }
        }
        continue
    }

    $m = [regex]::Match($line, 'Decode pipeline: channel=(\S+) avg_ms=([\d.]+) p95_ms=([\d.]+) samples=(\d+)')
    if ($m.Success) {
        $name = $m.Groups[1].Value
        if ($Channel -ne '' -and $name -ne $Channel) { continue }
        $avg = To-Num $m.Groups[2].Value
        $p95 = To-Num $m.Groups[3].Value
        $count = [int]$m.Groups[4].Value
        if (-not $decode.ContainsKey($name)) {
            $decode[$name] = [pscustomobject]@{
                Channel = $name; AvgMs = $avg; P95Ms = $p95; Samples = $count; PeakAvgMs = $avg; PeakP95Ms = $p95
            }
        }
        else {
            $row = $decode[$name]
            $row.AvgMs = $avg
            $row.P95Ms = $p95
            $row.Samples = $count
            if ($avg -gt $row.PeakAvgMs) { $row.PeakAvgMs = $avg }
            if ($p95 -gt $row.PeakP95Ms) { $row.PeakP95Ms = $p95 }
        }
        continue
    }

    $m = [regex]::Match($line, 'DXGI capture path: gpu_frames=(\d+) cpu_frames=(\d+) gpu_percent=([\d.]+) convert_avg_us=(\d+) rotate_avg_us=(\d+) cursor_avg_us=(\d+) nv12_avg_us=(\d+) map_miss_percent=([\d.]+)(?: driver_cpu=(\d+))?')
    if ($m.Success) {
        $capture = [pscustomobject]@{
            GpuFrames   = [int]$m.Groups[1].Value
            CpuFrames   = [int]$m.Groups[2].Value
            GpuPercent  = To-Num $m.Groups[3].Value
            ConvertUs   = [int]$m.Groups[4].Value
            RotateUs    = [int]$m.Groups[5].Value
            CursorUs    = [int]$m.Groups[6].Value
            Nv12Us      = [int]$m.Groups[7].Value
            MapMissPct  = To-Num $m.Groups[8].Value
            DriverCpu   = if ($m.Groups[9].Success) { [int]$m.Groups[9].Value } else { -1 }
        }
        continue
    }

    $m = [regex]::Match($line, 'NVENC upload: avg_us=(\d+) samples=(\d+)')
    if ($m.Success) {
        $upload = [pscustomobject]@{ AvgUs = [int]$m.Groups[1].Value; Samples = [int]$m.Groups[2].Value }
        continue
    }

    $wm = [regex]::Match($line, 'Awaiting keyframe window: p50_ms=(\d+) p95_ms=(\d+) samples=(\d+)')
if ($wm.Success) {
    $awaitP50 = [int]$wm.Groups[1].Value
    $awaitP95 = [int]$wm.Groups[2].Value
}
$m = [regex]::Match($line, 'Awaiting keyframe: samples=(\d+) max_ms=(\d+) over_2s=(\d+) buckets\[[^\]]*\]=(\d+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+)')
    if ($m.Success) {
        $keyframe = [pscustomobject]@{
            Samples = [int]$m.Groups[1].Value
            MaxMs   = [int]$m.Groups[2].Value
            Over2s  = [int]$m.Groups[3].Value
            P50Ms   = $awaitP50
            P95Ms   = $awaitP95
            Buckets = @(
                [int]$m.Groups[4].Value, [int]$m.Groups[5].Value, [int]$m.Groups[6].Value, [int]$m.Groups[7].Value
                [int]$m.Groups[8].Value, [int]$m.Groups[9].Value, [int]$m.Groups[10].Value, [int]$m.Groups[11].Value
            )
        }
        continue
    }

    $m = [regex]::Match($line, 'Recovery retry budget: retries=(\d+) schedule=([\d,]+) rtt_ms=(\d+) loss_percent=(\d+)')
    if ($m.Success) {
        $retrySwitches++
        $retryLast = $m.Groups[0].Value
        continue
    }

    $m = [regex]::Match($line, 'ICE candidates \w+: local host=(\d+) srflx=(\d+) prflx=(\d+) relay=(\d+) \| remote host=(\d+) srflx=(\d+) prflx=(\d+) relay=(\d+)')
    if ($m.Success) {
        if ($null -eq $link) { $link = [pscustomobject]@{} }
        $summary = 'local h{0}/s{1}/p{2}/r{3} remote h{4}/s{5}/p{6}/r{7}' -f `
            $m.Groups[1].Value, $m.Groups[2].Value, $m.Groups[3].Value, $m.Groups[4].Value, `
            $m.Groups[5].Value, $m.Groups[6].Value, $m.Groups[7].Value, $m.Groups[8].Value
        $link | Add-Member -NotePropertyName 'Candidates' -NotePropertyValue $summary -Force
        continue
    }

    $m = [regex]::Match($line, 'ICE path usable: checks=(\d+) selected_pairs=(\d+)')
    if ($m.Success) {
        if ($null -eq $link) {
            $link = [pscustomobject]@{ IceMs = -1; DtlsMs = -1; TotalMs = -1; Relay = $false }
        }
        $link | Add-Member -NotePropertyName 'Checks' -NotePropertyValue ([int]$m.Groups[1].Value) -Force
        $link | Add-Member -NotePropertyName 'Pairs' -NotePropertyValue ([int]$m.Groups[2].Value) -Force
        continue
    }

    $m = [regex]::Match($line, 'Link setup: ice=(-?\d+)ms dtls=(-?\d+)ms total=(\d+)ms relay=([01])')
    if ($m.Success) {
        if ($null -eq $link) { $link = [pscustomobject]@{} }
        $link | Add-Member -NotePropertyName 'IceMs' -NotePropertyValue ([int]$m.Groups[1].Value) -Force
        $link | Add-Member -NotePropertyName 'DtlsMs' -NotePropertyValue ([int]$m.Groups[2].Value) -Force
        $link | Add-Member -NotePropertyName 'TotalMs' -NotePropertyValue ([int]$m.Groups[3].Value) -Force
        $link | Add-Member -NotePropertyName 'Relay' -NotePropertyValue ($m.Groups[4].Value -eq '1') -Force
        continue
    }

    $m = [regex]::Match($line, 'First frame: submit_to_encode=(\d+)ms keyframe=([01])')
    if ($m.Success) {
        if ($null -eq $firstFrame) { $firstFrame = [pscustomobject]@{} }
        $firstFrame | Add-Member -NotePropertyName 'EncodeMs' -NotePropertyValue ([int]$m.Groups[1].Value) -Force
        $firstFrame | Add-Member -NotePropertyName 'EncodeKey' -NotePropertyValue ($m.Groups[2].Value -eq '1') -Force
        continue
    }

    $m = [regex]::Match($line, 'First frame: wire_to_frame=(\d+)ms size=(\d+) keyframe=([01])')
    if ($m.Success) {
        if ($null -eq $firstFrame) { $firstFrame = [pscustomobject]@{} }
        $firstFrame | Add-Member -NotePropertyName 'WireMs' -NotePropertyValue ([int]$m.Groups[1].Value) -Force
        $firstFrame | Add-Member -NotePropertyName 'Bytes' -NotePropertyValue ([int]$m.Groups[2].Value) -Force
        $firstFrame | Add-Member -NotePropertyName 'WireKey' -NotePropertyValue ($m.Groups[3].Value -eq '1') -Force
        continue
    }

    $m = [regex]::Match($line, 'Recovery epoch (\d+) released \(previous=([^,]+), keyframe=([01])(?:, waited_ms=(-?\d+))?\)')
    if ($m.Success) {
        $epochChanges++
        if ($m.Groups[4].Success) {
            $w = [int]$m.Groups[4].Value
            if ($w -ge 0) { $epochWaits += $w; $epochWaitSamples++ }
        }
        $epochLast = $m.Groups[0].Value
        continue
    }

    if ($line -match 'Recovery hard deadline clamps the retry schedule') {
        $clamped++
    }
}

if ($egress.Count -gt 0) {
    Write-Host '== egress frame age (capture -> wire) =='
    $egress.Values | Sort-Object Channel | Format-Table Channel, AvgMs, P95Ms, PeakAvgMs, PeakP95Ms, Samples -AutoSize
}
else {
    Write-Host '== egress frame age: no samples (is the log from a release build with a live session?) =='
}

if ($decode.Count -gt 0) {
    Write-Host '== decode pipeline (receiver submit -> decoded output) =='
    $decode.Values | Sort-Object Channel | Format-Table Channel, AvgMs, P95Ms, PeakAvgMs, PeakP95Ms, Samples -AutoSize
}

if ($null -ne $capture) {
    Write-Host '== DXGI capture path (last line) =='
    Write-Host ("  frames gpu={0} cpu={1} ({2:N1}% shared texture)" -f $capture.GpuFrames, $capture.CpuFrames, $capture.GpuPercent)
    Write-Host ("  cost   convert={0}us rotate={1}us cursor={2}us nv12={3}us map_miss={4:N1}%" -f `
            $capture.ConvertUs, $capture.RotateUs, $capture.CursorUs, $capture.Nv12Us, $capture.MapMissPct)
if ($capture.DriverCpu -ge 0) {
Write-Host ("  driver_cpu={0} (encoder asked for CPU frames)" -f $capture.DriverCpu)
}
}

if ($null -ne $upload) {
    Write-Host '== NVENC upload (last line) =='
    Write-Host ("  avg_us={0} samples={1}" -f $upload.AvgUs, $upload.Samples)
}

if ($null -ne $keyframe) {
    Write-Host '== receiver waiting for a key frame (last line) =='
    Write-Host ("  samples={0} max_ms={1} over_2s={2}" -f $keyframe.Samples, $keyframe.MaxMs, $keyframe.Over2s)
    Write-Host ("  buckets <50/<100/<200/<500/<1s/<2s/<5s/>=5s: {0}" -f ($keyframe.Buckets -join ','))
if ($keyframe.P95Ms -ge 0) {
    Write-Host ("  p50_ms={0} p95_ms={1}" -f $keyframe.P50Ms, $keyframe.P95Ms)
}
}

if ($retrySwitches -gt 0) {
    Write-Host '== recovery retry budget =='
    Write-Host ("  switches={0} clamped={1}" -f $retrySwitches, $clamped)
    Write-Host ("  last: {0}" -f $retryLast)
}

if ($epochChanges -gt 0) {
    Write-Host '== recovery epochs released =='
    Write-Host ("  changes={0}" -f $epochChanges)
    if ($epochWaitSamples -gt 0) {
        Write-Host ("  avg_wait_ms={0}" -f [math]::Round($epochWaits / $epochWaitSamples))
    }
    Write-Host ("  last: {0}" -f $epochLast)
}

if ($null -ne $link) {
    Write-Host '== link setup (last line) =='
    $route = if ($link.Relay) { 'relay' } else { 'direct' }
    if ($null -ne $link.PSObject.Properties['Candidates']) {
        Write-Host ("  candidates: {0}" -f $link.Candidates)
    }
    if ($null -ne $link.PSObject.Properties['Checks']) {
        Write-Host ("  hole punching: checks={0} selected_pairs={1} ({2})" -f $link.Checks, $link.Pairs, $route)
    }
    if ($link.TotalMs -ge 0) {
        Write-Host ("  ice={0}ms dtls={1}ms total={2}ms route={3}" -f $link.IceMs, $link.DtlsMs, $link.TotalMs, $route)
    }
}

if ($null -ne $firstFrame) {
    Write-Host '== first frame =='
    if ($null -ne $firstFrame.PSObject.Properties['EncodeMs']) {
        Write-Host ("  encoder warm-up: {0}ms (key={1})" -f $firstFrame.EncodeMs, $firstFrame.EncodeKey)
    }
    if ($null -ne $firstFrame.PSObject.Properties['WireMs']) {
        Write-Host ("  wire to frame:   {0}ms (size={1}, key={2})" -f $firstFrame.WireMs, $firstFrame.Bytes, $firstFrame.WireKey)
    }
}

if ($egress.Count -eq 0 -and $decode.Count -eq 0 -and $null -eq $capture -and $null -eq $upload -and $null -eq $keyframe -and $retrySwitches -eq 0 -and $null -eq $link -and $null -eq $firstFrame) {
    Write-Host 'no latency gauge lines found in this log'
}
