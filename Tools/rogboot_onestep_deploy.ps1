<#
.SYNOPSIS
  One-step formal deployment / in-place ESP update launcher for ROG Boot Animation Loader.

.DESCRIPTION
  Double-click "一键部署Windows链式启动.cmd" (recommended), or run this script from
  PowerShell. Behavior:
    * Fresh machine (no DeploymentBackups\rogboot_deploy_state.json):
        - requests administrator elevation via UAC when needed;
        - checks UEFI firmware and SHA-256 of core Release files;
        - builds a Chainload release snapshot under DeploymentBackups from
          config.chainload.sample.ini (1920x1080, DisplayMode=1080p, DirtyRect=1,
          Debug.Enabled=0, Target=HackBGRT) without modifying Release\;
        - asks ONE confirmation (type DEPLOY) covering BitLocker and Secure Boot;
        - backs up firmware boot entries, mounts the ESP, copies ONLY \EFI\ROG\*,
          verifies hashes, adds ONE "ROG Boot Animation Loader" entry first in
          BootOrder, unmounts the ESP and saves state/log.
    * Existing deployment (state file exists), or -Update:
        - updates ONLY the files under \EFI\ROG\ on the ESP in place using the new
          Release (new RogBoot.efi + config.ini from config.chainload.sample.ini);
        - does NOT touch BootOrder/NVRAM and keeps the existing ROG boot entry;
        - backs up the previous ESP config.ini before overwriting;
        - asks ONE confirmation (type UPDATE).
    * -Uninstall removes the recorded ROG firmware entry (keeps \EFI\ROG files).
    * -Status shows state/entries; -DryRun is read-only preflight (no admin needed).

  It NEVER modifies \EFI\Microsoft, BCD, existing boot entries, Secure Boot keys,
  BitLocker/TPM or firmware settings. It will NOT disable Secure Boot. If Secure Boot
  is enabled, the currently unsigned RogBoot.efi will be rejected by the firmware unless
  you have arranged a trusted signature (or knowingly accept that the new entry fails
  and firmware falls back to the next BootOrder entry).

  This script wraps Tools\rogboot_deploy.ps1. Fresh deployment and in-place ESP update
  have been exercised on Windows 11 + B760M; always keep DeploymentBackups and read
  docs\INSTALL_GUIDE.md before using it.

.PARAMETER DryRun
  Read-only preflight: prints checks and what would happen, changes nothing, needs no admin.

.PARAMETER Update
  Update files under \EFI\ROG\ in place for an existing deployment (no NVRAM change).
  Automatically selected if a deployment state file already exists.

.PARAMETER Uninstall
  Removes the recorded ROG firmware boot entry (keeps \EFI\ROG files on the ESP).

.PARAMETER Status
  Shows deployment state and matching firmware entries (read-only).

.PARAMETER KeepConfig
  Use the existing Release\EFI\ROG\config.ini for the staging snapshot instead of the
  Chainload sample (it must already contain BootMode=Chainload).

.PARAMETER NoPause
  Do not pause at the end (for automation/log collection).
