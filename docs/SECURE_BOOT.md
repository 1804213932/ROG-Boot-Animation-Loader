# Secure Boot 说明与签名方案（SECURE_BOOT）

## 1. 结论先行

- 本项目的 `RogBoot.efi` / `BOOTX64.EFI` **不会**修改、清除、追加或替换任何 Secure Boot 变量（PK、KEK、db、dbx、SecureBoot、SetupMode、AuditMode、DeployedMode 全部只读）。
- 当前发布包里的 `Release/EFI/BOOT/BOOTX64.EFI` 与 `Release/EFI/ROG/RogBoot.efi` 是**未签名**的 RELEASE 构建。Secure Boot 开启时，主板固件会在进入 `UefiMain` 之前拒绝执行它；此时程序没有任何日志输出（因为它从未运行）。
- 本机（DESKTOP-OP1K1TD）只读注册表显示 **Secure Boot 已启用**（`UEFISecureBootEnabled=1`）。因此在实机 B760M 上直接插当前 U 盘启动，预期会被固件拒绝；需要你人工选择“临时关闭 Secure Boot 做 Demo”或“使用受固件信任的签名”。
- **自签名不等于被 B760M 接受**。本项目没有生成可被本机固件信任的正式签名，也不声称已完成 Secure Boot 兼容。正式部署前必须取得可信证书链（见 §5）或按你的风险偏好手动管理固件 db。

---

## 2. 程序如何检测 Secure Boot（只读）

`RogBoot/Security/SecureBoot.c`：

1. 通过 `gRT->GetVariable()` 读取 `EFI_GLOBAL_VARIABLE` 命名空间下 1 字节变量：
   - `SecureBoot`：是否存在、值（0/1）；
   - `SetupMode`、`AuditMode`、`DeployedMode`：存在性与值。
2. 只读探测 `PK`、`KEK`、`db`、`dbx` 是否存在及变量大小：
   - 先查 `EFI_IMAGE_SECURITY_DATABASE_GUID` 命名空间（规范中 db/dbx 所在）；
   - 若不存在再查 `EFI_GLOBAL_VARIABLE` 命名空间（OVMF 的 PK/KEK 位于此处；不同固件实现有差异，因此两处都探测）。
   - 仅读取属性/大小，不读取密钥内容到日志，不写任何变量。
3. 解析自身 `EFI_LOADED_IMAGE_PROTOCOL` 指向的 PE 镜像：检查 DOS 头、PE 签名、PE32+ 魔数、`DataDirectory[EFI_IMAGE_DIRECTORY_ENTRY_SECURITY]`（Authenticode 证书表：文件偏移 + 大小）。只报告证书表是否存在及字节数，**不在固件内做密码学验签**。
4. 输出示例（OVMF snakeoil 签名测试实测）：

```
[INFO] SecureBoot: state=ENABLED variable=present SetupMode=present(0) AuditMode=absent(0) DeployedMode=absent(0)
[INFO] SecureBoot: PK=present(935) KEK=present(935) db=present(935) dbx=present(76) [presence only, never modified]
[INFO] SecureBoot: PE certificate table=PRESENT (1704 bytes)
[INFO] SecureBoot: launch state=ACCEPTED_BY_FIRMWARE (this image is running with SecureBoot enabled)
```

未启用 Secure Boot 的 OVMF 默认测试环境示例：

```
[INFO] SecureBoot: state=DISABLED variable=present SetupMode=present(1) AuditMode=absent(0) DeployedMode=absent(0)
[INFO] SecureBoot: PK=absent(0) KEK=absent(0) db=absent(0) dbx=absent(0) [presence only, never modified]
[INFO] SecureBoot: PE certificate table=ABSENT (0 bytes)
[INFO] SecureBoot: launch state=UNENFORCED (Safe to run unsigned development EFI on this test unit)
```

---

## 3. 状态区分（必须明确）

