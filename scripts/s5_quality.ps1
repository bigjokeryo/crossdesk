<#
.SYNOPSIS
    Measures per-segment PSNR and SSIM between the source clip and a viewport
    recording of the same run.

.DESCRIPTION
    The viewport must be captured 1:1 (no scaling, no cursor, no HUD); any extra
    transform shows up as error that is larger than the encoding difference the
    experiment is trying to measure.

    Each segment is compared on the same wall-clock window in both files, so the
    numbers are attributable to the content the run was actually exercising.

.EXAMPLE
    .\s5_quality.ps1 -Source source_1080p60.mp4 -Capture capture.mkv -Duration 60 -Segments 3
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Capture,
    [double]$Start = 0,
    [double]$Duration = 60,
    [int]$Segments = 3,
    [string]$Ffmpeg = 'ffmpeg',
    [string]$Csv
)

$ErrorActionPreference = 'Stop'

if ($Segments -lt 1) { throw 'Segments must be >= 1' }
if ($Duration -le 0) { throw 'Duration must be > 0' }
if (-not (Test-Path $Source)) { throw "missing source $Source" }
if (-not (Test-Path $Capture)) { throw "missing capture $Capture" }
if (-not (Get-Command $Ffmpeg -ErrorAction SilentlyContinue)) {
    throw "ffmpeg not found ('$Ffmpeg'); install it or pass -Ffmpeg <path to ffmpeg.exe>"
}

$segmentSeconds = $Duration / $Segments

function Invoke-Score {
    param([double]$Seek, [double]$Length, [string]$Filter)

    $args = @(
        '-hide_banner', '-nostats',
        '-ss', $Seek.ToString('0.###'), '-t', $Length.ToString('0.###'), '-i', $Source,
        '-ss', $Seek.ToString('0.###'), '-t', $Length.ToString('0.###'), '-i', $Capture,
        '-lavfi', "[0:v][1:v]$Filter",
        '-f', 'null', '-'
    )
    $output = & $Ffmpeg @args 2>&1 | Out-String
    return $output
}

$rows = @()
for ($i = 0; $i -lt $Segments; $i++) {
    $seek = $Start + ($i * $segmentSeconds)
    $psnrOut = Invoke-Score -Seek $seek -Length $segmentSeconds -Filter 'psnr'

    $avg = [regex]::Match($psnrOut, 'average:([0-9.]+|inf)')
    $min = [regex]::Match($psnrOut, 'min:([0-9.]+|inf)')
    $psnrAvg = if ($avg.Success) { $avg.Groups[1].Value } else { 'n/a' }
    $psnrMin = if ($min.Success) { $min.Groups[1].Value } else { 'n/a' }

    $ssimOut = Invoke-Score -Seek $seek -Length $segmentSeconds -Filter 'ssim'
    $all = [regex]::Match($ssimOut, 'All:([0-9.]+)')
    $ssim = if ($all.Success) { $all.Groups[1].Value } else { 'n/a' }

    $rows += [pscustomobject]@{
        Segment  = $i + 1
        StartSec = [math]::Round($seek, 2)
        LengthSec = [math]::Round($segmentSeconds, 2)
        PsnrAvg  = $psnrAvg
        PsnrMin  = $psnrMin
        Ssim     = $ssim
    }
    Write-Host ("segment {0}: start={1}s length={2}s psnr_avg={3} psnr_min={4} ssim={5}" -f `
        ($i + 1), $rows[-1].StartSec, $rows[-1].LengthSec, $psnrAvg, $psnrMin, $ssim)
}

$numeric = $rows | Where-Object { $_.PsnrAvg -match '^[0-9.]+$' }
if ($numeric.Count -gt 0) {
    $mean = ($numeric | Measure-Object -Property PsnrAvg -Average).Average
    $worst = ($numeric | Measure-Object -Property PsnrAvg -Minimum).Minimum
    Write-Host ("overall: psnr_avg_mean={0:N2} worst_segment={1:N2}" -f $mean, $worst)
}

if ($Csv) {
    $rows | Export-Csv -LiteralPath $Csv -NoTypeInformation -Encoding UTF8
    Write-Host "wrote $Csv"
}
