# 正式部署指南（INSTALL_GUIDE）

> **前置条件：只有在 `docs/USB_TEST_GUIDE.md` 的 U 盘 Demo 已在目标 B760M 实机验证通过，并且你明确授权修改 NVRAM/ESP 后，才执行本文步骤。**
>
> 本项目交付了底层部署辅助脚本 `Tools/rogboot_deploy.ps1` 和根目录双击入口 `一键部署Windows链式启动.cmd`。本机 Windows 11 + B760M 已实际成功执行过首次一键安装（写入 ESP `\EFI\ROG` 并新增置顶固件启动项）；后续“原地更新 ESP 文件”模式已在本机实机执行，但实机暴露了固件 Boot#### 短格式设备路径导致 LocateDevicePath 失败的问题，已在 v27.0.1（首个公开版本）中修复。首次使用仍建议先运行只读 `-DryRun`（或 `-Action Plan`），并保留 `DeploymentBackups` 备份。

## 0. 一键部署 / 原地更新（推荐）

完成第 2 节检查清单后，双击项目根目录的 **`一键部署Windows链式启动.cmd`**。脚本会自动判断：

- **首次部署（没有 `DeploymentBackups\rogboot_deploy_state.json`）**：写入 ESP `\EFI\ROG\` 并新增一个置顶固件启动项；
- **已有部署（存在状态文件，自动进入更新模式）**：只覆盖 ESP 上 `\EFI\ROG\` 文件，**不改 BootOrder/NVRAM、不新增/修改启动项**。更新前会把 ESP 原 `config.ini` 备份到 `DeploymentBackups\<时间戳>_esp_config_before_update.ini`。

脚本流程：

1. 若当前不是管理员，自动弹出 UAC 提权窗口；
2. 只读预检：确认 UEFI 固件、`Release\SHA256SUMS.txt` 中核心文件（`RogBoot.efi`、`ROG_ANIMATION.ROGPAK`、`BOOTX64.EFI`）的 SHA-256、部署状态匹配（新装机要求无记录；更新模式要求状态文件存在且 GUID 合法）；
3. 提示确认已备份 BitLocker 恢复密钥并已处理 Secure Boot（若检测到 Secure Boot=1 会红色警告）。首次输入 **`DEPLOY`**，更新输入 **`UPDATE`**（区分大小写）才继续；
4. 在 `DeploymentBackups\<时间戳>_chainload_release\` 生成临时 Chainload 发布快照（用 `config.chainload.sample.ini` 作为 `config.ini`，其中 `Target=HackBGRT`；**不修改** `Release\EFI\ROG\config.ini` 原件）；
5. 自动选一个空闲盘符挂载 ESP，确认存在 `EFI\Microsoft\Boot\bootmgfw.efi`；
   - 首次部署：备份固件启动项，只写 `\EFI\ROG\` 并校验 SHA-256，新增 `ROG Boot Animation Loader` 启动项并放到最前；
   - 更新模式：不备份/不写 NVRAM，只覆盖 `\EFI\ROG\` 文件并校验 SHA-256；
   最后卸载临时盘符；
6. 首次部署写入 `rogboot_deploy_state.json` 与 `DeploymentBackups\onestep_deploy_<时间戳>.log`；更新写入 `DeploymentBackups\onestep_update_<时间戳>.log`；完成后可输入 `REBOOT` 立即重启，或回车退出后手动重启。

等价命令（在项目根目录）：

```powershell
# 只读预检：不写文件、不改 NVRAM、不需要管理员（已有部署会自动显示为 UPDATE 模式）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -DryRun

# 首次一键部署（会自动请求 UAC，输入 DEPLOY 确认）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1

# 已有部署时更新 ESP 文件（输入 UPDATE 确认；不传 -Update 也会自动识别）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Update

