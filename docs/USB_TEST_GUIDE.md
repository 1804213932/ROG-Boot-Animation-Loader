# U 盘独立测试指南（USB_TEST_GUIDE）

本阶段目标：**只通过 U 盘 + F12 Boot Menu** 验证 `BOOTX64.EFI` 能否在目标 GIGABYTE B760M GAMING X DDR4 GEN5 上运行并完整播放 ROG 动画；不写内部 ESP、不改 BootOrder、不改 NVRAM、不改 Secure Boot 密钥、不碰 BitLocker。

## 1. 准备

- 一个空白 U 盘（≥ 128 MiB 即可；写入 72 MiB 镜像会清空整个 U 盘，操作前确认没有重要数据）。
- U 盘文件系统：FAT32。`Release/ROG_USB_TEST.img` 已经是 FAT32（label `ROGTEST`，72 MiB），直接写入后无需再格式化。
- 先完成 `docs/BITLOCKER.md` 的恢复密钥备份/确认。
- 目标机 Secure Boot 状态：本机只读探测为**已启用**。当前未签名构建在 Secure Boot 开启时会被固件拒绝（见 §6）。

`Release/EFI` 测试包内容：

```
EFI\BOOT\BOOTX64.EFI                  RELEASE 版 RogBoot.efi（测试入口）
EFI\ROG\RogBoot.efi                   同一 RELEASE 程序（Stage 时使用）
EFI\ROG\ROG_ANIMATION.ROGPAK          1080p 动画资源（8,652,600 字节，136 帧，1920×1080@30，去水印，内容 85% 居中缩放）
EFI\ROG\config.ini                    默认 Demo 配置
EFI\ROG\config.chainload.sample.ini   正式 Chainload 配置样例（默认 Target=HackBGRT，未启用）
```

## 2. 制作测试 U 盘（三种方式任选其一）

### 方式 A（推荐）：直接写 `ROG_USB_TEST.img`

Windows：

1. 以管理员身份运行 **Win32DiskImager**（或 Rufus “写入镜像”/balenaEtcher）。
2. 镜像文件选择 `Release\ROG_USB_TEST.img`，设备选择目标 U 盘（务必核对盘符/容量，写错会清空错误磁盘）。
3. 写入完成后安全弹出。

Linux：

```bash
# 确认设备名（如 /dev/sdX），以下命令会清空该设备，务必核对！
sudo dd if=Release/ROG_USB_TEST.img of=/dev/sdX bs=4M conv=fsync status=progress
sync
```

校验镜像 SHA-256：见 `Release/SHA256SUMS.txt`（`08fc87ed...`，重新生成镜像后以新文件为准）。

### 方式 B：Windows 脚本写 U 盘（会清空所选 USB 磁盘）

```powershell
# 1) 先只读查看所有磁盘，确认 DiskNumber、BusType=USB、IsSystem=False
Get-Disk | Format-Table Number,FriendlyName,BusType,Size,PartitionStyle,IsSystem,IsBoot

# 2) 先 DryRun 查看计划（不做任何修改）
powershell -ExecutionPolicy Bypass -File Scripts\create_usb.ps1 -DiskNumber 2 -DryRun

# 3) 管理员 PowerShell 执行；需手动输入 FORMAT 确认
powershell -ExecutionPolicy Bypass -File Scripts\create_usb.ps1 -DiskNumber 2 -Apply
```

脚本只允许 `BusType=USB` 且非 System/Boot 的磁盘；会 `Clear-Disk` 后重建一个 FAT32 分区（label `ROGTEST`），复制 `Release\EFI` 并逐个核对 SHA-256。**该脚本未在本次开发环境执行过，请先 DryRun 核对磁盘号。**

### 方式 C：手工复制到 FAT32 U 盘

把 `Release\EFI` 文件夹整体复制到 FAT32 U 盘根目录，确保得到 `\EFI\BOOT\BOOTX64.EFI` 与 `\EFI\ROG\ROG_ANIMATION.ROGPAK`、`\EFI\ROG\config.ini`。不要多套一层 `EFI` 目录。

Linux 下也可从 `Release/EFI` 重新生成一个 FAT32 镜像（不需要 root，不写物理 U 盘）：