| 状态 | 固件行为 | 程序能否运行 | 程序内检测/日志 |
|---|---|---|---|
| Secure Boot 未启用 | 不验签，直接加载 | 能（未签名构建可运行） | `state=DISABLED`，`launch state=UNENFORCED` |
| Secure Boot 已启用，镜像未签名或证书不受信任 | **在加载阶段拒绝**（通常提示 `Access Denied` / `Security Violation` / 返回 Boot Menu） | **不能**；入口点不会执行 | 不会产生 `ROGBOOT.LOG` / 串口日志；只能从固件界面或固件调试日志判断 |
| Secure Boot 已启用，镜像由固件 db 信任的证书/哈希签名 | 验签通过后加载 | 能 | `state=ENABLED`、`certTable=PRESENT`、`launch state=ACCEPTED_BY_FIRMWARE`（表示“正在 Secure Boot 开启状态下运行”，不是程序自己验签的结论） |
| Secure Boot 已启用但处于 Setup Mode（密钥未部署） | 行为取决于固件；多数消费主板 Setup Mode 下仍按当前 db 验签或要求完成密钥部署 | 不确定 | 程序报告 `SetupMode=present(1)`；本项目不自动进入/退出 Setup Mode |

> `ACCEPTED_BY_FIRMWARE` 的准确含义：`SecureBoot=1` 且本代码正在执行，因此可以推断固件的镜像加载策略已接受该镜像（通过受信任证书、哈希或其他厂商策略）。程序无法仅从自身内部证明具体是哪一条证书链被信任；实机需结合固件日志/签名与 `Get-SecureBootUEFI -Name db` 核对。

---

## 4. 本项目已完成的 Secure Boot 验证（仅 OVMF 模拟）

测试环境：QEMU 6.2 + OVMF 4M `OVMF_CODE_4M.secboot.fd`，`-machine q35,smm=on`，`-global driver=cfi.pflash01,property=secure,value=on`。

| 测试 | 变量模板 | 镜像 | 结果 |
|---|---|---|---|
| `secureboot_unsigned_rejected` | `OVMF_VARS_4M.ms.fd` | DEBUG 未签名 `RogBoot.efi` 作为 `BOOTX64.EFI` | 固件日志：`BdsDxe: failed to load Boot0001 ...: Access Denied`、`failed to start Boot0002 "EFI Internal Shell" ...: Security Violation`；串口**无** `@@ROGBOOT_EVENT:BOOT_START@@` → 未签名程序被固件拒绝 |
| `secureboot_signed_snakeoil` | `OVMF_VARS_4M.snakeoil.fd` | DEBUG `RogBoot.efi` 用 OVMF 测试密钥 `PkKek-1-snakeoil.key/.pem` 经 `sbsign` 签名（证书表 1704 字节） | 启动成功；日志 `state=ENABLED`、`SetupMode=present(0)`、`PK=present(935) KEK=present(935) db=present(935) dbx=present(76)`、`PE certificate table=PRESENT (1704 bytes)`、`launch state=ACCEPTED_BY_FIRMWARE`；完整播放动画，最终帧截图与期望图 0 像素差异 |

**边界声明**：snakeoil 是 OVMF 自带的测试密钥，仅用于证明“签名 + 固件信任 → 可执行”的机制。它**不代表** GIGABYTE B760M 的固件 db 中有该证书，也不代表任何真实主板的签名兼容性。目标机实机 Secure Boot 验证**尚未进行**。

---

## 5. 正式部署的签名方案研究

### 5.1 为什么自签名通常不行

UEFI 固件在加载 EFI Application 时，用固件 `db`（Authorized Signatures Database）中的证书或镜像哈希验证 PE 的 Authenticode 签名，并检查 `dbx` 撤销列表。Windows 的 MOK、shim 信任链、Windows 用户证书库、公司域证书都不能自动让**固件直接加载**的原生 EFI 应用通过验证（除非通过 shim/GRUB 等中间加载器，但本项目是独立 EFI 应用，不引入 shim）。零售主板 `db` 通常只含 Microsoft UEFI CA（2011/2023，用于微软/第三方提交签名的启动组件）及 OEM 证书，不含你的自签证书。

### 5.2 可行路径（按推荐程度）

