<#
.SYNOPSIS
  Build RogBoot.efi and QEMU test helpers on Windows with EDK II (Visual Studio).
.DESCRIPTION
  Reference builds for this project were produced on Ubuntu 22.04 with GCC5.
  This Windows script is provided for convenience on a prepared EDK II + Visual Studio
  machine; it was NOT executed in the cloud Linux build environment used for the report.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Scripts\build.ps1 -Edk2Root C:\edk2 -BuildTarget ALL -ToolChain VS2022
#>
param(
  [string]$Edk2Root = $(if ($env:EDK2_ROOT) { $env:EDK2_ROOT } else { "C:\edk2" }),
  [ValidateSet("ALL", "DEBUG", "RELEASE")] [string]$BuildTarget = "ALL",
  [string]$ToolChain = "VS2022",
  [int]$Jobs = 4,
  [switch]$RebuildBaseTools
)
$ErrorActionPreference = "Stop"
$projectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not (Test-Path (Join-Path $Edk2Root "edksetup.bat"))) { throw "EDK II not found at $Edk2Root (missing edksetup.bat). Pass -Edk2Root." }
if (-not (Test-Path (Join-Path $projectRoot "RogBoot\RogBoot.dsc"))) { throw "RogBoot.dsc not found under $projectRoot" }

$targets = if ($BuildTarget -eq "ALL") { @("RELEASE", "DEBUG") } else { @($BuildTarget) }
foreach ($target in $targets) {
  $tmp = [System.IO.Path]::GetTempFileName() + ".cmd"
  $lines = @(
    "@echo off",
    "set WORKSPACE=$Edk2Root",
    "set PACKAGES_PATH=$projectRoot;$Edk2Root",
    "cd /d `"$Edk2Root`"",
    "call `"$Edk2Root\edksetup.bat`" $(if ($RebuildBaseTools) { 'Rebuild' } else { 'NewBuild' })",
    "if errorlevel 1 exit /b %errorlevel%",
    "call build -a X64 -t $ToolChain -b $target -p RogBoot\RogBoot.dsc -n $Jobs"
  )
  Set-Content -Path $tmp -Value $lines -Encoding ASCII
  Write-Host "[build] === $target / $ToolChain ==="
  & cmd.exe /d /c "`"$tmp`""
  $rc = $LASTEXITCODE
  Remove-Item -Force $tmp -ErrorAction SilentlyContinue
  if ($rc -ne 0) { throw "EDK II build failed for $target (exit $rc). Check that Visual Studio $ToolChain components and EDK II BaseTools are installed." }
}
foreach ($target in $targets) {
  foreach ($efi in @("RogBoot", "Provision", "WindowsStub")) {
    $p = Join-Path $Edk2Root "Build\RogBoot\${target}_${ToolChain}\X64\$efi.efi"
    if (Test-Path $p) { Get-Item $p | Select-Object FullName, Length, LastWriteTime } else { Write-Warning "Missing artifact: $p" }
  }
}
