<#
.SYNOPSIS
  Formal (opt-in) deployment helper for ROG Boot Animation Loader on Windows 11 UEFI.
.DESCRIPTION
  Explicit NVRAM / ESP modifications only when -Action Install/Uninstall/Stage is chosen,
  -ConfirmApply is passed, the shell is elevated, and the operator types the confirmation word.
  Default -Action Plan is read-only.

  What it NEVER does:
    * overwrite, rename or delete \EFI\Microsoft\Boot\bootmgfw.efi or any Microsoft file
    * edit BCD of Windows, BitLocker, TPM, Secure Boot PK/KEK/db/dbx or firmware settings
    * change BootOrder of existing entries: Install adds ONE new entry at the front;
      Uninstall deletes that entry (bcdedit removes it from displayorder), leaving the
      original entries in their original relative order.

  IMPORTANT: this helper is a deployment convenience delivered with the project. It was
  reviewed but NOT executed against real GIGABYTE B760M NVRAM in the development
  environment (QEMU cannot run Windows bcdedit). Read docs/INSTALL_GUIDE.md first and
  keep the backup folder it creates.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Plan
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Backup
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Stage -EspDrive S: -ConfirmApply
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Install -ConfirmApply
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_install.ps1  (wrapper)
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Status
  powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Uninstall -ConfirmApply [ -RemoveFiles -EspDrive S: ]
#>
param(
  [ValidateSet("Plan", "Backup", "Stage", "Install", "Status", "Uninstall")] [string]$Action = "Plan",
  [string]$EspDrive = "",
  [string]$ReleaseDir = "",
  [string]$BackupRoot = "",
  [string]$StateFile = "",
  [switch]$ConfirmApply,
  [switch]$RemoveFiles,
  [switch]$AssumeConfirmed
)
$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$projectRoot = Split-Path -Parent $scriptDir
if (-not $ReleaseDir) { $ReleaseDir = Join-Path $projectRoot "Release" }
if (-not $BackupRoot) { $BackupRoot = Join-Path $projectRoot "DeploymentBackups" }
if (-not $StateFile) { $StateFile = Join-Path $BackupRoot "rogboot_deploy_state.json" }
$EntryDescription = "ROG Boot Animation Loader"
$TargetRelative = "\EFI\ROG\RogBoot.efi"