| 方案 | 说明 | 代价/风险 | 本项目支持状态 |
|---|---|---|---|
| **A. 微软 UEFI CA 签名** | 通过微软合作伙伴/EV 代码签名证书渠道提交 EFI 进行 UEFI 签名（如 Microsoft Partner Center 的 UEFI 签名服务或经授权的签名机构）。签名后的 PE 带 Microsoft UEFI CA 证书链，多数零售主板 db 默认信任 | 需要付费 EV 证书与微软审核；流程/政策随时间变化；不是免费一键操作 | 未执行。文档提供流程框架；签名后直接用 `sbsign`/`sbverify` 验证证书表即可纳入 `Release/EFI` |
| **B. 在自有主板固件中手动登记自有证书/哈希** | 在 BIOS Setup 的 Secure Boot Key Management 中把自签证书（`.cer`/`.der`）或 PE 哈希追加到 `db`（Append），或通过厂商提供的工具 | 需要人工进 BIOS、可能涉及 Setup Mode/密钥管理；错误操作可能导致 Secure Boot 配置需恢复；会改变启动测量，可能触发 BitLocker 恢复；不属于本项目自动操作范围 | 不自动执行。只有在你拥有该设备并充分理解风险时按主板手册人工操作，并先备份 BitLocker 恢复密钥 |
| **C. 测试阶段临时关闭 Secure Boot** | 进入 GIGABYTE BIOS Setup，人工将 Secure Boot 设为 Disabled，保存重启做 U 盘 Demo / 链式验证；之后恢复 Enabled | 降低系统启动安全性；可能触发 BitLocker 恢复提示；不能作为长期正式部署方案 | 仅作为测试建议，程序不修改设置 |
| **D. 自签证书直接放进 U 盘** | 固件不会读取 U 盘中的证书来信任应用（除非固件有专门“从外部介质加载证书”功能并人工执行） | 单独放证书到 U 盘没有作用 | 不支持 |

### 5.3 正式签名操作模板（待你取得可信证书后执行）

```bash
# 1) 用受信任（由对应 CA 签发、且该 CA 在目标机 db 中）的证书和私钥签名
sbsign --key rogboot.key.pem --cert rogboot-chain.pem --output RogBoot_signed.efi RogBoot.efi

# 2) 检查证书表（只读）
sbverify --list RogBoot_signed.efi
objdump -h RogBoot_signed.efi | grep -i security   # 可选：确认证书表节区

# 3) 用签名后的文件替换 Release/EFI/BOOT/BOOTX64.EFI 与 Release/EFI/ROG/RogBoot.efi
#    并重新生成 SHA256SUMS.txt / ROG_USB_TEST.img（Scripts/create_usb.sh）

# 4) 目标机开启 Secure Boot 启动，检查日志：
#    SecureBoot: state=ENABLED ... SetupMode=... db=present(...)
#    SecureBoot: PE certificate table=PRESENT (... bytes)
#    SecureBoot: launch state=ACCEPTED_BY_FIRMWARE
```

Windows 上若使用 `signtool.exe sign /fd SHA256 /a /p7 ...` 等工具，也需确认签名嵌入了完整证书链并符合 UEFI Authenticode 要求；最终以目标机固件实际接受为准。

### 5.4 目标机 `db` 只读核查（管理员 PowerShell）

```powershell
# 只读：列出固件当前 db 变量的大小/签名者条目（需要管理员权限；不修改任何内容）
Get-SecureBootUEFI -Name db | Format-List *
# 也可以查看 SetupMode / SecureBoot 状态
Get-SecureBootUEFI -Name SetupMode
Get-SecureBootUEFI -Name SecureBoot
```

若 `db` 中只有 Microsoft Corporation UEFI CA 2011/2023 与 OEM 证书，则只有方案 A 或 B 可行；若没有受信任证书，任何自签文件都会被拒绝。不要把 `dbx` 清空，也不要删除/替换 PK/KEK/db/dbx。

---

## 6. 绝对禁止事项（本项目严格遵循）

- 不自动清除或覆盖 PK、KEK、db、dbx。
- 不自动进入 Setup Mode、不调用 `SetVariable` 修改 Secure Boot 变量。
- 不自动关闭 Secure Boot、不绕过安全检查、不伪造签名、不修改 Windows 的 `bootmgfw.efi` 来绕过验签。
- 不假设自签名程序会被主板接受；在文档与最终回复中如实说明未完成正式签名兼容。

## 7. 与 BitLocker 的关系

开启/关闭 Secure Boot、修改 db/dbx/PK/KEK、修改 BootOrder 或 ESP 文件，都可能改变 TPM PCR 测量值并触发 BitLocker 恢复模式。任何此类操作前请先阅读 `docs/BITLOCKER.md` 并备份恢复密钥；本项目不会自动解密或修改 BitLocker。