# 卸载、回滚与故障恢复指南（RECOVERY_GUIDE）

本项目不修改 BIOS、不覆盖 `\EFI\Microsoft\Boot\bootmgfw.efi`、不改 BCD、不删/改 Secure Boot 密钥、不操作 BitLocker。因此即使 `RogBoot.efi` 或部署脚本失败，也可以在不影响 Windows 文件的前提下恢复原有启动方式。请按下面顺序选择最快路径。

## 1. 最快速的临时恢复（不删任何东西）

### 1.1 开机按 F12 直接进 Windows

1. 开机连续按 **F12** 进入 GIGABYTE BOOT MENU。
2. 选择 **Windows Boot Manager**（描述为 Windows Boot Manager、设备为你的系统 NVMe 的那一项），回车。
3. 本次即进入原 Windows 11，不修改 BootOrder。
4. 进入 Windows 后按 §3 正式卸载 ROG 启动项，避免下次仍先进入 ROG。

> 技嘉手册说明 F12 选择只对本次开机有效，因此这是零风险的临时绕行方式。

### 1.2 在链式失败诊断页返回

若 RogBoot 显示 `ROG BOOT ANIMATION LOADER - WINDOWS CHAINLOAD FAILED`：

- 读屏幕上的 `Status`、`Diagnostic`、`BootOrder entries`、`Name matches`、`Path-only matches`、`LoadImage / Start`、`Child returned` 并拍照记录；
- 按任意键返回固件（30 秒自动继续）；固件 BDS 会继续尝试 BootOrder 下一项（原 Windows Boot Manager）。QEMU 中已观察到：RogBoot 返回后，固件自动继续启动后续 Windows 项。
- 如果固件没有自动继续，按 F12 选择 Windows Boot Manager 或 Windows 安装/恢复介质。

## 2. 一键卸载（推荐，在 Windows 内以管理员执行）

前提：`Tools/rogboot_deploy.ps1` 的 `Install` 成功并写入了状态文件 `DeploymentBackups\rogboot_deploy_state.json`。

### 2.1 只删除自定义启动项（保留 ESP 上文件）

```powershell
# 管理员 PowerShell；需交互输入 UNINSTALL
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Uninstall -ConfirmApply
```

脚本步骤：

