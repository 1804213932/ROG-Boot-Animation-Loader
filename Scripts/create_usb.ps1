<#
.SYNOPSIS
  Create a bootable FAT32 ROG test USB stick from Release\EFI (Windows, destructive to the selected USB disk only).
.DESCRIPTION
  The selected disk MUST be a non-system USB disk. By default only prints the plan (-DryRun).
  Writing requires -Apply AND typing the confirmation word FORMAT.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Scripts\create_usb.ps1 -DiskNumber 2 -DryRun
  powershell -ExecutionPolicy Bypass -File Scripts\create_usb.ps1 -DiskNumber 2 -Apply
#>
param(
  [int]$DiskNumber = -1,
  [switch]$DryRun,
  [switch]$Apply
)
$ErrorActionPreference = "Stop"
if ($DiskNumber -lt 0) { throw "Specify -DiskNumber <N> (see Get-Disk). Use -DryRun first." }
if ($Apply -and $DryRun) { throw "Use either -DryRun or -Apply, not both." }
$projectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$releaseEfi = Join-Path $projectRoot "Release\EFI"
foreach ($rel in @("BOOT\BOOTX64.EFI", "ROG\RogBoot.efi", "ROG\ROG_ANIMATION.ROGPAK", "ROG\config.ini")) {
  if (-not (Test-Path (Join-Path $releaseEfi $rel))) { throw "Missing Release\EFI\$rel" }
}
$disk = Get-Disk -Number $DiskNumber -ErrorAction Stop
Write-Host "Target disk #$($disk.Number): FriendlyName='$($disk.FriendlyName)' BusType=$($disk.BusType) Size=$([math]::Round($disk.Size/1GB,2))GB PartitionStyle=$($disk.PartitionStyle) IsSystem=$($disk.IsSystem) IsBoot=$($disk.IsBoot)"
if ($disk.IsSystem -or $disk.IsBoot) { throw "Refusing to touch a system/boot disk." }
if ($disk.BusType -ne "USB") { throw "Refusing: disk $DiskNumber BusType is '$($disk.BusType)', not USB." }
Write-Host "Planned actions:"
Write-Host "  1) Clear disk $DiskNumber and create one MBR/FAT32 primary partition (label ROGTEST, 64 MB..32 GB)"
Write-Host "  2) Copy Release\EFI -> <USB>:\EFI (BOOTX64.EFI, RogBoot.efi, ROG_ANIMATION.ROGPAK, config.ini)"
Write-Host "  3) Verify files and print SHA-256; safe removal ejection"
if ($DryRun -or -not $Apply) {
  Write-Host "`nDry run only. Re-run with -Apply to write. Nothing was changed."
  return
}
if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw "Administrator PowerShell is required for -Apply."
}
$reply = Read-Host "Type FORMAT to erase USB disk #$DiskNumber ('$($disk.FriendlyName)')"
if ($reply -cne "FORMAT") { Write-Host "Aborted; nothing was changed."; return }

Clear-Disk -Number $DiskNumber -RemoveData -RemoveOEM -Confirm:$false -ErrorAction Stop
Start-Sleep -Seconds 1
New-Partition -DiskNumber $DiskNumber -UseMaximumSize -AssignDriveLetter -ErrorAction Stop | Out-Null
Start-Sleep -Seconds 2
$vol = Get-Partition -DiskNumber $DiskNumber | Where-Object { $_.DriveLetter } | Select-Object -First 1
if (-not $vol) { throw "No drive letter assigned after partitioning." }
$drive = "$($vol.DriveLetter):"
Format-Volume -DriveLetter $vol.DriveLetter -FileSystem FAT32 -NewFileSystemLabel "ROGTEST" -Confirm:$false -Force | Out-Null
Copy-Item -Path (Join-Path $releaseEfi "*") -Destination "$drive\" -Recurse -Force
$expected = @("EFI\BOOT\BOOTX64.EFI", "EFI\ROG\RogBoot.efi", "EFI\ROG\ROG_ANIMATION.ROGPAK", "EFI\ROG\config.ini")
foreach ($rel in $expected) {
  $dst = Join-Path "$drive\" $rel
  $src = Join-Path $releaseEfi $rel
  if (-not (Test-Path $dst)) { throw "Copy verification failed: missing $dst" }
  $h1 = (Get-FileHash $src -Algorithm SHA256).Hash; $h2 = (Get-FileHash $dst -Algorithm SHA256).Hash
  if ($h1 -ne $h2) { throw "Copy verification failed: hash mismatch for $rel" }
  Write-Host ("OK {0}  {1}" -f $rel, $h2)
}
Write-Host "`nUSB test disk ready at $drive. Insert into the target PC, power on, press F12, choose the UEFI USB device."
Write-Host "Demo mode never modifies internal ESP, BootOrder or Secure Boot keys."