function Test-Admin {
  $id = [Security.Principal.WindowsIdentity]::GetCurrent()
  return ([Security.Principal.WindowsPrincipal]$id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Require-Admin {
  if (-not (Test-Admin)) { throw "Administrator Windows PowerShell is required for '$Action'." }
}
function Require-Confirm([string]$word) {
  if (-not $ConfirmApply) { throw "Refusing to modify anything without -ConfirmApply. Run -Action Plan first." }
  if ($AssumeConfirmed) {
    Write-Host "Confirmation '$word' supplied by the one-step launcher after its own operator prompt."
    return
  }
  $reply = Read-Host "Type $word to continue (anything else aborts)"
  if ($reply -cne $word) { throw "Confirmation declined; nothing was changed." }
}
function Get-FileSha256([string]$path) {
  $sha = [System.Security.Cryptography.SHA256]::Create()
  $fs = [System.IO.File]::OpenRead($path)
  try { return ([BitConverter]::ToString($sha.ComputeHash($fs))).Replace("-", "").ToLowerInvariant() }
  finally { $fs.Dispose(); $sha.Dispose() }
}
function Get-CmdPath([string]$exe) {
  $c = Get-Command $exe -ErrorAction SilentlyContinue
  if (-not $c) { throw "$exe not found on PATH." }
  return $c.Source
}
function Invoke-Bcd([string[]]$bcdArgs) {
  $bcd = Get-CmdPath "bcdedit.exe"
  $out = & $bcd @bcdArgs 2>&1
  $rc = $LASTEXITCODE
  if ($rc -ne 0) { throw ("bcdedit {0} failed (exit {1}): {2}" -f ($bcdArgs -join " "), $rc, ($out -join " ")) }
  return ($out -join "`r`n")
}
function New-Backup {
  param([string]$Label)
  Require-Admin
  if (-not (Test-Path $BackupRoot)) { New-Item -ItemType Directory -Path $BackupRoot | Out-Null }
  $stamp = Get-Date -Format "yyyyMMdd_HHmmss"
  $dir = Join-Path $BackupRoot ("{0}_{1}" -f $stamp, $Label)
  New-Item -ItemType Directory -Path $dir | Out-Null
  $fw = & (Get-CmdPath "bcdedit.exe") /enum firmware /v 2>&1
  $fw | Set-Content -Path (Join-Path $dir "bcdedit_enum_firmware_v.txt") -Encoding Unicode
  $fwOrder = & (Get-CmdPath "bcdedit.exe") /enum "{fwbootmgr}" /v 2>&1
  $fwOrder | Set-Content -Path (Join-Path $dir "bcdedit_enum_fwbootmgr_v.txt") -Encoding Unicode
  $meta = [ordered]@{
    created_at = (Get-Date).ToString("o")
    computer = $env:COMPUTERNAME
    label = $Label
    note = "Read-only textual backup of firmware boot entries before ROG Boot deployment. Keep this folder for recovery reference."
  }
  $meta | ConvertTo-Json | Set-Content -Path (Join-Path $dir "backup_meta.json") -Encoding UTF8
  Write-Host "Backup written: $dir"
  return $dir
}
function Normalize-Drive([string]$d) {
  if (-not $d) { return "" }
  if ($d -match "^[A-Za-z]:\\?$") { return ($d.Substring(0,1).ToUpper() + ":") }
  throw "EspDrive must be a drive letter such as S: (assign one with: mountvol S: /S)."
}
function Verify-StagedFiles([string]$drive) {
  $drive = Normalize-Drive $drive
  if (-not $drive) { throw "This action needs -EspDrive S: (ESP mounted to a drive letter via 'mountvol S: /S' in an elevated prompt)." }
  if (-not (Test-Path "$drive\")) { throw "Drive $drive not found." }
  $required = @("EFI\ROG\RogBoot.efi", "EFI\ROG\ROG_ANIMATION.ROGPAK", "EFI\ROG\config.ini")
  foreach ($rel in $required) {
    $dst = Join-Path "$drive\" $rel
    $src = Join-Path $ReleaseDir $rel
    if (-not (Test-Path $dst)) { throw "Missing staged file: $dst (run -Action Stage first)." }
    if (Test-Path $src) {
      if ((Get-FileSha256 $dst) -ne (Get-FileSha256 $src)) { throw "Staged file differs from Release: $dst. Re-run -Action Stage." }
    }
  }
  return $drive
}

Write-Host "ROG Boot Animation Loader deployment helper - action: $Action"
switch ($Action) {
  "Plan" {
    Write-Host "READ-ONLY PLAN (nothing will be modified by this invocation)"
    Write-Host "  Project      : $projectRoot"
    Write-Host "  Release dir  : $ReleaseDir"
    Write-Host "  Admin shell  : $(Test-Admin)"
    Write-Host "  Firmware type: $env:firmware_type"
    foreach ($rel in @("EFI\BOOT\BOOTX64.EFI", "EFI\ROG\RogBoot.efi", "EFI\ROG\ROG_ANIMATION.ROGPAK", "EFI\ROG\config.ini")) {
      $p = Join-Path $ReleaseDir $rel
      Write-Host ("  Release {0,-36} {1}" -f $rel, $(if (Test-Path $p) { "OK ($((Get-Item $p).Length) bytes)" } else { "MISSING" }))
    }
    Write-Host "  Windows BCD : on EFI System Partition (not accessed by Plan; never edited by this tool)"
    Write-Host "  State file  : $(if (Test-Path $StateFile) { (Get-Content $StateFile -Raw) } else { 'no ROG entry recorded' })"
    Write-Host ""
    Write-Host "Formal install steps (all require an elevated prompt and explicit confirmations):"
    Write-Host "  1. Backup existing firmware entries : -Action Backup"
    Write-Host "  2. Set config.ini BootMode=Chainload in Release\EFI\ROG\config.ini (see config.chainload.sample.ini)."
    Write-Host "  3. Mount ESP to a spare letter        : mountvol S: /S"
    Write-Host "  4. Copy files to ESP (EFI\ROG only)   : -Action Stage -EspDrive S: -ConfirmApply   (then mountvol S: /D)"
    Write-Host "  5. Add ONE new BootOrder entry first  : -Action Install -ConfirmApply"
    Write-Host "     (bcdedit /copy {bootmgr} /d '$EntryDescription' + set path $TargetRelative + displayorder /addfirst)"
    Write-Host "  6. Reboot and test. Windows entry remains untouched."
    Write-Host "Rollback: -Action Uninstall -ConfirmApply (reads the recorded GUID; never deletes Microsoft files)."
  }
  "Backup" {
    Require-Admin
    $dir = New-Backup "manual_backup"
    Write-Host "Backup complete. No boot entry or file was changed."
  }
  "Stage" {
    Require-Admin
    if (-not $ConfirmApply) { throw "Stage writes to the ESP. Re-run with -ConfirmApply after reviewing the Plan." }
    $drive = Normalize-Drive $EspDrive
    if (-not $drive) { throw "Specify -EspDrive S: where the ESP is mounted (mountvol S: /S)." }
    if (-not (Test-Path "$drive\EFI\Microsoft\Boot\bootmgfw.efi")) { throw "Refusing: $drive does not look like the Windows ESP (EFI\Microsoft\Boot\bootmgfw.efi not found)." }
    $srcBoot = Join-Path $ReleaseDir "EFI\BOOT\BOOTX64.EFI"
    $srcRog = Join-Path $ReleaseDir "EFI\ROG"
    foreach ($p in @($srcBoot, (Join-Path $srcRog "RogBoot.efi"), (Join-Path $srcRog "ROG_ANIMATION.ROGPAK"), (Join-Path $srcRog "config.ini"))) {
      if (-not (Test-Path $p)) { throw "Missing release file: $p" }
    }
    $cfg = Get-Content (Join-Path $srcRog "config.ini") -Raw
    if ($cfg -notmatch "(?im)^\s*BootMode\s*=\s*Chainload\s*$") { Write-Warning "Release config.ini is not BootMode=Chainload. Edit it (or use config.chainload.sample.ini) before staging for formal boot." }
    Require-Confirm "STAGE"
    $dstRog = Join-Path "$drive\" "EFI\ROG"
    New-Item -ItemType Directory -Path $dstRog -Force | Out-Null
    foreach ($name in @("RogBoot.efi", "ROG_ANIMATION.ROGPAK", "config.ini")) {
      Copy-Item -Path (Join-Path $srcRog $name) -Destination (Join-Path $dstRog $name) -Force
    }
    # Also place BOOTX64.EFI under \EFI\ROG for recovery / UEFI Shell launches; do not touch \EFI\BOOT or \EFI\Microsoft.
    Copy-Item -Path $srcBoot -Destination (Join-Path $dstRog "BOOTX64.EFI") -Force
    foreach ($name in @("RogBoot.efi", "ROG_ANIMATION.ROGPAK", "config.ini")) {
      $h1 = Get-FileSha256 (Join-Path $srcRog $name)
      $h2 = Get-FileSha256 (Join-Path $dstRog $name)
      if ($h1 -ne $h2) { throw "Hash mismatch after copy: $name" }
      Write-Host "Staged OK $name ($h1)"
    }
    Write-Host "Only $dstRog was written. \EFI\Microsoft and \EFI\BOOT were not touched."
  }
  "Install" {
    Require-Admin
    if (-not $ConfirmApply) { throw "Install changes NVRAM BootOrder. Run -Action Plan, then re-run with -ConfirmApply." }
    if (Test-Path $StateFile) { throw "A recorded ROG deployment already exists ($StateFile). Run -Action Uninstall first if you want to reinstall." }
    if ($EspDrive) {
      $d = Verify-StagedFiles $EspDrive
      Write-Host "Staged files on $d verified against Release."
    } else {
      Write-Warning "No -EspDrive supplied; could not verify ESP files. Ensure \EFI\ROG\RogBoot.efi was staged before rebooting."
    }
    Require-Confirm "INSTALL"
    $backupDir = New-Backup "pre_install"
    $copyOut = Invoke-Bcd @("/copy", "{bootmgr}", "/d", $EntryDescription)
    if ($copyOut -notmatch "\{[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\}") { throw "Could not parse new entry GUID from bcdedit /copy output: $copyOut" }
    $guid = $Matches[0]
    Write-Host "Created firmware entry copy: $guid"
    try {
      Invoke-Bcd @("/set", $guid, "path", $TargetRelative) | Out-Null
      Invoke-Bcd @("/set", "{fwbootmgr}", "displayorder", $guid, "/addfirst") | Out-Null
    } catch {
      Write-Warning "Install failed midway; attempting to delete the partial entry $guid"
      try { Invoke-Bcd @("/delete", $guid) | Out-Null } catch { Write-Warning "Could not delete partial entry $guid : $_" }
      throw
    }
    $state = [ordered]@{
      created_at = (Get-Date).ToString("o")
      entry_guid = $guid
      description = $EntryDescription
      path = $TargetRelative
      backup_dir = $backupDir
      esp_drive_used = $EspDrive
      uninstall_command = "powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Action Uninstall -ConfirmApply"
    }
    if (-not (Test-Path $BackupRoot)) { New-Item -ItemType Directory -Path $BackupRoot | Out-Null }
    $state | ConvertTo-Json | Set-Content -Path $StateFile -Encoding UTF8
    Write-Host "Installed. New entry $guid ($EntryDescription) is first in firmware BootOrder. Existing entries were not edited."
    Write-Host "State saved: $StateFile ; backup: $backupDir"
    Write-Host "Next reboot should run ROG animation then chain-load the original Windows Boot Manager."
    Write-Host "Rollback at any time: $($state.uninstall_command)"
  }
  "Status" {
    Write-Host "State file: $StateFile"
    if (Test-Path $StateFile) { Get-Content $StateFile -Raw } else { Write-Host "No ROG deployment recorded." }
    try {
      $out = & (Get-CmdPath "bcdedit.exe") /enum firmware 2>&1
      Write-Host "`nFirmware entries containing '$EntryDescription' or 'Windows Boot Manager':"
      $out | Select-String -Pattern $EntryDescription, "Windows Boot Manager", "bootmgfw", "RogBoot" | ForEach-Object { Write-Host $_ }
    } catch { Write-Warning "Could not run bcdedit: $_" }
  }
  "Uninstall" {
    Require-Admin
    if (-not $ConfirmApply) { throw "Uninstall deletes the recorded ROG entry. Re-run with -ConfirmApply." }
    if (-not (Test-Path $StateFile)) { throw "State file not found: $StateFile. Use bcdedit manually only after reading docs/RECOVERY_GUIDE.md." }
    $state = Get-Content $StateFile -Raw | ConvertFrom-Json
    if ($state.entry_guid -notmatch "^\{[0-9a-fA-F-]{36}\}$") { throw "State file entry_guid is invalid: $($state.entry_guid)" }
    Require-Confirm "UNINSTALL"
    Invoke-Bcd @("/delete", $state.entry_guid) | Out-Null
    Write-Host "Deleted firmware entry $($state.entry_guid) ($($state.description)). Original Windows Boot Manager entry and files are untouched."
    if ($RemoveFiles) {
      $drive = Normalize-Drive $EspDrive
      if (-not $drive) { throw "Entry deleted, but -RemoveFiles needs -EspDrive S: to remove \EFI\ROG." }
      $target = Join-Path "$drive\" "EFI\ROG"
      if (-not (Test-Path (Join-Path "$drive\" "EFI\Microsoft\Boot\bootmgfw.efi"))) { throw "Entry deleted, but $drive does not look like the Windows ESP; files not removed." }
      if ($target -match "\\EFI\\ROG$") { Remove-Item -Path $target -Recurse -Force; Write-Host "Removed $target (Microsoft files untouched)." }
    } else {
      Write-Host "Files under \EFI\ROG were kept (pass -RemoveFiles -EspDrive S: to delete only that folder)."
    }
    Remove-Item -Path $StateFile -Force
    Write-Host "Uninstall complete. Next boot uses the original firmware BootOrder."
  }
}