```bash
Scripts/create_usb.sh --image Release/ROG_USB_TEST.img
```

## 3. F12 测试步骤（GIGABYTE B760M GAMING X DDR4 GEN5）

依据技嘉官方手册（Rev. 1002，见 `docs/HARDWARE_COMPATIBILITY.md`）：`<F12>` 进入 BOOT MENU，选择本次优先启动设备，只对本次开机有效。

1. 目标机完全关机（不是休眠/重启）。
2. 插入制作好的 ROG 测试 U 盘。
3. 按电源键开机，在出现 GIGABYTE Logo 时**连续按 F12**。
4. 在 BOOT MENU 中用方向键选择 **UEFI: <你的U盘名/品牌>**（或类似带 UEFI 字样的 USB 项），按 Enter。不要选 Legacy/CSM 项。
5. 观察屏幕（预期正常流程）：
   - 纯黑背景，ROG 字母逐帧出现 → `FOR THOSE WHO DARE` 动态变形 → ROG 标志出现 → `REPUBLIC OF GAMERS` 形成 → 最终完整 ROG Logo（右上角 bilibili 水印已清除，背景为纯黑）。
   - 逐帧动画约 4.37 秒；随后最终完整 Logo 保持约 1.2 秒（跨越原视频末尾黑帧时间槽 + 额外定格）。
   - 若 `Debug.Enabled=1`（默认）：出现 DEMO 结果页，显示真实 GOP 当前模式/像素格式/缩放目标、ROGPAK 校验值、帧数、实际播放帧数、实测 FPS、最小时/最大/平均帧间隔、迟到帧数、解码/绘制错误数、自适应 24 FPS 状态、Secure Boot 状态、启动设备与配置模式。
   - 结果页按任意键返回固件启动菜单；30 秒无操作自动继续；按 `R` 触发 warm reset。
6. 播放中按键：
   - `ESC` 或 `S`：立即跳到最终完整 Logo，短暂停留约 250 ms 后进入结果页（Demo）或 Windows 链式启动（Chainload）。
   - `F1`：暂停并显示调试页；按 `Enter` 恢复播放；暂停页按 `ESC` 可中止并跳到最终 Logo。
7. 测试完成：关机拔出 U 盘；下次正常开机会按 BIOS Setup 的原启动顺序进入 Windows 11（F12 选择只对本次生效）。

## 4. 测试后取日志

U 盘插回 Windows 电脑，打开 `U盘:\EFI\ROG\ROGBOOT.LOG`（若 U 盘可写且 `WriteLog=1`）。重点核对：

- `GOP: found; mode=...`（真实 GOP 当前分辨率、PixelFormat、PPSL、FrameBuffer 地址/大小）。
- `GOP: modes available 1280x720=... 1920x1080=...; requested DisplayMode=...`。
- `ROGPAK: header OK ...`、`headerCRC=... indexCRC=... dataCRC=... fileSize=8652600 cache=262144 bytes`。
- `Animation: profile frames=... dirtyBlits=... fullBlits=... blitPixels=...` 与 `avgRead/avgDecode/avgScale/avgBlt/avgRender` 分阶段耗时。
- `SecureBoot: state=... SetupMode=... PK=... KEK=... db=... dbx=...`、`PE certificate table=...`、`launch state=...`。
- `Animation: summary completed=YES skipped=NO played=131 sequential=131 intervals=130 lateSkips=0 lateTicks=0 decodeErrors=0 drawErrors=0 adaptive24=NO finalFps=30`（实机若性能不足可能 `adaptive24=YES` 或 `lateSkips>0`，以真实值为准）。
- `Animation: timing ... avgInterval=... measuredFPS=... valid=YES`。
- 链式模式下：`WindowsBoot: BootOrder has ...`、逐项 `nameMatch/pathMatch`、`unique auto-detected entry BootXXXX`、`LoadImage succeeded`、`StartImage` 结果等。

请把这些真实值记录到 `docs/TEST_REPORT.md` 的“实机待填”表格（或回传日志）。

## 5. 测试结果判定