# 查看状态 / 卸载（只删记录中的 ROG 启动项，ESP 上 \EFI\ROG 文件保留）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Status
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Uninstall
```

选项：`-Update` 强制更新模式（需已有状态文件）；`-KeepConfig` 表示改用当前 `Release\EFI\ROG\config.ini`（必须已是 `BootMode=Chainload`）生成快照；`-NoPause` 结束时不等待回车（自动化/收集日志用）。

> ⚠️ 一键脚本**不会**关闭 Secure Boot、不会修改 `\EFI\Microsoft`/BCD/原 Windows 启动项，也不会静默跳过风险确认。本机 Secure Boot 开启且 EFI 未签名时，即使安装成功，固件仍会拒绝执行新启动项——请先按 `docs/SECURE_BOOT.md` 处理。
>
> 如果更想逐步观察每一步，可跳过本节，直接按下面第 1～10 节手工执行（两者最终效果相同；不要重复执行）。

## 1. 正式模式做什么、不做什么

正式模式（`BootMode=Chainload`）流程：

```
固件加载 \EFI\ROG\RogBoot.efi（新建的 firmware 启动项，位于 BootOrder 最前）
  → 播放完整 ROG 动画 + 最终 Logo 定格
  → 读取 BootOrder / Boot####（只读）
  → 按 Windows.Target 选择目标固件启动项（默认 Target=HackBGRT，
    即固件项描述 "HackBGRT"、路径 \EFI\HackBGRT\loader.efi）
  → 校验所选条目的设备卷、真实 EFI 路径存在/可读且首字节为 MZ（不限定 bootmgfw.efi）
  → LoadImage(该条目实际路径) + StartImage()
  → HackBGRT 2.6.0 → Windows Boot Manager → Windows 11 正常启动
```

| 动作 | 是否执行 |
|---|---|
| 写入 `\EFI\ROG\`（RogBoot.efi、ROG_ANIMATION.ROGPAK、config.ini、BOOTX64.EFI 副本）到 ESP | 一键脚本输入 `DEPLOY`/`UPDATE` 后，或仅 `-Action Stage -ConfirmApply`（需管理员 + 确认） |
| 新建一个 firmware 启动项（描述 `ROG Boot Animation Loader`，路径 `\EFI\ROG\RogBoot.efi`） | 一键脚本输入 `DEPLOY` 后，或仅 `-Action Install -ConfirmApply`（需管理员 + 输入 `INSTALL`） |
| 把新启动项放到 BootOrder 最前（`displayorder <guid> /addfirst`） | 仅 Install，且输入确认后 |
| 修改/覆盖 `\EFI\Microsoft\Boot\bootmgfw.efi`、`\EFI\Microsoft\*`、BCD、Windows 文件 | **从不** |
| 修改或删除已有启动项（包括原 Windows Boot Manager、HackBGRT） | **从不**（首次只新增一个 item；更新模式完全不写 NVRAM） |
| 修改 Secure Boot 密钥/PK/KEK/db/dbx、关闭 Secure Boot | **从不** |
| 操作 BitLocker/TPM（解密/挂起/改保护器） | **从不** |
| 刷写或修改 BIOS/固件 | **从不** |

## 2. 部署前检查清单

- [ ] U 盘 Demo 在目标 B760M 上已验证通过（完整动画、最终 Logo、ESC/S/F1、无错误）。
- [ ] 已阅读 `docs/SECURE_BOOT.md`：当前发布包未签名；若目标机 Secure Boot 开启，需先取得受信任签名（方案 A/B），否则即使启动项创建成功，固件仍会拒绝执行。**不要在 Secure Boot 未处理的情况下部署正式启动项。**
- [ ] 已按 `docs/BITLOCKER.md` 备份 BitLocker 恢复密钥，并确认该密钥可用。
- [ ] 本机 BIOS 中已关闭 CSM / 使用 UEFI 启动（Windows 11 默认 UEFI+GPT）。
- [ ] 确认系统盘/ESP 健康，准备好 Windows 安装 U 盘或恢复环境作为极端情况兜底。
- [ ] 当前以管理员身份运行 PowerShell（`Test-Admin` 为 True）。
- [ ] 已知晓回滚方法：`docs/RECOVERY_GUIDE.md`。

## 3. 准备 Chainload 配置

`Release/EFI/ROG/config.ini` 出厂默认为安全 Demo 配置。正式部署前把它改为 Chainload（可参考 `Release/EFI/ROG/config.chainload.sample.ini`）：

```ini
[Boot]
BootMode=Chainload

