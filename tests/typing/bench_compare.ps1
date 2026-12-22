<#
.SYNOPSIS
  Low-noise A/B comparison of several qjs binaries on one benchmark script.

.DESCRIPTION
  Runs the binaries interleaved (round 1: A B C, round 2: A B C, ...), each
  pinned to one logical core at high priority, and records the metrics
  printed by the script plus the user CPU time of the process.
  Reports per binary the median / min / max / spread, and per round the
  ratio against the first binary (the reference), so slow drift of the
  machine load cancels out. A ratio > 1 always means "better than the
  reference".

.EXAMPLE
  .\bench_compare.ps1 -Binaries ..\..\qjs-base.exe,..\..\qjs.exe `
      -Script ..\..\benchmarks\v8\combined.js -WorkDir ..\..\benchmarks\v8 -Rounds 7
#>
param(
    [Parameter(Mandatory)] [string[]] $Binaries,
    [Parameter(Mandatory)] [string] $Script,
    [string] $WorkDir = ".",
    [int] $Rounds = 7,
    [int] $Core = 6,            # logical core to pin to
    [switch] $Quiet
)

$ErrorActionPreference = "Stop"
$Binaries = $Binaries | ForEach-Object { (Resolve-Path $_).Path }
$Script = (Resolve-Path $Script).Path
$WorkDir = (Resolve-Path $WorkDir).Path

# metric name -> $true if higher is better
function Get-MetricKind([string] $name) { return ($name -notmatch '^(cpu_s|ms:)') }

function Invoke-One([string] $exe) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = '"' + $Script + '"'
    $psi.WorkingDirectory = $WorkDir
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.UseShellExecute = $false
    $p = [System.Diagnostics.Process]::Start($psi)
    try {
        $p.ProcessorAffinity = [IntPtr]([int64]1 -shl $Core)
        $p.PriorityClass = [System.Diagnostics.ProcessPriorityClass]::High
    } catch { }   # the process may already be gone for very short scripts
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    $p.WaitForExit()
    $text = $outTask.Result
    $m = [ordered]@{}
    foreach ($line in $text -split "`r?`n") {
        if ($line -match '^RESULT\s+(\S+)\s+([\d.]+)') { $m[$Matches[1]] = [double]$Matches[2] }
        elseif ($line -match '^SCORE\s+([\d.]+)')      { $m['SCORE'] = [double]$Matches[1] }
        elseif ($line -match '^(.+?)\s+(\d+)\s+ms\b')  { $m["ms:" + $Matches[1].Trim()] = [double]$Matches[2] }
    }
    $m['cpu_s'] = [math]::Round($p.UserProcessorTime.TotalSeconds, 3)
    if ($p.ExitCode -ne 0 -or $m.Count -le 1) {
        throw "run of $exe failed (exit $($p.ExitCode)): $($errTask.Result)$text"
    }
    return $m
}

function Get-Median([double[]] $v) {
    $s = $v | Sort-Object
    $n = $s.Count
    if ($n % 2) { return $s[($n - 1) / 2] }
    return ($s[$n / 2 - 1] + $s[$n / 2]) / 2
}

$names = $Binaries | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }
$runs = @{}                      # binary index -> list of metric tables
for ($b = 0; $b -lt $Binaries.Count; $b++) { $runs[$b] = New-Object System.Collections.ArrayList }

# warm-up: one untimed run of each binary (file cache, CPU frequency)
for ($b = 0; $b -lt $Binaries.Count; $b++) { [void](Invoke-One $Binaries[$b]) }

for ($r = 1; $r -le $Rounds; $r++) {
    for ($b = 0; $b -lt $Binaries.Count; $b++) {
        [void]$runs[$b].Add((Invoke-One $Binaries[$b]))
    }
    if (-not $Quiet) { Write-Host ("round {0}/{1} done" -f $r, $Rounds) }
}

$metrics = @($runs[0][0].Keys)
$summary = foreach ($metric in $metrics) {
    $higher = Get-MetricKind $metric
    for ($b = 0; $b -lt $Binaries.Count; $b++) {
        $vals = @($runs[$b] | ForEach-Object { $_[$metric] })
        $med = Get-Median $vals
        # per-round ratio against the reference binary (> 1 = better)
        $ratios = @()
        for ($r = 0; $r -lt $Rounds; $r++) {
            $ref = $runs[0][$r][$metric]; $cur = $runs[$b][$r][$metric]
            if ($ref -gt 0 -and $cur -gt 0) {
                $ratios += $(if ($higher) { $cur / $ref } else { $ref / $cur })
            }
        }
        $medRatio = if ($ratios.Count) { Get-Median $ratios } else { [double]::NaN }
        $wins = @($ratios | Where-Object { $_ -gt 1.0 }).Count
        [pscustomobject]@{
            Metric = $metric
            Binary = $names[$b]
            Median = [math]::Round($med, 3)
            Min    = ($vals | Measure-Object -Minimum).Minimum
            Max    = ($vals | Measure-Object -Maximum).Maximum
            Spread = ("{0:P1}" -f ((($vals | Measure-Object -Maximum).Maximum - ($vals | Measure-Object -Minimum).Minimum) / $med))
            VsRef  = $(if ($b -eq 0) { "ref" } else { "{0:N3}x ({1}/{2})" -f $medRatio, $wins, $ratios.Count })
        }
    }
}
$summary | Format-Table -AutoSize | Out-String -Width 200
