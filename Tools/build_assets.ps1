<#
.SYNOPSIS
  Rebuild ROG_ANIMATION.ROGPAK from an MP4 (Windows PowerShell 5.1+ / PowerShell 7).
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Tools\build_assets.ps1
  powershell -ExecutionPolicy Bypass -File Tools\build_assets.ps1 -InputVideo D:\clip.mp4 -Output Assets\ROG_ANIMATION.ROGPAK
.NOTES
  Requires python (3.9+) with Pillow, plus ffmpeg and ffprobe on PATH.
  All arguments after the named parameters are forwarded to Tools\build_assets.py.
#>
param(
  [string]$InputVideo = "",
  [string]$Output = "",
  [string]$WorkDir = "",
  [string]$Python = "",
  [Parameter(ValueFromRemainingArguments = $true)]
  [string[]]$Rest = @()
)
$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Python) {
  $cmd = Get-Command python -ErrorAction SilentlyContinue
  if (-not $cmd) { $cmd = Get-Command py -ErrorAction SilentlyContinue }
  if (-not $cmd) { throw "Python 3 not found. Install Python and Pillow, or pass -Python <path>." }
  $Python = $cmd.Source
}
$forward = @()
if ($InputVideo) { $forward += @("--input", $InputVideo) }
if ($Output)    { $forward += @("--output", $Output) }
if ($WorkDir)   { $forward += @("--work-dir", $WorkDir) }
$forward += $Rest
& $Python (Join-Path $scriptDir "build_assets.py") @forward
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