#>
[CmdletBinding()]
param(
  [switch]$DryRun,
  [switch]$Update,
  [switch]$Uninstall,
  [switch]$Status,
  [switch]$KeepConfig,
  [switch]$NoPause
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$projectRoot = Split-Path -Parent $scriptDir
$releaseDir = Join-Path $projectRoot "Release"
$backupRoot = Join-Path $projectRoot "DeploymentBackups"
$deployScript = Join-Path $scriptDir "rogboot_deploy.ps1"
$stateFile = Join-Path $backupRoot "rogboot_deploy_state.json"
$entryName = "ROG Boot Animation Loader"
$targetPath = "\EFI\ROG\RogBoot.efi"
$sampleConfig = Join-Path $releaseDir "EFI\ROG\config.chainload.sample.ini"
$releaseConfig = Join-Path $releaseDir "EFI\ROG\config.ini"
$manifestPath = Join-Path $releaseDir "SHA256SUMS.txt"

function Test-Admin {
  $id = [Security.Principal.WindowsIdentity]::GetCurrent()
  return ([Security.Principal.WindowsPrincipal]$id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Pause-Exit([int]$code) {
  if (-not $NoPause) { Read-Host "按 Enter 关闭窗口" | Out-Null }
  exit $code
}

function Get-FileSha256([string]$path) {
  $sha = [System.Security.Cryptography.SHA256]::Create()
  $fs = [System.IO.File]::OpenRead($path)
  try { return ([BitConverter]::ToString($sha.ComputeHash($fs))).Replace("-", "").ToLowerInvariant() }
  finally { $fs.Dispose(); $sha.Dispose() }
}

function Test-UefiFirmware {
  try {
    $fw = (Get-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control" -Name "PEFirmwareType" -ErrorAction Stop).PEFirmwareType
    return ([int]$fw -eq 2)
  } catch {
    return ($env:firmware_type -eq "UEFI")
  }
}

function Get-SecureBootState {
  try {
    $v = (Get-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State" -Name "UEFISecureBootEnabled" -ErrorAction Stop).UEFISecureBootEnabled
    return [int]$v
  } catch {
    return $null
  }
}

function Test-CoreReleaseHashes {
  if (-not (Test-Path -LiteralPath $manifestPath)) {
    throw "未找到 Release\SHA256SUMS.txt，请确认 Release 目录完整。"
  }
  $manifest = @{}
  Get-Content -LiteralPath $manifestPath -Encoding ASCII | ForEach-Object {
    if ($_ -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
      $rel = $Matches[2].Trim().Replace('\', '/')
      $manifest[$rel] = $Matches[1].ToLower()
    }
  }
  $core = @("EFI/ROG/RogBoot.efi", "EFI/ROG/ROG_ANIMATION.ROGPAK", "EFI/BOOT/BOOTX64.EFI")
  foreach ($rel in $core) {
    $path = Join-Path $releaseDir ($rel.Replace('/', '\'))
    if (-not (Test-Path -LiteralPath $path)) { throw "Release 缺少文件: $rel" }
    if (-not $manifest.ContainsKey($rel)) { throw "SHA256SUMS.txt 缺少条目: $rel" }
    $got = Get-FileSha256 $path
    if ($got -ne $manifest[$rel]) { throw "Release 文件哈希不匹配: $rel`n  期望 $($manifest[$rel])`n  实际 $got" }
  }
  Write-Host "Release 核心文件 SHA-256 校验通过（RogBoot.efi / ROG_ANIMATION.ROGPAK / BOOTX64.EFI）。" -ForegroundColor Green
}

function Get-Preflight {
  if (-not (Test-Path -LiteralPath $deployScript)) { throw "缺少 Tools\rogboot_deploy.ps1。" }
  if (-not (Test-Path -LiteralPath $sampleConfig)) { throw "缺少 Release\EFI\ROG\config.chainload.sample.ini。" }
  if (-not (Test-Path -LiteralPath $releaseConfig)) { throw "缺少 Release\EFI\ROG\config.ini。" }
  if (-not (Test-UefiFirmware)) { throw "当前系统不是 UEFI 启动（PEFirmwareType != 2）。本部署仅支持 UEFI + GPT Windows 11。" }
  $stateExists = Test-Path -LiteralPath $stateFile
  if ($Update) {
    if (-not $stateExists) { throw "指定了 -Update，但未找到已有部署记录: $stateFile`n请先运行全新部署。" }
    $st = Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json
    if ($st.entry_guid -notmatch "^\{[0-9a-fA-F-]{36}\}$") { throw "部署状态文件 entry_guid 无效: $($st.entry_guid)" }
  } else {
    if ($stateExists) { throw "检测到已有部署记录但未进入更新模式（内部错误）。" }
  }
  Test-CoreReleaseHashes
  $cfgName = if ($KeepConfig) { $releaseConfig } else { $sampleConfig }
  $cfg = Get-Content -LiteralPath $cfgName -Raw
  if ($cfg -notmatch "(?im)^\s*BootMode\s*=\s*Chainload\s*$") { throw "配置文件不是 BootMode=Chainload: $cfgName" }
  $targetLine = ""
  if ($cfg -match "(?im)^\s*Target\s*=\s*(.+?)\s*$") { $targetLine = $Matches[1].Trim() }
  $sb = Get-SecureBootState
  return [pscustomobject]@{
    Admin       = (Test-Admin)
    SecureBoot  = $sb
    Uefi        = $true
    ReleaseDir  = $releaseDir
    ProjectRoot = $projectRoot
    Target      = $targetLine
  }
}

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host " ROG Boot Animation Loader - Windows 链式启动一键部署/更新工具" -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan

if ($Status) {
  & $deployScript -Action Status
  Pause-Exit 0
}

if ($Uninstall) {
  if (-not (Test-Admin)) {
    Write-Host "正在请求管理员权限（UAC）..." -ForegroundColor Yellow
    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"", "-Uninstall")
    if ($NoPause) { $argList += "-NoPause" }
    Start-Process -FilePath "powershell.exe" -Verb RunAs -ArgumentList ($argList -join " ") | Out-Null
    exit 0
  }
  if (-not (Test-Path -LiteralPath $stateFile)) {
    Write-Host "未找到部署记录: $stateFile" -ForegroundColor Red
    Pause-Exit 1
  }
  Write-Host "当前部署状态:" -ForegroundColor Yellow
  Get-Content -LiteralPath $stateFile -Raw
  Write-Host ""
  $reply = Read-Host "输入 UNINSTALL 移除 ROG 固件启动项（ESP 上 \EFI\ROG 文件会保留）；其他输入取消"
  if ($reply -cne "UNINSTALL") {
    Write-Host "已取消，未做任何更改。" -ForegroundColor Yellow
    Pause-Exit 1
  }
  try {
    & $deployScript -Action Uninstall -ConfirmApply -AssumeConfirmed
    Write-Host "卸载完成：原 Windows Boot Manager 恢复为第一启动项；ESP 上 \EFI\ROG 文件保留。" -ForegroundColor Green
    Pause-Exit 0
  } catch {
    Write-Host "卸载失败: $_" -ForegroundColor Red
    Pause-Exit 1
  }
}

# Existing deployment -> in-place ESP file update; fresh machine -> full deploy.
if ((Test-Path -LiteralPath $stateFile) -and (-not $Update)) {
  $Update = $true
  Write-Host "检测到已有部署记录，本次以【更新模式】运行：只更新 ESP 上的 \EFI\ROG 文件，不改启动项/NVRAM。" -ForegroundColor Yellow
}

try {
  $pre = Get-Preflight
} catch {
  Write-Host "预检查失败: $_" -ForegroundColor Red
  Pause-Exit 1
}

if ($DryRun) {
  $modeText = if ($Update) { "UPDATE existing deployment (in-place ESP files only, no NVRAM change)" } else { "FRESH deploy (mount ESP + write \\EFI\\ROG + add one BootOrder entry)" }
  Write-Host ""
  Write-Host "READ-ONLY DRY RUN（不做任何修改）" -ForegroundColor Cyan
  Write-Host "  Mode           : $modeText"
  Write-Host "  Project        : $projectRoot"
  Write-Host "  Release        : $releaseDir"
  Write-Host "  Admin shell    : $($pre.Admin)（真正写入时会自动请求 UAC 管理员权限）"
  Write-Host "  Firmware       : UEFI"
  Write-Host "  Secure Boot    : $(if ($null -eq $pre.SecureBoot) { '未知/查询被拒绝' } else { $pre.SecureBoot })"
  Write-Host "  Chainload Target: $($pre.Target)（来自 $(if ($KeepConfig) { 'Release config.ini' } else { 'config.chainload.sample.ini' })）"
  Write-Host "  Config action  : $(if ($KeepConfig) { '使用当前 Release config.ini' } else { '使用 config.chainload.sample.ini 生成临时发布快照，不改 Release 原件' })"
  if ($Update) {
    Write-Host "  将执行         : 生成 Chainload 临时快照 -> 挂载 ESP -> 备份原 ESP config.ini -> Stage 覆盖 \EFI\ROG 文件并校验 SHA-256 -> 卸载 ESP 盘符（不修改 NVRAM/启动项）"
  } else {
    Write-Host "  将执行         : Backup -> 生成 Chainload 临时快照 -> 挂载 ESP 到空闲盘符 -> Stage（仅写 \EFI\ROG） -> Install（新增 1 个启动项置顶） -> 卸载 ESP 盘符"
  }
  Write-Host "  不会执行       : 不修改 \EFI\Microsoft / BCD / 原 Windows 启动项 / Secure Boot / BitLocker / BIOS"
  Write-Host "  回滚命令       : powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Uninstall"
  Write-Host ""
  Write-Host "DRY RUN 完成，未修改任何文件或 NVRAM。" -ForegroundColor Green
  Pause-Exit 0
}

if (-not (Test-Admin)) {
  Write-Host "真正写入需要管理员权限，正在启动 UAC 提权窗口..." -ForegroundColor Yellow
  $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
  if ($Update) { $argList += "-Update" }
  if ($KeepConfig) { $argList += "-KeepConfig" }
  if ($NoPause) { $argList += "-NoPause" }
  try {
    Start-Process -FilePath "powershell.exe" -Verb RunAs -ArgumentList ($argList -join " ") | Out-Null
  } catch {
    Write-Host "UAC 提权被取消或失败: $_" -ForegroundColor Red
    Pause-Exit 1
  }
  exit 0
}

if ($KeepConfig) {
  $cur = Get-Content -LiteralPath $releaseConfig -Raw
  if ($cur -notmatch "(?im)^\s*BootMode\s*=\s*Chainload\s*$") {
    Write-Host "已指定 -KeepConfig，但 Release\EFI\ROG\config.ini 不是 BootMode=Chainload。已中止。" -ForegroundColor Red
    Pause-Exit 1
  }
}

$confirmWord = if ($Update) { "UPDATE" } else { "DEPLOY" }
Write-Host ""
if ($Update) {
  Write-Host "即将更新现有部署（需要你确认）：" -ForegroundColor Yellow
  Write-Host "  [1] 在 DeploymentBackups 生成新的 Chainload 发布快照（Target=$($pre.Target) / 1920x1080 / Debug.Enabled=0），不修改 Release 原件"
  Write-Host "  [2] 挂载 Windows ESP，备份现有 \EFI\ROG\config.ini 到 DeploymentBackups\"
  Write-Host "  [3] 仅覆盖 ESP 上的 \EFI\ROG\ 文件（RogBoot.efi / ROG_ANIMATION.ROGPAK / config.ini / BOOTX64.EFI）并校验 SHA-256"
  Write-Host "  [4] 不新增或修改任何固件启动项；现有 '$entryName' 启动项保持不动"
  Write-Host "  [5] 不会修改 \EFI\Microsoft、BCD、原 Windows Boot Manager 或任何安全启动/BitLocker 设置"
} else {
  Write-Host "即将进行正式部署（需要你确认）：" -ForegroundColor Yellow
  Write-Host "  [1] 备份现有固件启动项到 DeploymentBackups\"
  Write-Host "  [2] 在 DeploymentBackups 生成 Chainload 发布快照（Target=$($pre.Target) / 1920x1080 / DisplayMode=1080p / Debug.Enabled=0），不修改 Release 原件"
  Write-Host "  [3] 挂载 Windows ESP，仅复制文件到 ESP 的 \EFI\ROG\ 目录并校验 SHA-256"
  Write-Host "  [4] 新增一个名为 '$entryName' 的固件启动项并放到 BootOrder 最前"
  Write-Host "  [5] 不会修改 \EFI\Microsoft、BCD、原 Windows Boot Manager 或任何安全启动/BitLocker 设置"
}
Write-Host ""
Write-Host "操作前请确认：" -ForegroundColor Yellow
Write-Host "  1) 已备份 Windows BitLocker 恢复密钥，并确认可以找到/输入它。"
Write-Host "  2) 已处理 Secure Boot：若固件开启 Secure Boot，未签名的 RogBoot.efi 会被拒绝加载。"
if ($null -ne $pre.SecureBoot) {
  if ($pre.SecureBoot -eq 1) {
    Write-Host "  [!] 当前系统检测到 Secure Boot = 1（已启用）。除非已取得受信任签名，否则请勿继续，或明确接受新启动项被固件拒绝后回退 Windows。" -ForegroundColor Red
  } else {
    Write-Host "  [i] 当前系统检测到 Secure Boot = 0（已关闭）。" -ForegroundColor Green
  }
} else {
  Write-Host "  [i] 无法读取 Secure Boot 状态；请自行确认。" -ForegroundColor Yellow
}
Write-Host ""
$answer = Read-Host "确认继续请输入 $confirmWord（区分大小写；其他输入取消）"
if ($answer -cne $confirmWord) {
  Write-Host "已取消，未做任何更改。" -ForegroundColor Yellow
  Pause-Exit 1
}

if (-not (Test-Path -LiteralPath $backupRoot)) { New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null }
$stamp = Get-Date -Format "yyyyMMdd_HHmmss"
$prefix = if ($Update) { "onestep_update" } else { "onestep_deploy" }
$transcriptPath = Join-Path $backupRoot ("{0}_{1}.log" -f $prefix, $stamp)
$transcriptStarted = $false
$exitCode = 1
$drive = $null
$mounted = $false
$mountvol = Join-Path $env:SystemRoot "System32\mountvol.exe"

try {
  Start-Transcript -Path $transcriptPath -Force | Out-Null
  $transcriptStarted = $true
  Write-Host "操作日志: $transcriptPath" -ForegroundColor Cyan

  # 1) Build a Chainload release snapshot under DeploymentBackups (Release files stay untouched).
  $stageRelease = Join-Path $backupRoot ("{0}_chainload_release" -f $stamp)
  $stageRog = Join-Path $stageRelease "EFI\ROG"
  $stageBoot = Join-Path $stageRelease "EFI\BOOT"
  New-Item -ItemType Directory -Path $stageRog -Force | Out-Null
  New-Item -ItemType Directory -Path $stageBoot -Force | Out-Null
  Copy-Item -LiteralPath (Join-Path $releaseDir "EFI\BOOT\BOOTX64.EFI") -Destination (Join-Path $stageBoot "BOOTX64.EFI") -Force
  Copy-Item -LiteralPath (Join-Path $releaseDir "EFI\ROG\RogBoot.efi") -Destination (Join-Path $stageRog "RogBoot.efi") -Force
  Copy-Item -LiteralPath (Join-Path $releaseDir "EFI\ROG\ROG_ANIMATION.ROGPAK") -Destination (Join-Path $stageRog "ROG_ANIMATION.ROGPAK") -Force
  if ($KeepConfig) {
    Copy-Item -LiteralPath $releaseConfig -Destination (Join-Path $stageRog "config.ini") -Force
    Write-Host "按 -KeepConfig 使用当前 Release\EFI\ROG\config.ini 生成快照。" -ForegroundColor Green
  } else {
    Copy-Item -LiteralPath $sampleConfig -Destination (Join-Path $stageRog "config.ini") -Force
    Write-Host "已按 config.chainload.sample.ini 生成 Chainload 发布快照（Release 原件未改）。" -ForegroundColor Green
  }
  Write-Host "发布快照: $stageRelease" -ForegroundColor Cyan

  # 2) Backup firmware entries only when adding a new boot entry.
  if (-not $Update) {
    & $deployScript -Action Backup -ReleaseDir $stageRelease
  }

  # 3) Pick a free drive letter and mount ESP.
  $used = @{}
  Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue | ForEach-Object { $used[$_.Name.ToUpper() + ":"] = $true }
  foreach ($letter in @("S:", "Z:", "Y:", "X:", "W:", "V:", "U:", "T:", "R:", "Q:", "P:", "O:", "N:", "M:")) {
    if (-not $used.ContainsKey($letter) -and -not (Test-Path -LiteralPath ($letter + "\"))) {
      $drive = $letter
      break
    }
  }
  if (-not $drive) { throw "没有找到可用的空闲盘符来临时挂载 ESP（请先断开不需要的网络盘）。" }
  Write-Host "临时挂载 ESP 到 $drive ..." -ForegroundColor Cyan
  $mountOut = & $mountvol $drive /S 2>&1
  if ($LASTEXITCODE -ne 0) { throw "mountvol $drive /S 失败: $(($mountOut | Out-String).Trim())" }
  $mounted = $true

  $bootMgr = Join-Path ($drive + "\") "EFI\Microsoft\Boot\bootmgfw.efi"
  if (-not (Test-Path -LiteralPath $bootMgr)) {
    throw "$drive 上未找到 EFI\Microsoft\Boot\bootmgfw.efi，拒绝写入（可能不是 Windows ESP 或挂载失败）。"
  }
  Write-Host "ESP 已挂载并确认包含 Windows Boot Manager: $bootMgr" -ForegroundColor Green

  # 4) Stage files; fresh deploy additionally adds the BootOrder entry.
  if ($Update) {
    $espConfig = Join-Path ($drive + "\") "EFI\ROG\config.ini"
    if (Test-Path -LiteralPath $espConfig) {
      $cfgBackup = Join-Path $backupRoot ("{0}_esp_config_before_update.ini" -f $stamp)
      Copy-Item -LiteralPath $espConfig -Destination $cfgBackup -Force
      Write-Host "已备份 ESP 原 config.ini -> $cfgBackup" -ForegroundColor Green
    }
    & $deployScript -Action Stage -EspDrive $drive -ReleaseDir $stageRelease -ConfirmApply -AssumeConfirmed
    $state = Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json
    Write-Host ""
    Write-Host "更新成功！ESP 上的 \EFI\ROG\ 文件已替换为最新版本（含 Target=$($pre.Target) 的新配置）。" -ForegroundColor Green
    Write-Host "现有固件启动项保持不变: $($state.entry_guid) ($entryName)" -ForegroundColor Green
    Write-Host "发布快照: $stageRelease" -ForegroundColor Green
    Write-Host "日志文件: $transcriptPath" -ForegroundColor Green
  } else {
    & $deployScript -Action Stage -EspDrive $drive -ReleaseDir $stageRelease -ConfirmApply -AssumeConfirmed
    & $deployScript -Action Install -EspDrive $drive -ReleaseDir $stageRelease -ConfirmApply -AssumeConfirmed
    if (-not (Test-Path -LiteralPath $stateFile)) { throw "安装完成但未找到状态文件: $stateFile" }
    $state = Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json
    Write-Host ""
    Write-Host "部署成功！新固件启动项: $($state.entry_guid) ($entryName)" -ForegroundColor Green
    Write-Host "路径: $targetPath ; 已放到 BootOrder 最前；原 Windows Boot Manager 未修改。" -ForegroundColor Green
    Write-Host "状态文件: $stateFile" -ForegroundColor Green
    Write-Host "发布快照: $stageRelease" -ForegroundColor Green
    Write-Host "日志文件: $transcriptPath" -ForegroundColor Green
  }
  Write-Host ""
  if ($Update) {
    Write-Host "下一步：重启电脑。预期先播放 ROG 动画（约 4.5 秒 + 1.2 秒定格），随后立即拉起固件启动项 '$($pre.Target)' 并进入 Windows。" -ForegroundColor Cyan
  } else {
    Write-Host "下一步：重启电脑。预期先播放 ROG 动画（约 4.5 秒 + 1.2 秒定格），随后立即拉起固件启动项 '$($pre.Target)' 并进入 Windows。" -ForegroundColor Cyan
  }
  Write-Host "若需要回滚（管理员 PowerShell）:" -ForegroundColor Cyan
  Write-Host "  powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Uninstall" -ForegroundColor Cyan
  Write-Host "或直接运行: powershell -ExecutionPolicy Bypass -File `"$deployScript`" -Action Uninstall -ConfirmApply" -ForegroundColor Cyan
  $exitCode = 0
} catch {
  Write-Host ""
  Write-Host "操作失败: $_" -ForegroundColor Red
  Write-Host "未完成的操作已中止；请查看上方日志与 DeploymentBackups 目录。若已写入半成品，请参考 docs\RECOVERY_GUIDE.md。" -ForegroundColor Yellow
  $exitCode = 1
} finally {
  if ($mounted -and $drive) {
    try {
      & $mountvol $drive /D 2>&1 | Out-Null
      if ($LASTEXITCODE -eq 0) { Write-Host "已卸载临时盘符 $drive。" -ForegroundColor Cyan }
      else { Write-Host "卸载 $drive 返回非零退出码，可在管理员命令行手动执行: mountvol $drive /D" -ForegroundColor Yellow }
    } catch { Write-Host "卸载 $drive 失败，可在管理员命令行手动执行: mountvol $drive /D" -ForegroundColor Yellow }
  }
  if ($transcriptStarted) { try { Stop-Transcript | Out-Null } catch { } }
}

if ($exitCode -eq 0) {
  if (-not $NoPause) {
    $reboot = Read-Host "输入 REBOOT 立即重启；直接按 Enter 退出，稍后自行重启"
    if ($reboot -ceq "REBOOT") { Restart-Computer -Force; exit 0 }
  }
  exit 0
}
Pause-Exit 1
