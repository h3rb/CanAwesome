# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
  Smoke-test a Windows portable ZIP: unzip it to an empty folder and run the checks from docs/dev/release.md
  that need no hardware (no GPU encoder, capture device or person watching).
.DESCRIPTION
  Used by the post-merge workflow on every merge to main; runs the same on a PC. Test clips are made with the
  pinned FFmpeg (third_party/ffmpeg, from fetch-ffmpeg.ps1). Exits non-zero when any check fails, after
  running them all. Logs go to <Work>\logs.
.EXAMPLE
  scripts\ci-smoke-windows.ps1 -Zip build\windows-msvc-release\dist\CanAwesome-0.1.0-win64.zip
#>
param(
    [Parameter(Mandatory)][string]$Zip,
    [string]$Work = (Join-Path ([IO.Path]::GetTempPath()) "canawesome-smoke"),
    [int]$TimeoutSeconds = 300
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$ffbin = Join-Path $root "third_party\ffmpeg\bin"

if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }
$app = Join-Path $Work "app"
$clips = Join-Path $Work "clips"
$logs = Join-Path $Work "logs"
New-Item -ItemType Directory $app, $clips, $logs | Out-Null
Expand-Archive $Zip -DestinationPath $app
# The ZIP holds one top-level folder; run from inside it, as a person would.
$top = Get-ChildItem $app -Directory | Select-Object -First 1
if ($top -and -not (Test-Path (Join-Path $app "bin"))) { $app = $top.FullName }
$gui = Join-Path $app "bin\canawesome.exe"
$cli = Join-Path $app "bin\canawesome-cli.exe"

# Runs one program, waits at most $TimeoutSeconds, returns its exit code and output.
function Invoke-Check([string]$name, [string]$exe, [string[]]$arguments) {
    $out = Join-Path $logs "$name.out.txt"
    $err = Join-Path $logs "$name.err.txt"
    $p = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $Work -PassThru -NoNewWindow `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $finished = $p.WaitForExit($TimeoutSeconds * 1000)
    if (-not $finished) {
        Write-Host "     $name still running after $TimeoutSeconds s; stopping it"
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
    }
    $text = ((Get-Content -Raw $out -ErrorAction SilentlyContinue) + (Get-Content -Raw $err -ErrorAction SilentlyContinue))
    if (-not $finished) { return [pscustomobject]@{ code = "timeout"; text = $text } }
    [pscustomobject]@{ code = $p.ExitCode; text = $text }
}

$results = [System.Collections.Generic.List[object]]::new()
function Report([string]$name, [bool]$ok, [string]$detail) {
    $results.Add([pscustomobject]@{ check = $name; ok = $ok; detail = $detail })
    $mark = if ($ok) { "ok  " } else { "FAIL" }
    Write-Host "$mark $name $detail"
}

# Clips with sound, at least 30 s (the timeline checks act at fixed times up to 25 s). The LGPL FFmpeg has no
# x264 and the runner has no GPU encoder, so the video is MPEG-4 Part 2, which every FFmpeg decodes.
$ffmpeg = Join-Path $ffbin "ffmpeg.exe"
& $ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=440 `
    -t 30 -c:v mpeg4 -q:v 5 -c:a aac (Join-Path $clips "a.mp4")
& $ffmpeg -hide_banner -loglevel error -y -f lavfi -i smptebars=size=1280x720:rate=60 -f lavfi -i sine=frequency=660 `
    -t 30 -c:v mpeg4 -q:v 5 -c:a aac (Join-Path $clips "b.mp4")
$a = Join-Path $clips "a.mp4"
$b = Join-Path $clips "b.mp4"

# 1. The package is whole: the launcher, the portable marker and both programs.
foreach ($f in "CanAwesome.exe", "portable.txt", "bin\canawesome.exe", "bin\canawesome-cli.exe") {
    Report "package has $f" (Test-Path (Join-Path $app $f)) ""
}

# 2. The CLI starts and knows its version.
$r = Invoke-Check "cli-version" $cli @("--version")
Report "cli --version" ($r.code -eq 0 -and $r.text -match "\d+\.\d+\.\d+") ($r.text.Trim() -split "`n" | Select-Object -First 1)

# 3. Project save and load.
$r = Invoke-Check "edit-test" $gui @("--edit-test", (Join-Path $Work "edit.canawesome"), $a)
Report "edit test" ($r.code -eq 0) "exit $($r.code)"

# 4. Crash recovery: the crash run exits at once without clean-up, so only the recovery's verdict counts.
$journal = Join-Path $Work "j.canawesome"
$r = Invoke-Check "journal-crash" $gui @("--journal-crash", $journal, $a, $b)
Report "crash run exits" ($r.code -ne "timeout" -and $r.text -match "exiting without clean-up") "exit $($r.code)"
$r = Invoke-Check "journal-recover" $gui @("--journal-recover", $journal)
Report "crash recovery" ($r.code -eq 0 -and $r.text -match "same project: yes") "exit $($r.code)"

# 5. Export without a window: a PNG of one frame, then a GIF (neither needs a hardware encoder).
$png = Join-Path $Work "frame.png"
$r = Invoke-Check "export-png" $gui @("--export", $png, $a)
Report "export png" ($r.code -eq 0 -and (Test-Path $png) -and (Get-Item $png).Length -gt 0) "exit $($r.code)"
$gif = Join-Path $Work "out.gif"
$r = Invoke-Check "export-gif" $gui @("--export", $gif, "--export-size", "480x270", "--export-fps", "10", $a)
Report "export gif" ($r.code -eq 0 -and (Test-Path $gif) -and (Get-Item $gif).Length -gt 0) "exit $($r.code)"

# 6. MP4 export. CI runners have no hardware video encoder, so this exercises the software fallback (Media
#    Foundation's software H.264 encoder or OpenH264). It must write a whole, playable file.
$mp4 = Join-Path $Work "out.mp4"
$r = Invoke-Check "export-mp4" $gui @("--export", $mp4, "--export-size", "1280x720", "--export-fps", "30", $a)
$probe = if ($r.code -eq 0 -and (Test-Path $mp4)) {
    & (Join-Path $ffbin "ffprobe.exe") -v error -select_streams v:0 -count_frames `
        -show_entries "format=duration:stream=codec_name,nb_read_frames" -of "default=nw=1" $mp4
}
$duration = ($probe | Where-Object { $_ -like "duration=*" }) -replace "duration=", ""
$frames = ($probe | Where-Object { $_ -like "nb_read_frames=*" }) -replace "nb_read_frames=", ""
$codec = ($probe | Where-Object { $_ -like "codec_name=*" }) -replace "codec_name=", ""
$encoder = if ($r.text -match "(h264_\w+|libopenh264)( \(software\))?") { $Matches[0].Trim() } else { "?" }
Report "export mp4 ($encoder)" ($r.code -eq 0 -and $codec -eq "h264" -and $duration -and [math]::Abs([double]$duration - 30) -lt 1 -and [int]$frames -ge 870) `
    "exit $($r.code), $codec, $duration s, $frames frames"

$failed = @($results | Where-Object { -not $_.ok })
Write-Host ""
Write-Host "$($results.Count - $failed.Count) of $($results.Count) checks passed. Logs: $logs"
if ($failed.Count) {
    Get-ChildItem $logs -Filter *.txt | ForEach-Object {
        $t = Get-Content -Raw $_.FullName
        if ($t) { Write-Host "=== $($_.Name)"; Write-Host $t }
    }
    exit 1
}
