<#
.SYNOPSIS
  Read-only environment / hardware check on Windows (does not modify firmware, NVRAM, ESP or BitLocker).
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Scripts\verify_environment.ps1 -IncludeHardware -JsonOut environment.json
#>
param(
  [string]$Edk2Root = $(if ($env:EDK2_ROOT) { $env:EDK2_ROOT } else { "C:\edk2" }),
  [switch]$IncludeHardware,
  [string]$JsonOut = ""
)
$ErrorActionPreference = "Continue"
$projectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$rows = @()
function Add-Check([string]$status, [string]$name, [string]$detail) {
  $script:rows += [pscustomobject]@{ status = $status; name = $name; detail = $detail }
  Write-Host ("{0,-5} {1,-30} {2}" -f $status, $name, $detail)
}
function Check-Cmd([string]$name, [string]$exe, [string]$level) {
  $c = Get-Command $exe -ErrorAction SilentlyContinue
  if ($c) { Add-Check "PASS" $name $c.Source } else { Add-Check $level $name "not found" }
}
Check-Cmd "PowerShell" "powershell" "FAIL"
Check-Cmd "python" "python" "WARN"
Check-Cmd "ffmpeg" "ffmpeg" "WARN"
Check-Cmd "ffprobe" "ffprobe" "WARN"
Check-Cmd "git" "git" "WARN"
Check-Cmd "qemu-system-x86_64" "qemu-system-x86_64" "WARN"
if (Test-Path (Join-Path $Edk2Root "edksetup.bat")) {
  Add-Check "PASS" "EDK II tree" $Edk2Root
  $genfw = Join-Path $Edk2Root "BaseTools\Source\C\bin\GenFw.exe"
  if (Test-Path $genfw) { Add-Check "PASS" "EDK II BaseTools" "GenFw.exe present" } else { Add-Check "WARN" "EDK II BaseTools" "not built yet (run build.ps1 with -RebuildBaseTools)" }
} else { Add-Check "WARN" "EDK II tree" "edksetup.bat not found at $Edk2Root (only needed to rebuild EFI)" }
foreach ($f in @("Assets\ROG_ANIMATION.ROGPAK", "Input\2643.mp4", "Release\EFI\BOOT\BOOTX64.EFI", "Release\EFI\ROG\RogBoot.efi", "Release\EFI\ROG\ROG_ANIMATION.ROGPAK", "Release\EFI\ROG\config.ini")) {
  $p = Join-Path $projectRoot $f
  if (Test-Path $p) { Add-Check "PASS" "project:$f" ("{0} bytes" -f (Get-Item $p).Length) } else { Add-Check "WARN" "project:$f" "missing" }
}
if ($IncludeHardware) {
  Write-Host "`n=== Read-only hardware / platform inventory ==="
  try {
    $bb = Get-CimInstance Win32_BaseBoard -ErrorAction Stop
    Add-Check "INFO" "Baseboard" ("{0} {1} | Product={2} | Version={3} | Serial={4}" -f $bb.Manufacturer, $bb.Product, $bb.Product, $bb.Version, $bb.SerialNumber)
  } catch { Add-Check "WARN" "Baseboard" $_.Exception.Message }
  try {
    $bios = Get-CimInstance Win32_BIOS -ErrorAction Stop
    Add-Check "INFO" "BIOS" ("{0} {1} | SMBIOS={2} | ReleaseDate={3}" -f $bios.Manufacturer, $bios.SMBIOSBIOSVersion, $bios.SMBIOSMajorVersion, $bios.ReleaseDate)
  } catch { Add-Check "WARN" "BIOS" $_.Exception.Message }
  try {
    $cs = Get-CimInstance Win32_ComputerSystem -ErrorAction Stop
    Add-Check "INFO" "Computer" ("{0} {1} | UEFI={2}" -f $cs.Manufacturer, $cs.Model, $cs.BootupState)
    Add-Check "INFO" "Firmware type" ("{0}" -f $env:firmware_type)
  } catch { Add-Check "WARN" "Computer" $_.Exception.Message }
  try {
    $sb = Confirm-SecureBootUEFI -ErrorAction Stop
    Add-Check "INFO" "SecureBootUEFI" ("{0}" -f $sb)
  } catch { Add-Check "WARN" "SecureBootUEFI" $_.Exception.Message }
  try {
    Get-CimInstance Win32_VideoController -ErrorAction Stop | ForEach-Object { Add-Check "INFO" "GPU" ("{0} | Driver {1} | Current {2}x{3} @ {4}Hz" -f $_.Name, $_.DriverVersion, $_.CurrentHorizontalResolution, $_.CurrentVerticalResolution, $_.CurrentRefreshRate) }
  } catch { Add-Check "WARN" "GPU" $_.Exception.Message }
  try {
    $sysDrive = $env:SystemDrive
    $vol = Get-BitLockerVolume -MountPoint $sysDrive -ErrorAction Stop
    Add-Check "INFO" "BitLocker($sysDrive)" ("Status={0} | ProtectionStatus={1} | EncryptionMethod={2}" -f $vol.VolumeStatus, $vol.ProtectionStatus, $vol.EncryptionMethod)
  } catch { Add-Check "WARN" "BitLocker" ("Could not read Get-BitLockerVolume: {0}" -f $_.Exception.Message) }
  try { Add-Check "INFO" "Bcdedit firmware" ("Windows Boot Manager entry present: " + [bool](& bcdedit /enum '{fwbootmgr}' 2>$null)) } catch { Add-Check "WARN" "Bcdedit firmware" $_.Exception.Message }
}
$fail = @($rows | Where-Object { $_.status -eq "FAIL" }).Count
Write-Host "`nSUMMARY: FAIL=$fail WARN=$(@($rows | Where-Object { $_.status -eq 'WARN' }).Count)"
if ($JsonOut) {
  [pscustomobject]@{ generated_at = (Get-Date).ToString("o"); computer = $env:COMPUTERNAME; rows = $rows } | ConvertTo-Json -Depth 4 | Set-Content -Path $JsonOut -Encoding UTF8
  Write-Host "JSON written: $JsonOut"
}
if ($fail -gt 0) { exit 1 }