1. 校验管理员权限与 `-ConfirmApply`；
2. 要求手动输入 `UNINSTALL`；
3. 读取状态文件中的 `entry_guid`（格式必须为 `{GUID}`）；
4. 执行 `bcdedit /delete {GUID}`：删除新建的 `ROG Boot Animation Loader` 启动项；`bcdedit` 会将其从 `displayorder` 移除，原 Windows Boot Manager 及其它条目的相对顺序保持不变；
5. 默认**保留** `\EFI\ROG\` 文件（不删 Microsoft 文件），删除状态文件。

### 2.2 同时删除 ESP 上的 `\EFI\ROG\` 文件（可选）

```cmd
mountvol S: /S
```
```powershell
# 管理员 PowerShell；需输入 UNINSTALL 确认
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Uninstall -ConfirmApply -RemoveFiles -EspDrive S:
```
```cmd
mountvol S: /D
```

`-RemoveFiles` 仅在 `S:\EFI\Microsoft\Boot\bootmgfw.efi` 存在且目标路径严格为 `S:\EFI\ROG` 时删除该目录；**不会**触碰 `S:\EFI\Microsoft`、`S:\EFI\BOOT` 或其它目录。

> 若状态文件丢失：参考 §4 手工删除自定义项；**绝不要删除 Windows Boot Manager 项或 `\EFI\Microsoft` 目录**。

## 3. 只恢复启动顺序（不删除 ROG 程序）

如果希望保留 ROG 文件但暂时不再使用 ROG 启动：

1. 管理员 PowerShell 执行 `bcdedit /enum firmware`，找到 `Windows Boot Manager` 项和 `ROG Boot Animation Loader` 项的 GUID。
2. 把原 Windows Boot Manager 重新排到最前（只改显示顺序，不删除任何项）：
   ```cmd
   bcdedit /set {fwbootmgr} displayorder {原WindowsBootMgr-GUID} /addfirst
   ```
   或在 `-Action Uninstall` 后 ROG 项被删除，原顺序自然恢复。
3. 也可在 GIGABYTE BIOS Setup 的 Boot Option Priorities 中把 `Windows Boot Manager` 调到第一（由你人工操作；通常会改变 NVRAM BootOrder）。

## 4. 状态文件丢失时的手工卸载

1. 管理员 PowerShell：
   ```powershell
   bcdedit /enum firmware /v
   ```
2. 找到描述为 `ROG Boot Animation Loader`、`path` 为 `\EFI\ROG\RogBoot.efi` 的项，记录其 GUID（例如 `{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}`）。**务必确认不是 `Windows Boot Manager` / `\EFI\Microsoft\Boot\bootmgfw.efi`。**
3. 删除该项：
   ```powershell
   bcdedit /delete {ROG项的GUID}
   ```
4. 若 `Windows Boot Manager` 没有回到第一，使用 §3 的 `displayorder ... /addfirst` 调整原 Windows 项到最前。
5. 验证：
   ```powershell
   bcdedit /enum firmware
   ```
   应不再出现 `ROG Boot Animation Loader`；`Windows Boot Manager` 和 `\EFI\Microsoft\Boot\bootmgfw.efi` 保持不变。
6. 如需要，再用 `mountvol S: /S` 后手工删除 `S:\EFI\ROG`（只删这个目录），然后 `mountvol S: /D`。

## 5. Windows 无法启动时的恢复（WinRE / 安装 U 盘）

如果因 BootOrder 改变导致无法进入 Windows（但通常 F12 或固件回退可进）：

1. 用 Windows 11 安装 U 盘或恢复驱动器启动，进入“修复计算机 → 疑难解答 → 高级选项 → 命令提示符”。
2. 在 WinRE 中挂载 ESP（通常为 diskpart 分配盘符，例如 `S:`）并删除 `\EFI\ROG` 目录是可选的；**不要格式化 ESP，不要删除 `\EFI\Microsoft` 或 `\EFI\BOOT`**。
3. 修复 UEFI 启动项（只读检查 -> 必要时）：
   ```cmd
   bcdedit /enum firmware
   ```
   如果能看到固件项，删除名为 `ROG Boot Animation Loader` 的项（`bcdedit /delete {GUID}`）或调整 `{fwbootmgr}` displayorder；WinRE 的 `bcdedit` 可能因环境不同无法访问固件变量，此时改用主板 BIOS Setup 的 Boot Option Priorities 将 `Windows Boot Manager` 调到第一，或参考 Microsoft 官方 `bcdboot C:\Windows /l zh-cn` 修复（需正确识别 Windows 分区盘符；仅作为标准 Windows 修复手段，本项目未执行）。
4. 如果只是 Secure Boot 被临时关闭：进入 GIGABYTE BIOS Setup 重新开启 Secure Boot，保存重启；若出现 BitLocker 恢复界面，按 `docs/BITLOCKER.md` 输入恢复密钥。
5. 若 BIOS 中还有 `UEFI Shell` 等项，可在 Shell 中检查 ESP 文件（`fs0:`、`ls \EFI\ROG`），但不要随意删除系统目录。

## 6. 恢复部署前备份

`DeploymentBackups\<时间戳>_pre_install\` 保存了安装前 `bcdedit /enum firmware /v` 与 `{fwbootmgr}` 文本。它不是可直接导入的 NVRAM 二进制快照，但可用于：

- 核对原启动项数量、描述、GUID、原 BootOrder 顺序；
- 在需要时人工按原顺序重建/调整（仅操作你确认的项）；
- 记录恢复依据。

本项目不提供自动覆盖整块 NVRAM 的“一键还原二进制”，以避免错误恢复造成更大风险；卸载删除自定义项已经能把启动顺序恢复到部署前（因为安装只做 `addfirst` 新增一项）。若你曾手动改过其它启动项，请按备份文本逐项核对。

## 7. 不同故障场景速查

| 场景 | 处理 |
|---|---|
| 开机直接进 ROG 动画后进 Windows（正常） | 无需恢复 |
| 开机进 ROG 动画后显示诊断页/卡住 | 按任意键/等 30 秒返回固件；F12 选 Windows Boot Manager；Windows 内执行 §2 Uninstall |
| 开机黑屏/反复重启，未进入 Windows | 断电，插 Windows 安装 U 盘/F12 选原 Windows Boot Manager；进 WinRE 按 §5 |
| 出现 BitLocker 恢复界面 | `docs/BITLOCKER.md` §5：输入 48 位恢复密钥；进系统后检查 `manage-bde -status` 并回滚启动项 |
| 临时关闭 Secure Boot 后想恢复 | BIOS Setup 重新开启 Secure Boot；准备 BitLocker 恢复密钥 |
| 只想停止使用 ROG 但保留文件 | §3 调整 displayorder 或 `-Action Uninstall`（不加 `-RemoveFiles`） |
| 想彻底移除 ROG | §2.2 Uninstall + `-RemoveFiles`；或手工只删 `\EFI\ROG` |
| U 盘 Demo 后想恢复 | 无需恢复：Demo 不写 NVRAM/ESP；拔掉 U 盘即可 |

## 8. 恢复后的核验清单

- [ ] `bcdedit /enum firmware` 中不再有 `ROG Boot Animation Loader`（或它不在第一）。
- [ ] `Windows Boot Manager` 指向 `\EFI\Microsoft\Boot\bootmgfw.efi`。
- [ ] 重启后直接进入 Windows 11（无 ROG 动画、无诊断页、无 BitLocker 恢复提示）。
- [ ] `\EFI\Microsoft\Boot\bootmgfw.efi` 等 Microsoft 文件未被修改（可对比部署前备份/哈希）。
- [ ] Secure Boot 状态恢复为你期望的状态；BitLocker 恢复为保护开启。
- [ ] 若删除了 `\EFI\ROG`，确认 `\EFI\BOOT`、`\EFI\Microsoft` 完好。