| 现象 | 判定 |
|---|---|
| 完整播放原视频动画 → 最终完整 Logo 定格 → 结果页/Windows，日志无 decode/draw error | PASS（实机） |
| 动画完整播放但日志 `adaptive24=YES` 且 `finalFps=24` | 功能 PASS、性能降级（如实记录，不算 30 FPS 通过） |
| 动画完整播放但 `lateSkips>0` | 功能 PASS、性能不足（记录实际 skipped 帧数） |
| Secure Boot 开启时固件拒绝/返回菜单/提示 Security Violation，无 `ROGBOOT.LOG` | 固件正常安全行为；未签名构建**不兼容当前 Secure Boot**，按 §6 处理 |
| GOP 错误页 / 资源错误页 | 按屏幕诊断与 `docs/TROUBLESHOOTING.md` 排查 |
| 黑屏且无任何输出、无日志 | 可能未从 UEFI USB 项启动、U 盘根目录结构不对、U 盘不被固件识别、或固件拒绝执行 |

## 6. Secure Boot 开启时怎么办

本机只读探测显示 Secure Boot 已启用。当前 `BOOTX64.EFI` 未签名，实机 Secure Boot 开启时会被固件拒绝（不会运行程序）。在测试 U 盘 Demo 前，请二选一：

- **推荐测试路径**：确认已备份 BitLocker 恢复密钥 → 进入 GIGABYTE BIOS Setup 人工临时关闭 Secure Boot → F10 保存重启 → 按上面 F12 步骤测试；测试完成后重新开启 Secure Boot 并准备好 BitLocker 恢复密钥。
- **或**使用受本机 db 信任证书签名的 `BOOTX64.EFI`（见 `docs/SECURE_BOOT.md`；本项目未生成正式签名，不要假设自签可用）。

关闭 Secure Boot 的风险、BIOS 具体按键与 BitLocker 恢复流程见 `docs/SECURE_BOOT.md`、`docs/BITLOCKER.md`。本项目不会自动修改 Secure Boot 设置或密钥。

## 7. QEMU + OVMF 自动化测试（开发/回归）

在没有真实主板可重启的情况下，项目提供了可重复的模拟测试：

```bash
python3 Test/QEMU/run_tests.py --suite all --out Test/TestResults
# 或只跑某一类：--suite demo | chain | secure；--only <test_name>
```

测试框架只在临时目录操作 FAT32 镜像副本和 OVMF 变量副本，不触碰宿主机磁盘/ESP/NVRAM。测试分类：

- `demo`：1024×768 Keep 完整播放（含截图逐像素比对与黑边检查）、720p 缩放模式、1080p 精确直出、DirtyRect=0 全帧基线、ESC 跳过延迟、S 跳过、F1 暂停/恢复、ROGPAK 缺失、数据 CRC 损坏、文件截断。
- `chain`（6 项）：唯一 Windows Boot Manager 链式交接；`Target=HackBGRT` 自动匹配自定义路径；手动 `BootEntry=Boot0013`；短格式 Boot#### 设备路径回退（`Boot0014`）；两个同名候选拒绝猜测；无候选安全失败。
- `secure`：OVMF Secure Boot 下未签名镜像被固件拒绝、snakeoil 签名镜像被接受并检测 Secure Boot 状态。

结果：`Test/TestResults/results.json` 与每次测试的串口日志、`ROGBOOT.LOG`、屏幕截图。当前结果：**18/18 PASS**（纯模拟，不等于实机）。

## 8. 实机测试记录表（请测试后填写）

| 项目 | 实机值 |
|---|---|
| 主板 / PCB Revision（目视） / BIOS 版本 | B760M GAMING X DDR4 GEN5 / ____ / F3（只读 SMBIOS） |
| 显卡与连接显示器 | NVIDIA GeForce RTX 5060（只读探测） / ____ |
| BIOS 中 Secure Boot 状态（测试时） | ____（只读注册表当前为 Enabled） |
| F12 菜单中 U 盘项名称 | ____ |
| GOP 当前模式 / PixelFormat / 支持列表 | 见 `ROGBOOT.LOG` |
| 是否完整播放 / 实际帧率 / 是否降级 24 | ____ |
| ESC/S/F1 是否正常 | ____ |
| 结果页信息是否正常 / 日志是否生成 | ____ |
| 实机结论（PASS/FAIL/受限） | ____ |