# BitLocker 风险与恢复密钥说明（BITLOCKER）

## 1. 本项目对 BitLocker 的立场

- **不自动操作 BitLocker**：不调用 `manage-bde` 修改保护器、不启用/禁用/解密/挂起 BitLocker、不读取或导出密钥到日志/网络、不修改 TPM 配置。
- 程序只做动画播放、图形输出、只读启动信息查询与（在 Chainload 模式下）`LoadImage/StartImage`。`RogBoot.efi` 不写 NVRAM、不写内部 ESP、不改固件设置。
- 本机（DESKTOP-OP1K1TD）非管理员权限下 `Get-BitLockerVolume` 返回“拒绝访问”，**当前 BitLocker/设备加密状态未知**。请用管理员 PowerShell 以只读方式确认，不要假设未加密。

## 2. 先查询当前状态（只读）

在 **管理员** Windows PowerShell / 终端中运行：

```powershell
manage-bde -status C:
# 或
Get-BitLockerVolume -MountPoint C: | Format-List MountPoint,VolumeStatus,ProtectionStatus,EncryptionMethod,KeyProtector
```

关注：

- `ProtectionStatus` / `Protection Status`：`On`（保护开启）或 `Off`。Windows 11 家庭版/部分新机的“设备加密”也可能显示为开启。
- `Conversion Status`：加密/解密是否完成。
- `KeyProtector` 类型：TPM、TPM+PIN、TPM+USB、Numerical Password（恢复密码）等。

## 3. 部署前必须做的恢复密钥备份

在任何可能改动启动链的操作（正式部署 `Stage/Install`、在 BIOS 中切换 Secure Boot、更新 BIOS 等）之前：

1. **微软账户在线备份**：打开 `https://account.microsoft.com/devices/recoverykey`，确认该设备当前恢复密钥已备份并记录 48 位数字密钥（按 `manage-bde` 显示的 ID 对应）。
2. **导出恢复密钥到离线介质**（管理员 PowerShell，只读但不写入日志）：
   ```powershell
   manage-bde -protectors -get C: -Type RecoveryPassword
   ```
   把显示的 48 位数字抄写/保存到离线位置，不要保存到本机被加密盘或公开网盘。
3. **导出为 `.bek` 文件**（可选，需要已知保护器 ID 或由管理员操作；保存到另一台可信设备/离线 U 盘）：
   ```powershell
   # 先列出保护器 ID
   manage-bde -protectors -get C:
   # 再用对应数值密码保护器 ID 导出（仅在可信脱机介质上保存）
   manage-bde -protectors -export C: -Type RecoveryPassword -id {保护器ID} -path E:\BitLocker-Recovery.bek
   ```
4. 企业/学校域账户：确认 Azure AD/Entra ID 或 AD 中已托管恢复密钥，或联系 IT 管理员。
5. 记录当前 BitLocker 状态截图/文本到离线位置，便于对比。

如果你无法确认已拥有恢复密钥，**不要**进行正式部署或 BIOS Secure Boot 修改。

## 4. 哪些操作可能触发 BitLocker 恢复

BitLocker 会把密钥封装到 TPM，并绑定 PCR 测量（启动组件、固件设置、Secure Boot 状态、BootOrder 等）。以下操作**可能**改变测量值：

- 修改固件 BootOrder（正式部署 `Install` 新增并前置一个 Boot#### 启动项）。
- 向 ESP 写入新文件（`\EFI\ROG\...`；即使不改 Microsoft 文件，EFI 分区内容变化也可能影响测量）。
- 在 BIOS 中开启/关闭 Secure Boot、修改 Secure Boot 密钥（PK/KEK/db/dbx）、修改 TPM 设置。
- 更新 BIOS/固件、更换硬件。
- Windows 更新、BitLocker 保护器配置变化等。

不同主板/Windows 版本的 PCR 策略不同：**不保证一定触发，也不保证不触发**。正式部署前必须视为可能触发恢复流程并做好密钥备份。

## 5. 如果启动时出现 BitLocker 恢复界面

1. 不要反复强制断电、不要格式化/重装。
2. 在另一台设备打开微软账户恢复密钥页面，找到与该设备“密钥 ID”对应的 48 位恢复密码并输入（或插入含 `.bek` 的 U 盘）。
3. 进入 Windows 后，检查 `manage-bde -status` 是否仍为保护开启；若有新的恢复密钥，重新备份。
4. 若你是因为按本项目文档临时关闭 Secure Boot 做 Demo：恢复 Windows 后重新进入 BIOS 将 Secure Boot 恢复为 Enabled，再按提示输入恢复密钥。
5. 如需回滚启动项，请按 `docs/RECOVERY_GUIDE.md` 先删除 ROG 自定义启动项，让原 Windows Boot Manager 恢复第一启动项；若仍提示恢复，再输入恢复密钥。
6. 若完全找不到恢复密钥：不要尝试本项目内提供的任何“解密”手段（本项目没有也不提供）；联系微软支持或数据恢复专业机构。清除 TPM/重装会丢失数据，需你另行评估。

## 6. 本项目各阶段风险分级

| 操作 | 是否修改启动测量相关状态 | 风险 | 说明 |
|---|---|---|---|
| U 盘 Demo（F12 选择 U 盘一次，默认 Demo） | 否（F12 只本次选择，不写 NVRAM；不写内部 ESP） | 极低 | 不改变 Secure Boot/NVRAM/ESP；但若你为运行未签名程序而关闭 Secure Boot，则关闭动作本身有风险 |
| 在 BIOS 中临时关闭/恢复 Secure Boot | 是（固件设置变化） | 中 | 必须事先备份恢复密钥，人工操作 |
| 正式 `Stage`（复制 `\EFI\ROG` 到 ESP） | 是（ESP 内容变化） | 中 | 不改 Microsoft 文件，但 ESP 变化可能影响测量 |
| 正式 `Install`（新增 BootOrder 项） | 是（NVRAM） | 中 | 先备份、人工确认、记录 GUID |
| 正式 `Uninstall`（删除自定义项） | 是（NVRAM 恢复） | 中 | 删除自定义项后原顺序恢复；仍建议备份密钥 |

## 7. 常见问题

- **问：Demo 模式会把 BitLocker 搞坏吗？** 默认 Demo 只从 U 盘读、只往 U 盘写日志，不改 NVRAM/ESP/固件；但若你为了让未签名 EFI 运行而在 BIOS 关闭 Secure Boot，那个 BIOS 改动可能触发恢复提示。请先备份密钥。
- **问：程序日志会泄露 BitLocker 密钥吗？** 不会。程序不读取 BitLocker 密钥，日志不包含任何密钥材料。
- **问：正式部署失败会不会导致 Windows 无法启动？** 不会破坏 Windows 文件；若 ROG 启动项失败，程序显示诊断页并返回固件，固件会继续尝试后续 BootOrder（原 Windows Boot Manager）。也可在开机 F12 中选择原 Windows Boot Manager，或按 `docs/RECOVERY_GUIDE.md` 删除自定义项。
- **问：可以自动挂起 BitLocker 再部署吗？** 本项目不执行任何 BitLocker 命令。是否手动挂起保护由你自行决定，但应理解挂起期间保护降低且仍需密钥备份。