[Animation]
Enabled=1
FPS=30
Width=1920
Height=1080
Loop=0
AutoPlay=1
AllowSkip=1
DirtyRect=1
DisplayMode=1080p

[Debug]
Enabled=0
WriteLog=1

[Windows]
AutoDetect=1
Target=HackBGRT
BootEntry=
```

说明：

- `Debug.Enabled=0`：正式启动只显示 ROG 动画，然后交给 HackBGRT，再由 HackBGRT 启动 Windows；不显示调试横幅/结果页。
- 动画资源为 1920x1080@30 画布，内容按原视频 85% 居中缩放（左右黑边各 144 px、上下各 81 px），右上角原水印区域已清除为纯黑。重新生成可用 `Tools/build_assets.sh --content-scale 0.85`。
- 本机（已安装 HackBGRT 2.6.0）的固件启动项为：描述 `HackBGRT`、路径 `\EFI\HackBGRT\loader.efi`。v27.0.1 不再强制目标为 `\EFI\Microsoft\Boot\bootmgfw.efi`，而是校验所选 Boot#### 的真实路径。
- `Windows.BootEntry=` 留空时按 `Target` 描述自动匹配；若存在多个同名 `HackBGRT` 项，或想固定某一条，先用管理员 `bcdedit /enum firmware` 找到对应 `Boot####`，填入 `BootEntry=BootXXXX`（此时 `Target` 可忽略；不要填成 ROG 自己的启动项）。
- 若机器未安装 HackBGRT：把 `Target` 改为 `Windows Boot Manager`，并可把 `BootEntry` 固定为指向 ESP `\EFI\Microsoft\Boot\bootmgfw.efi` 的那一项（本机存在重复的 `Windows Boot Manager` 固件项，**不要依赖自动猜测**）。
- `WriteLog=1` 会把链式启动日志写到 `\EFI\ROG\ROGBOOT.LOG`（ESP 上的 ROG 目录；不影响 Windows 文件）。

## 4. 先看安装计划（只读）

```powershell
# 只读，不需要管理员；不会修改 ESP/NVRAM
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Plan
```

`Plan` 会显示：

- `Release` 文件清单及字节数（`EFI\BOOT\BOOTX64.EFI`、`EFI\ROG\RogBoot.efi`、`ROG_ANIMATION.ROGPAK`、`config.ini`）；
- 是否管理员、固件类型（`UEFI`）；
- Windows BCD 存在性（仅显示，不编辑）；
- 是否已有 `rogboot_deploy_state.json`；
- 完整的 6 步正式安装流程提示与回滚命令。

## 5. 备份现有固件启动项（需要管理员）

```powershell
# 管理员 PowerShell
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Backup
```

输出目录：`DeploymentBackups\<时间戳>_manual_backup\`，包含：

- `bcdedit_enum_firmware_v.txt`（`bcdedit /enum firmware /v` 的逐字文本备份，注意其中含本机启动项信息，妥善保管）；
- `bcdedit_enum_fwbootmgr_v.txt`（`bcdedit /enum {fwbootmgr} /v` 当前 BootOrder）；
- `backup_meta.json`。

也可手工额外记录：

```powershell
bcdedit /enum firmware /v > $env:USERPROFILE\Desktop\firmware_before.txt
bcdedit /enum "{fwbootmgr}" /v > $env:USERPROFILE\Desktop\fwbootmgr_before.txt
```

**不要**在部署前清空 BootOrder 或删除任何已有项。

## 6. 把 ROG 文件复制到 ESP（`Stage`，需要管理员 + 确认）

1. 以管理员身份打开命令提示符/PowerShell，给 ESP 临时挂载一个盘符（示例用 `S:`，确保 `S:` 空闲）：
   ```cmd
   mountvol S: /S
   ```
   此时资源管理器中 `S:\EFI\Microsoft\Boot\bootmgfw.efi` 应存在。
2. 执行 Stage：
   ```powershell
   powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Stage -EspDrive S: -ConfirmApply
   ```
   脚本会：
   - 校验 `S:\EFI\Microsoft\Boot\bootmgfw.efi` 存在（确认是 Windows ESP，否则拒绝）；
   - 仅写入 `S:\EFI\ROG\`：`RogBoot.efi`、`ROG_ANIMATION.ROGPAK`、`config.ini`，以及 `BOOTX64.EFI` 副本；
   - 逐文件核对 SHA-256；
   - 若 `config.ini` 不是 `BootMode=Chainload` 给出警告（建议先按 §3 改好再 Stage）；
   - **不会写入 `\EFI\Microsoft` 或 `\EFI\BOOT`**。
3. 完成后卸载 ESP 盘符：
   ```cmd
   mountvol S: /D
   ```
4. 可选手工核对：确认 `S:\EFI\Microsoft\Boot\bootmgfw.efi` 的修改时间/哈希未变；`S:\EFI\ROG\ROGBOOT.LOG` 不应由安装过程创建。

## 7. 安装启动项（`Install`，需要管理员 + 两次确认）

```powershell
# 可传 -EspDrive S:（先 mountvol S: /S）让脚本核对 ESP 上的文件与 Release 一致
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Install -ConfirmApply -EspDrive S:
```

执行内容（脚本内部等价手工命令）：

```cmd
:: 1) 备份
bcdedit /enum firmware /v > backup.txt
bcdedit /enum {fwbootmgr} /v >> backup.txt

:: 2) 复制 Windows Boot Manager 条目为一个新的 firmware 条目（不修改原条目）
bcdedit /copy {bootmgr} /d "ROG Boot Animation Loader"
::    从输出中记下新 GUID，例如 {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}

:: 3) 设置新条目的文件路径为 ESP 上的独立程序
bcdedit /set {新GUID} path \EFI\ROG\RogBoot.efi

:: 4) 仅把新条目放到 BootOrder 最前；其他条目保持原相对顺序
bcdedit /set {fwbootmgr} displayorder {新GUID} /addfirst
```

脚本要求：`-ConfirmApply` + 交互输入 **`INSTALL`**，否则中止；若中途失败会尝试 `bcdedit /delete {新GUID}` 清理半成品；成功后把 `entry_guid`、备份目录、卸载命令写入 `DeploymentBackups\rogboot_deploy_state.json`。

> 手工安装注意：
> - `bcdedit /copy {bootmgr}` 在不同 Windows 版本/固件上的输出格式可能略有差异；脚本用 GUID 正则解析。若输出语言导致解析失败，按上面的手工命令逐步执行，并把新 GUID 自行记录到状态文件或记事本。
> - 你的固件 BootOrder 可能还有 `Windows Boot Manager`、`UEFI Shell`、网络启动、其他系统等；**不要删除/修改它们**，只新增 ROG 项放最前。
> - 新项描述是 `ROG Boot Animation Loader`，不是 `Windows Boot Manager`，因此 RogBoot 的自动识别不会把它当成 Windows 候选；它的路径也不是 `bootmgfw.efi`。

## 8. 重启验证

1. 正常重启。预期：技嘉 POST → 黑底 ROG 完整动画（约 4.37 s）→ 最终完整 Logo 定格约 1.2 s → 立即拉起固件启动项 `HackBGRT`（`\EFI\HackBGRT\loader.efi`）→ HackBGRT 加载 Windows Boot Manager → Windows 11 桌面（无 Demo 结果页，因为 `Debug.Enabled=0`）。
2. 启动后检查 ESP 上 `\EFI\ROG\ROGBOOT.LOG`（可在管理员命令行 `type S:\EFI\ROG\ROGBOOT.LOG`，或 `Get-Content`），核对：
   - `ROGPAK: header OK ...`（1920x1080）、`Animation: summary completed=YES ...`、`Animation: profile ...`
   - `WindowsBoot: BootOrder has ...`、逐项匹配日志、`unique auto-detected entry BootXXXX`（或 `manual BootEntry BootXXXX`）
   - `WindowsBoot: booting BootXXXX "HackBGRT" -> "\EFI\HackBGRT\loader.efi"`
   - `WindowsBoot: LoadImage succeeded`、`CHAINLOAD_STARTIMAGE` / 正常进入 Windows。
3. 若启动时显示“链式启动失败”诊断页：
   - 记录屏幕信息与 `ROGBOOT.LOG`；
   - 按任意键返回固件；固件通常会继续尝试 BootOrder 中下一项（原 Windows Boot Manager），可正常进入 Windows；
   - 如需回滚，见 `docs/RECOVERY_GUIDE.md`。
4. 如果出现 BitLocker 恢复界面：按 `docs/BITLOCKER.md` §5 输入恢复密钥；进入 Windows 后确认 `manage-bde -status`，并考虑回滚启动项。

## 8.1 更新已有部署的 ESP 文件（例如升级到 v27.0.1）

再次双击 `一键部署Windows链式启动.cmd`，脚本检测到 `DeploymentBackups\rogboot_deploy_state.json` 会自动进入更新模式：

1. 输入 `UPDATE` 确认；
2. 脚本生成新的 Chainload 快照（`Target=HackBGRT`），挂载 ESP，备份原 `\EFI\ROG\config.ini`，只覆盖 ESP 上 `\EFI\ROG\` 下的四个文件并校验 SHA-256；
3. **不修改 BootOrder/NVRAM**，现有 `ROG Boot Animation Loader` 启动项 GUID 保持原样；
4. 完成后输入 `REBOOT` 重启验证。

## 9. 检查与状态

```powershell
# 查看已记录的 ROG 状态与固件启动项摘要（Status 只读）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Status
```

## 10. 卸载与恢复

见 `docs/RECOVERY_GUIDE.md`。核心：

```powershell
# 管理员；输入 UNINSTALL 确认；只删除状态文件记录的 ROG 自定义项
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Uninstall -ConfirmApply

# 如还要删除 ESP 上 \EFI\ROG（可选；不会删 Microsoft 文件）
mountvol S: /S
powershell -ExecutionPolicy Bypass -File Tools\rogboot_deploy.ps1 -Action Uninstall -ConfirmApply -RemoveFiles -EspDrive S:
mountvol S: /D
```

卸载后原 Windows Boot Manager 恢复为第一启动项；`\EFI\Microsoft` 原封不动。

## 11. 尚未实测的项目（如实声明）

- 本机 Windows 11 + B760M **已实际成功执行首次一键部署**（自动挂载 ESP、写入 `\EFI\ROG\`、新增置顶固件启动项）；早期开发构建实机已能选中 `Boot0001 "HackBGRT"`，但短格式 Boot#### 设备路径导致 `LocateDevicePath` 返回 `NOT_FOUND`；v27.0.1（首个公开版本）已加入卷回退扫描并在 QEMU 通过，真机结果待重启后核对 `ROGBOOT.LOG`。
- v27.0.1 增加短格式设备路径回退（按 HD 分区节点或目标文件扫描 SimpleFileSystem 卷），并用该卷完整设备路径调用 `LoadImage`，解决早期开发构建在 `Boot0001 "HackBGRT"` 上 `LocateDevicePath` 返回 `NOT_FOUND`、显示 `CHAINLOAD FAILED` 后由固件回退启动的问题。QEMU 中 shortform 路径测试与 chain 套件 6/6 PASS；实机效果以本次更新重启后的 `ROGBOOT.LOG` 为准。
- HackBGRT 2.6.0 不在本仓库内，需用户自行安装（本机 `C:\Users\zhang\Downloads\HackBGRT-2.6.0`）；其许可证与安全性请以官方发布为准。
- 正式 Secure Boot 签名未完成（见 `docs/SECURE_BOOT.md`）。