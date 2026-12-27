# ROG Boot Animation Loader

![Platform](https://img.shields.io/badge/platform-UEFI%20x64-0b5fff)
![Firmware](https://img.shields.io/badge/EDK%20II-stable202508-2f6feb)
![Version](https://img.shields.io/badge/version-v27.0.1-blue)
![Tests](https://img.shields.io/badge/QEMU%20tests-18%2F18%20PASS-success)
[![License: MITNC-1.1](https://img.shields.io/badge/License-MITNC--1.1-red.svg)](LICENSE)

一个独立的 x64 UEFI 开机动画加载器：在固件 POST 之后、Windows Boot Manager 之前播放自定义 ROG 动画，并在动画结束后链式拉起指定的固件启动项（默认支持 **HackBGRT 2.6.0**，也可直接指向 **Windows Boot Manager**）启动 Windows 11。

项目包含完整的素材转换流水线（MP4 → PNG → QOI → ROGPAK）、EDK II UEFI 应用、Windows 一键部署/更新脚本、回滚工具，以及 QEMU + OVMF 自动化测试框架。**不修改 BIOS、不覆盖 Windows 启动文件、不修改 BCD，也不修改 Secure Boot 密钥或 BitLocker。**

![最终 Logo 帧（内容按原视频 85% 居中缩放）](docs/images/final-logo-85pct.png)

> **非官方个人项目。** 与 ASUSTeK、GIGABYTE、Microsoft 无隶属、合作或背书关系。“ASUS”“ROG”“Republic of Gamers”“GIGABYTE”“Microsoft”“Windows” 为其各自权利人的商标。动画素材来自用户提供的 `2643.mp4`；仓库中的媒体文件与商标不属于代码许可证的授予范围，详见 [许可证与声明](#许可证与声明)。

---

## 目录

- [特性](#特性)
- [启动流程](#启动流程)
- [当前版本状态](#当前版本状态)
- [快速开始](#快速开始)
  - [方式 A：U 盘 Demo（零持久修改）](#方式-a-u-盘-demo零持久修改)
  - [方式 B：正式部署 Windows 链式启动](#方式-b正式部署-windows-链式启动)
- [使用与配置](#使用与配置)
- [动画资源与 ROGPAK](#动画资源与-rogpak)
- [从源码构建](#从源码构建)
- [测试与验证](#测试与验证)
- [仓库结构](#仓库结构)
- [故障排查](#故障排查)
- [安全与已知限制](#安全与已知限制)
- [发布 Release 的文件清单](#发布-release-的文件清单)
- [贡献](#贡献)
- [许可证与声明](#许可证与声明)
- [变更日志](#变更日志)
- [文档索引](#文档索引)

---

## 特性

- **纯 UEFI x64 应用**：基于 EDK II `edk2-stable202508` / GCC5 构建，不依赖操作系统或引导管理器。
- **1080p ROG 动画播放**：`1920×1080@30`、136 帧、最终 Logo 定格 1.2 秒；支持 `1080p` / `720p` / `Keep` GOP 模式，非 16:9 模式自动等比居中 letterbox。
- **85% 居中画面**：当前 ROGPAK 将清理后的画面内容缩放为原视频的 85%（`1632×918`），居中放置在 `1920×1080` 纯黑画布上（左右各 144 px、上下各 81 px 黑边）。
- **水印清理**：资源转换阶段自动清除近黑压缩底噪，并将右上角原 bilibili 水印区域 `1280,0,1919,169` 填为纯黑；源 MP4 不被改动。
- **性能优化**：DirtyRect 脏矩形局部缩放/Blit、整数缩放映射表、256 KiB 顺序预读、TSC 校准定时；落后时自适应降帧并跳过迟到帧，保证最终 Logo 完整显示。
- **灵活链式启动（Chainload）**：按 `BootOrder` / `Boot####` 选择目标启动项，支持按描述匹配（`Target=HackBGRT` 或 `Target=Windows Boot Manager`）以及手动 `BootEntry=BootXXXX`；校验目标真实 EFI 路径存在、可读且具 `MZ` 头后，用 `LoadImage` + `StartImage` 交接。
- **真实固件兼容**：v27.0.1 增加短格式 Boot#### 设备路径回退（按 HD 分区节点或包含目标文件的卷扫描 `SimpleFileSystem`），解决 GIGABYTE/AMI 固件上 `LocateDevicePath` 返回 `NOT_FOUND` 的问题。
- **非破坏式部署**：一键脚本自动 UAC 提权、SHA-256 校验、备份固件启动项、挂载 ESP、仅写入 `\EFI\ROG\` 并新增一个置顶启动项；已有部署会自动切换为“原地更新 ESP 文件”模式，不改 NVRAM。支持只读预检、状态查询和卸载。
- **可验证的工程化**：独立的 ROGPAK 校验工具、Python 单元测试、QEMU + OVMF 自动化回归测试（18 项）及完整测试日志/截图。
- **丰富的文档**：架构、ROGPAK 字节级格式、安全启动、BitLocker、U 盘测试、正式部署、回滚、故障排查与硬件兼容性说明。

---

## 启动流程

```mermaid
flowchart LR
    A[UEFI 固件 POST] --> B[ROG Boot Animation Loader<br/>EFI\\ROG\\RogBoot.efi]
    B --> C[GOP 初始化 / 请求 1080p 模式]
    C --> D[校验 ROGPAK 并播放 136 帧动画]
    D --> E[最终 Logo 定格 1.2 秒]
    E --> F{BootMode}
    F -->|Demo| G[显示播放/设备报告<br/>返回固件]
    F -->|Chainload| H[解析 BootOrder / Boot####<br/>匹配 Target 或 BootEntry]
    H --> I[校验实际 EFI 路径与卷<br/>支持短格式设备路径回退]
    I --> J[LoadImage + StartImage]
    J --> K[HackBGRT 2.6.0<br/>EFI\\HackBGRT\\loader.efi]
    K --> L[Windows Boot Manager<br/>进入 Windows 11]
```

**设计原则**：RogBoot 只读取 `BootOrder`、`Boot####` 与固件卷，把日志写到启动介质上的 `\EFI\ROG\ROGBOOT.LOG`。它从不写 NVRAM/BootOrder，不改 `\EFI\Microsoft`、BCD、Secure Boot 变量或 BitLocker/TPM；部署脚本只有在管理员明确确认后才会写入 ESP `/EFI/ROG/` 并新增一个 ROG 启动项。

---

## 当前版本状态

| 项目 | 状态 | 说明 |
|---|---|---|
| 公开版本 / 固件版本 | **v27.0.1** | 首个公开版本；`RogBoot.efi` 73,536 字节，DEBUG/RELEASE 均构建成功；RELEASE SHA-256 见 `Release/SHA256SUMS.txt` |
| 动画资源 | **已完成** | `ROG_ANIMATION.ROGPAK` 8,652,600 字节；`1920×1080@30`、136 帧、hold frame 130、85% 居中缩放、去水印；136/136 帧逐像素校验通过 |
| 链式启动目标 | **HackBGRT 优先** | `config.chainload.sample.ini` 默认 `Target=HackBGRT`；无 HackBGRT 时可改 `Target=Windows Boot Manager` 或手动 `BootEntry=BootXXXX` |
| 自动化测试 | **18/18 PASS** | QEMU + OVMF：10 项 Demo + 6 项链式启动（含短格式设备路径回退）+ 2 项 Secure Boot |
| Python 工具测试 | **13/13 PASS** | QOI 编解码、ROGPAK 校验/损坏检测、真实资源校验、像素比对 |
| 本机部署脚本 | **已实机执行** | Windows 11 + B760M 上已成功执行首次一键部署与原地更新（仅写 ESP `\EFI\ROG\`，不改 NVRAM） |
| v27.0.1 真机启动 | **待实机日志确认** | 早期开发构建实机已能选中 `Boot0001 "HackBGRT"`，但短格式设备路径导致卷查找失败；v27.0.1 已加入卷回退并通过 QEMU，需实机更新后查看 `ROGBOOT.LOG` 验证 |
| Secure Boot 正式签名 | **未完成** | 当前 EFI 未签名；固件开启 Secure Boot 时会拒绝加载，详见 `docs/SECURE_BOOT.md` |

> **版本说明**：v27.0.1 是项目首个公开版本，已整合对任意 Boot#### 实际路径的链式启动支持（默认 `Target=HackBGRT`）、短格式设备路径卷回退扫描、1080p 去水印动画资源、85% 居中缩放与一键部署/原地更新工具。完整变更记录见 [`CHANGELOG.md`](CHANGELOG.md)。

---

## 快速开始

### 环境要求

- **目标机**：x64 UEFI + GPT 的 Windows 10/11 设备；本项目在 GIGABYTE `B760M GAMING X DDR4 GEN5`、NVIDIA RTX 5060、Windows 11 上开发与测试。
- **U 盘 Demo**：一个空白 U 盘（≥ 128 MiB，实际镜像 72 MiB）；FAT32。
- **正式部署**：Windows PowerShell 5.1 或 PowerShell 7；管理员权限（UAC）；已备份 BitLocker 恢复密钥；已处理 Secure Boot（关闭或使用受信任签名）。
- **目标启动项**：已安装的 HackBGRT 2.6.0（描述 `HackBGRT`，路径 `\EFI\HackBGRT\loader.efi`），或标准 Windows Boot Manager 启动项。

> [!WARNING]
> 当前发布的 EFI 为未签名构建。若主板开启 Secure Boot，固件会在执行前拒绝它（这不是程序崩溃）。请先阅读 `docs/SECURE_BOOT.md` 与 `docs/BITLOCKER.md`；操作前务必确认可以找到 BitLocker 恢复密钥。

### 方式 A：U 盘 Demo（零持久修改）

适合首次验证动画播放、GOP 模式与显示效果，不写 NVRAM、不改内部 ESP。

1. 用 Win32DiskImager / Rufus / balenaEtcher 将 `Release/ROG_USB_TEST.img` 写入空白 U 盘；或把 `Release/EFI` 整个目录复制到 FAT32 U 盘根目录（得到 `EFI\BOOT\BOOTX64.EFI`）。
2. 目标机关机，插入 U 盘，开机连续按 **F12** 进入 GIGABYTE Boot Menu，选择该 U 盘的 UEFI 启动项。
3. 预期：黑底完整 ROG 动画（约 4.5 秒）→ 最终 Logo 定格约 1.2 秒 → 显示 Demo 结果页（GOP/ROGPAK/帧率/时间线/Secure Boot 状态等信息）。
4. 播放控制：
   - `ESC` 或 `S`：立即跳到最终 Logo；
   - `F1`：打开/关闭调试暂停页，`Enter` 继续；
   - 结果页：按任意键返回固件启动菜单（30 秒自动继续），`R` 重启。
5. Demo 模式只读启动介质，只写启动介质上的 `\EFI\ROG\ROGBOOT.LOG`。

更多细节见 [`docs/USB_TEST_GUIDE.md`](docs/USB_TEST_GUIDE.md)。

### 方式 B：正式部署 Windows 链式启动

适用于已通过 U 盘 Demo、并确认风险可控的用户。脚本文件位于项目根目录：`一键部署Windows链式启动.cmd`。

**首次部署（无历史记录）**

1. 确认 `Release\SHA256SUMS.txt` 校验通过；确认已备份 BitLocker 恢复密钥、已关闭 Secure Boot 或已取得受信任签名。
2. 双击 `一键部署Windows链式启动.cmd`（或运行 `powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1`）。
3. 脚本会：请求 UAC → 校验 UEFI 与核心文件 SHA-256 → 在 `DeploymentBackups\<时间戳>_chainload_release\` 生成 Chainload 快照 → 备份固件启动项 → 自动挂载 ESP → 只写 ESP `\EFI\ROG\` 并校验哈希 → 新增置顶的 `ROG Boot Animation Loader` 启动项（路径 `\EFI\ROG\RogBoot.efi`）→ 卸载临时盘符。
4. 确认提示时输入 **`DEPLOY`**（区分大小写）。
5. 完成后输入 **`REBOOT`** 立即重启，或按 Enter 退出后自行重启。

**原地更新（已有部署，例如升级 EFI/动画资源版本）**

再次双击同一个小脚本即可；检测到 `DeploymentBackups\rogboot_deploy_state.json` 时自动进入更新模式：

- 只覆盖 ESP 上 `\EFI\ROG\` 文件（`RogBoot.efi`、`ROG_ANIMATION.ROGPAK`、`config.ini`、`BOOTX64.EFI` 副本）；
- 更新前备份 ESP 原 `config.ini` 到 `DeploymentBackups\<时间戳>_esp_config_before_update.ini`；
- **不修改 NVRAM/BootOrder**，不新增或删除启动项；
- 输入 **`UPDATE`** 确认。

**只读预检 / 状态 / 卸载**

```powershell
# 只读预检：不写文件、不改 NVRAM、不需要管理员
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -DryRun

# 查看部署状态与固件启动项（只读）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Status

# 卸载：移除记录中的 ROG 启动项，ESP 上 \EFI\ROG 文件保留（输入 UNINSTALL 确认）
powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Uninstall
```

脚本不会修改 `\EFI\Microsoft`、BCD、原始 Windows 启动项、Secure Boot 密钥、BitLocker/TPM 或 BIOS 设置。完整步骤、手工分步方法和回滚见 [`docs/INSTALL_GUIDE.md`](docs/INSTALL_GUIDE.md)、[`docs/RECOVERY_GUIDE.md`](docs/RECOVERY_GUIDE.md)。

---

## 使用与配置

配置文件位于 ESP 的 `\EFI\ROG\config.ini`（U 盘 Demo 则在 U 盘同路径）。格式为 ASCII INI，键名大小写不敏感，`;` 或 `#` 开头为注释。

### Demo 默认配置（`Release/EFI/ROG/config.ini`）

| 段 | 键 | 默认值 | 说明 |
|---|---|---|---|
| `[Boot]` | `BootMode` | `Demo` | `Demo`：播放后显示报告并返回固件；`Chainload`：播放后链式启动目标启动项 |
| `[Animation]` | `Enabled` | `1` | `0` 跳过动画直接进入后续流程 |
| | `FPS` | `30` | 与 ROGPAK 头一致 |
| | `Width` / `Height` | `1920` / `1080` | 期望动画尺寸；不匹配时警告并使用 ROGPAK 头尺寸 |
| | `Loop` | `0` | `0` 单次播放；`1` 循环（调试） |
| | `AutoPlay` | `1` | 自动播放 |
| | `AllowSkip` | `1` | 允许 `ESC`/`S` 跳过 |
| | `DisplayMode` | `1080p` | `Keep` / `720p` / `1080p`；仅当固件列出精确模式时切换 |
| | `DirtyRect` | `1` | 开启脏矩形局部缩放/Blit；`0` 回到整帧 Blit 基线 |
| `[Debug]` | `Enabled` | `1`（Demo）/ `0`（Chainload 样例） | `1` 显示横幅、F1 调试页与 Demo 结果页；`0` 为干净启动观感 |
| | `WriteLog` | `1` | 写 `\EFI\ROG\ROGBOOT.LOG` |
| `[Windows]` | `AutoDetect` | `1` | Chainload 模式下按 `Target` 描述自动匹配 |
| | `Target` | `HackBGRT`（Chainload 样例） | 启动项描述匹配字符串（大小写不敏感） |
| | `BootEntry` | 空 | 手动指定任意 active `Boot####`；非空时优先于 `Target` 自动匹配 |

### Chainload 配置样例

`Release/EFI/ROG/config.chainload.sample.ini` 默认针对 HackBGRT 2.6.0：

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
DisplayMode=1080p
DirtyRect=1

[Debug]
Enabled=0
WriteLog=1

[Windows]
AutoDetect=1
Target=HackBGRT
BootEntry=
```

- **HackBGRT**：保持 `Target=HackBGRT`，对应固件项描述 `HackBGRT`、路径 `\EFI\HackBGRT\loader.efi`。
- **标准 Windows Boot Manager**：改为 `Target=Windows Boot Manager`。若存在多个同名条目，先以管理员运行 `bcdedit /enum firmware` 找到原始 Windows 项的 `Boot####`，填入 `BootEntry=BootXXXX`，不要指向 ROG 自身项。
- **手动指定任意启动项**：`BootEntry=BootXXXX` 可指定 `BootOrder` 中任意 active 条目（例如 `Boot0013`），RogBoot 会校验并加载该条目的真实 EFI 路径。
- **失败诊断**：无法唯一定位或校验失败时会显示诊断页（`CHAINLOAD FAILED`）并写日志，绝不猜测或修改启动项。

---

## 动画资源与 ROGPAK

### 转换流水线

```text
Input/2643.mp4 (3840×2160@60, 4.5167 s)
  │  FFmpeg: fps=30, scale=1920:1080:lanczos
  ▼
Input/Extracted/frame_0000..0135.png (1920×1080)
  │  近黑清理 (max(R,G,B) <= 8 → 纯黑)
  │  水印遮罩 (1280,0,1919,169 → 纯黑)
  │  内容缩放 85% → 1632×918，居中贴到 1920×1080 纯黑画布 (偏移 144,81)
  ▼
Input/QOI/frame_0000..0135.qoi (QOI 编解码 + 往返校验)
  │  自动检测最终 Logo 帧 (hold frame = 130) 与末尾空帧 (5)
  ▼
Assets/ROG_ANIMATION.ROGPAK
  └─ 1920×1080@30/1, 136 帧, holdFrame=130, trailingHold=5, 8,652,600 字节
```

- **帧数/时长**：136 帧 @ 30 FPS；动画部分约 4.37 s，最终 Logo 定格 1.2 s（`holdFrame=130`）。
- **画面缩放**：整体内容按原视频 85% 等比缩放，四周保持纯黑；ROGPAK 画布与 `Width`/`Height` 仍为 1920×1080，播放器无需改动。
- **完整性校验**：`verify_rogpak.py --compare-frames` 会校验头部/索引/数据 CRC、长度、每帧 QOI 边界，并将 136 帧解码结果与 PNG 逐像素比对（当前 136/136 通过）。
- **格式文档**：见 [`docs/ROGPAK_FORMAT.md`](docs/ROGPAK_FORMAT.md)。

### 重新生成动画资源

```bash
# 默认：读取 Input/2643.mp4，输出 Assets/ROG_ANIMATION.ROGPAK
python3 Tools/build_assets.py

# 显式指定参数（默认值如下；--content-scale 1.0 可关闭 85% 缩放）
python3 Tools/build_assets.py \
  --input Input/2643.mp4 \
  --output Assets/ROG_ANIMATION.ROGPAK \
  --fps 30 --width 1920 --height 1080 \
  --clean-near-black 8 \
  --watermark-rect 1280,0,1919,169 \
  --content-scale 0.85
```

重建后请把 `Assets/ROG_ANIMATION.ROGPAK` 复制到 `Release/EFI/ROG/ROG_ANIMATION.ROGPAK`，重新生成 `Release/SHA256SUMS.txt` 与 `Release/ROG_USB_TEST.img`（`Scripts/create_usb.sh`）。

---

## 从源码构建

### 参考构建环境

- Ubuntu 22.04（x86_64），GCC 11.4，GNU Make
- EDK II `edk2-stable202508`（commit `d46aa46c8361194521391aa581593e556c707c6e`）
- Python 3.12 + Pillow 10.x
- FFmpeg / FFprobe 4.4.x
- QEMU 6.2 + OVMF 4M；`mtools`、`dosfstools`、`sbsigntool`（仅 QEMU 测试需要）

### 构建命令

```bash
# 0) 准备 EDK II 源码并构建 BaseTools（示例路径；可用 EDK2_ROOT 指定）
git clone --branch edk2-stable202508 https://github.com/tianocore/edk2.git /path/to/edk2
make -C /path/to/edk2/BaseTools/Source/C

# 1) 只读环境检查
Scripts/verify_environment.sh

# 2) 构建 DEBUG + RELEASE（RogBoot.efi / Provision.efi / WindowsStub.efi）
EDK2_ROOT=/path/to/edk2 Scripts/build.sh
# 仅 RELEASE：EDK2_ROOT=/path/to/edk2 Scripts/build.sh --release-only

# 3) 重建动画资源（当前默认 85% 缩放、去水印、1080p）
Tools/build_assets.sh

# 4) 校验 ROGPAK（结构 + CRC + 逐帧像素比对）
python3 Tools/verify_rogpak.py --input Assets/ROG_ANIMATION.ROGPAK \
  --png-dir Input/Extracted --compare-frames \
  --report Input/Meta/rogpak_verify_report.json

# 5) Python 单元测试（13 项）
python3 Test/UnitTests/test_tools.py

# 6) QEMU + OVMF 全量自动化测试（18 项，约 4 分钟）
python3 Test/QEMU/run_tests.py --suite all --out Test/TestResults
```

构建产物位于 `$EDK2_ROOT/Build/RogBoot/{DEBUG,RELEASE}_GCC5/X64/`。将 RELEASE 版 `RogBoot.efi` 复制到 `Release/EFI/ROG/RogBoot.efi` 和 `Release/EFI/BOOT/BOOTX64.EFI`，并更新 `Release/SHA256SUMS.txt` 与 U 盘镜像。

### Windows 侧脚本

`Scripts/build.ps1`、`Scripts/verify_environment.ps1`、`Scripts/create_usb.ps1` 提供 Windows PowerShell 包装；正式部署脚本为 `Tools/rogboot_deploy.ps1` 与 `Tools/rogboot_onestep_deploy.ps1`，已在 PowerShell 5.1 与 7.6 下通过语法解析与 `-DryRun` 验证。

---

## 测试与验证

### 自动化测试矩阵

| 套件 | 用例数 | 结果 | 覆盖内容 |
|---|---:|---|---|
| Demo（`--suite demo`） | 10 | **10 PASS** | 1024×768 Keep/letterbox、1280×720、1920×1080 直出、DirtyRect ON/OFF 对照、ESC/S 跳过、F1 暂停/恢复、缺失/损坏/截断 ROGPAK 安全错误路径 |
| Chainload（`--suite chain`） | 6 | **6 PASS** | 唯一 Windows Boot Manager 链式加载、HackBGRT 自动匹配（`Target=HackBGRT`）、手动 `BootEntry=Boot0013`、短格式 Boot#### 设备路径回退（`Boot0014`）、多候选不猜测、无候选安全失败 |
| Secure Boot（`--suite secure`） | 2 | **2 PASS** | OVMF 开启 Secure Boot 未签名 EFI 被拒；snakeoil 测试签名 EFI 被接受并记录状态 |
| **合计（`--suite all`）** | **18** | **18 PASS / 0 FAIL / 0 SKIP** | 详见 `Test/TestResults/results.json` 与对应日志/截图 |

Python 单元测试 **13/13 PASS**（QOI 编解码往返、ROGPAK 真实资源、坏魔数、头/数据/帧 CRC、截断、尾随字节、非法 hold 帧、像素比对等）。

### 验证边界（如实声明）

| 项目 | 状态 | 说明 |
|---|---|---|
| EDK II DEBUG/RELEASE 编译 | ✅ | 当前 RELEASE `RogBoot.efi` 73,536 字节；哈希见 `Release/SHA256SUMS.txt` |
| 资源流水线 | ✅ | 136 帧逐像素比对、CRC 校验、边界检查全部通过 |
| QEMU + OVMF 自动化回归 | ✅ 18/18 | 仅证明 UEFI 行为与打包格式；不等同于真实主板验证 |
| 首次一键部署与原地更新（Windows 11 + B760M） | ✅ | 已真实执行：写入 ESP `\EFI\ROG\`、新增/保留启动项；备份与日志在本地 `DeploymentBackups`（不随仓库发布） |
| v27.0.1 真机链式启动 | ⏳ 待确认 | 需更新 ESP 后重启，并在 `ROGBOOT.LOG` 中确认 `LoadImage succeeded` 与进入 Windows |
| 正式 Secure Boot 签名 | ❌ | 当前 EFI 未签名；Secure Boot 开启时会被固件拒绝 |
| 2K/4K 真实 GOP 显示 | ❌ | QEMU 已覆盖 1024×768、1280×720、1920×1080；其他模式按整数等比 letterbox 设计 |
| UEFI 音频/BGRT 静态 Logo | ❌ | 未实现；仅保留研究文档（见 `docs/OPTIONAL_RESEARCH.md`） |

---

## 仓库结构

```text
ROG-Boot-Animation/
├── README.md                          项目主文档（本文件）
├── CHANGELOG.md                       版本变更日志（首个公开版本 v27.0.1）
├── LICENSE                            项目代码与原创文档许可证（MITNC-1.1，Source-Available）
├── .gitignore                         忽略本地部署备份、缓存与临时文件
├── 一键部署Windows链式启动.cmd          一键部署/更新双击入口
├── Assets/
│   └── ROG_ANIMATION.ROGPAK          最终 DUT 资源（1920×1080@30，85% 居中，去水印）
├── docs/
│   ├── ARCHITECTURE.md               架构、模块、播放与链式启动设计
│   ├── ROGPAK_FORMAT.md              ROGPAK v1.0 字节级格式规范
│   ├── HARDWARE_COMPATIBILITY.md     GOP/分辨率与硬件兼容性说明
│   ├── SECURE_BOOT.md                Secure Boot 检测、签名方案与限制
│   ├── BITLOCKER.md                  BitLocker 风险与恢复密钥
│   ├── USB_TEST_GUIDE.md             U 盘制作与 F12 test 指南
│   ├── INSTALL_GUIDE.md              正式部署 / 原地更新 / 手工步骤
│   ├── RECOVERY_GUIDE.md             卸载、回滚与故障恢复
│   ├── TROUBLESHOOTING.md            故障排查
│   ├── OPTIONAL_RESEARCH.md          可选增强研究（BGRT、UEFI 音频）
│   ├── TEST_REPORT.md                测试报告
│   └── images/final-logo-85pct.png   README 预览图（最终 Logo 帧）
├── Input/                             素材流水线输入与中间产物（可重新生成）
│   ├── 2643.mp4                       用户提供的源视频（媒体版权归原权利人）
│   ├── Extracted/                    136 张 1920×1080 PNG
│   ├── QOI/                          136 个 QOI 帧
│   └── Meta/                          FFmpeg/构建/校验 JSON 报告与日志
├── LICENSES/
│   ├── MITNC-1.1.txt                 许可证全文（与根 LICENSE 一致）
│   └── NOTICE.md                     第三方组件、测试工具、品牌与素材声明
├── Release/                           可直接复制到 U 盘/发布的可交付目录
│   ├── EFI/BOOT/BOOTX64.EFI          RELEASE 启动入口（RogBoot.efi 副本）
│   ├── EFI/ROG/RogBoot.efi           RELEASE 主程序
│   ├── EFI/ROG/ROG_ANIMATION.ROGPAK  动画资源
│   ├── EFI/ROG/config.ini            默认 Demo 配置
│   ├── EFI/ROG/config.chainload.sample.ini  Chainload 样例（默认 Target=HackBGRT）
│   ├── ROG_USB_TEST.img              72 MiB FAT32 U 盘测试镜像
│   ├── SHA256SUMS.txt                发布文件 SHA-256 清单
│   └── README_INSTALL.txt            发布包快速说明
├── RogBoot/                           UEFI 应用源码与 EDK II 工程
│   ├── RogBoot.c / RogBoot.inf / RogBoot.dsc / RogBoot.dec / RogCommon.h
│   ├── Animation/                    RogPak、RogQoi、RogCrc32、RogAnimation
│   ├── Graphics/                     GOP 初始化、缩放与 Blit
│   ├── Boot/WindowsBoot.{c,h}        BootOrder/Boot#### 解析与 LoadImage/StartImage
│   ├── Input/                        SimpleTextInputEx 输入
│   ├── Config/                       INI 解析
│   ├── Debug/                        内存日志、ROGBOOT.LOG、串口事件
│   ├── Security/                     Secure Boot/SetupMode/PK/KEK/db/dbx 检测
│   ├── Common/                       FAT 文件读写辅助
│   └── Testing/                      Provision.efi / WindowsStub.efi（仅 QEMU 测试）
├── Scripts/
│   ├── build.sh / build.ps1          构建脚本
│   ├── create_usb.sh / create_usb.ps1 U 盘镜像重建
│   └── verify_environment.sh/.ps1    环境检查（只读）
├── Test/
│   ├── UnitTests/test_tools.py       Python 单元测试
│   ├── QEMU/run_tests.py             QEMU + OVMF 自动化测试框架
│   └── TestResults/                  最新 results.json、截图、串口/ROGBOOT 日志
└── Tools/
    ├── extract_video.py / encode_qoi.py / pack_rogpak.py / verify_rogpak.py
    ├── build_assets.py / build_assets.sh / build_assets.ps1
    ├── qoi_codec.py                  QOI 独立实现
    ├── rogboot_deploy.ps1            底层部署工具（Plan/Backup/Stage/Install/Status/Uninstall）
    ├── rogboot_onestep_deploy.ps1    一键部署/更新/预检/卸载启动器
    └── rogboot_install.ps1           旧版包装脚本（保留兼容）
```

> 文件夹 `DeploymentBackups/` 仅在真实机器部署后于本地生成，包含机器相关的固件备份、状态与日志；已被 `.gitignore` 排除，**不要上传到 GitHub 或 Release**。

---

## 故障排查

### 动画结束显示 `CHAINLOAD FAILED`，之后由固件回退进入系统

说明 RogBoot 未能拉起目标启动项，固件按 BootOrder 继续加载了下一项。检查 ESP 上的 `\EFI\ROG\ROGBOOT.LOG`：

- 应有 `WindowsBoot: unique auto-detected entry BootXXXX`（或 `manual selector active`）；
- 应有 `WindowsBoot: booting BootXXXX "HackBGRT" -> "\EFI\HackBGRT\loader.efi"`；
- v27.0.1 在短格式设备路径下应出现 `LocateDevicePath failed ...; fallback volume scan matched ...`；
- 随后应有 `WindowsBoot: LoadImage succeeded` 与 `CHAINLOAD_STARTIMAGE`。

常见处理：

| 现象 / 日志 | 原因 | 处理 |
|---|---|---|
| `No active chainload target entry found` | `Target` 描述不匹配 | 管理员运行 `bcdedit /enum firmware`，把 `Target` 改成实际描述，或设置 `BootEntry=BootXXXX` |
| `Multiple active chainload target entries found` | 存在多个同名启动项 | 明确设置 `BootEntry=BootXXXX`，不要猜测 |
| `SimpleFileSystem volume ... not found` | 早期开发构建或设备路径异常 | 更新到 v27.0.1 后重试；仍失败则提供 `ROGBOOT.LOG` |
| 动画不显示、显示 `ASSET ERROR` | `\EFI\ROG\ROG_ANIMATION.ROGPAK` 缺失/损坏 | 重新执行一键更新；核对 `SHA256SUMS.txt`；确认 `config.ini` 中 `BootMode` 与 `Debug.Enabled` |
| 画面卡顿或帧率低 | 固件/机器性能、4K 缩放、DirtyRect 未生效 | 查看日志 `Animation: profile`；尝试 `DisplayMode=1080p`、保持 `DirtyRect=1`；参考 `docs/TROUBLESHOOTING.md` |
| Secure Boot 拒绝/黑屏返回菜单 | EFI 未签名 | 备份 BitLocker 恢复密钥后按 `docs/SECURE_BOOT.md` 临时关闭 Secure Boot，或配置受信任签名 |
| 开机出现 BitLocker 恢复界面 | BIOS/启动链变化触发保护 | 按 `docs/BITLOCKER.md` 输入恢复密钥；进入系统后检查 `manage-bde -status`，必要时回滚启动项 |

回滚：运行 `powershell -ExecutionPolicy Bypass -File Tools\rogboot_onestep_deploy.ps1 -Uninstall`（管理员，输入 `UNINSTALL`），然后可重新启用 Secure Boot。

更多排障方法见 [`docs/TROUBLESHOOTING.md`](docs/TROUBLESHOOTING.md)。

---

## 安全与已知限制

- **未签名 EFI**：项目不包含微软 UEFI CA、厂商签名或私钥；正式启用 Secure Boot 前需要自行解决受信任签名，或仅在确认 BitLocker 恢复密钥可用后临时关闭 Secure Boot。不要删除或修改固件 PK/KEK/db/dbx 除非你完全理解风险。
- **不修改固件/系统**：RogBoot 只读固件变量与文件系统；部署脚本仅写 ESP `\EFI\ROG\` 并新增一个 `ROG Boot Animation Loader` 固件项。卸载只删除该记录项，不删除 Windows 文件。
- **真实机器验证范围**：首次一键部署/更新、U 盘 Demo 已在本机执行；v27.0.1 的短格式设备路径回退已在 QEMU 覆盖，但仍需在真实 B760M 上以 `ROGBOOT.LOG` 最终确认。
- **仅 UEFI x64 + FAT**：不支持 Legacy BIOS/CSM；动画资源不含音频；无法覆盖 POST/内存训练画面。
- **播放性能**：1920×1080 QOI 为软件解码；在较慢固件上可能自适应降至 24 FPS 并跳过迟到帧，最终 Logo 保证完整。非 16:9 GOP 使用最近邻整数缩放 + letterbox。
- **素材与商标**：ROG 动画、`2643.mp4` 及派生帧/ROGPAK 的版权/商标权归原权利人；本项目代码许可证不授予这些媒体内容的使用权。上传公开仓库前请确认素材再分发权限，或在公开仓库中移除受版权保护的媒体资产。
- **HackBGRT 独立性**：HackBGRT 2.6.0 不包含在本仓库中，属于第三方项目；本项目默认配置通过 `Target=HackBGRT` 调用已安装的固件项，不修改或再分发其文件。

---

## 发布 Release 的文件清单

GitHub 会在发布页面自动提供 `Source code (zip)` / `Source code (tar.gz)`，无需重复上传源码压缩包。建议直接上传以下构建产物：

### 必须上传

| 文件 | 说明 |
|---|---|
| `ROG-Boot-Animation-v27.0.1-win64.zip` | **推荐完整包**：包含 `Release/`（EFI、ROGPAK、配置、`SHA256SUMS.txt`、`README_INSTALL.txt`）、`一键部署Windows链式启动.cmd`、`Tools/rogboot_onestep_deploy.ps1`、`Tools/rogboot_deploy.ps1`、`docs/INSTALL_GUIDE.md`、`docs/RECOVERY_GUIDE.md`、`CHANGELOG.md`、`LICENSE`、`LICENSES/NOTICE.md`。解压后可离线完成 U 盘 Demo + 正式部署/更新。 |
| `ROG_USB_TEST.img` | 独立的 72 MiB FAT32 U 盘测试镜像（可直接 Rufus / Win32DiskImager / balenaEtcher 写入）。 |
| `SHA256SUMS.txt` | 所有发布文件的 SHA-256 校验清单（与包内、GitHub Release Notes 中的哈希一致）。 |

### 可选上传

| 文件 | 适用场景 |
|---|---|
| `RogBoot.efi` / `BOOTX64.EFI` | 只需要替换 ESP `\EFI\ROG\RogBoot.efi` 或手动部署的高级用户（两者为同一 RELEASE 二进制）。 |
| `ROG_ANIMATION.ROGPAK` | 只需要更新动画资源（例如 85% 居中版本）的用户。 |
| `ROG-Boot-Animation-v27.0.1-source.zip` | 若希望 Release 附件包含带完整 `Input/`/`Test/TestResults/` 的可复现源码包；GitHub 自动源码压缩包已足够时可不传。 |

### 不要上传

- `DeploymentBackups/`：包含本机固件启动项备份、状态文件、部署日志与 ESP 配置备份（含本机 GUID/路径）。
- `Test/QEMU/_work/`、临时工作镜像、`__pycache__/`、`.pyc`、IDE 配置、个人日志。
- 含个人隐私或未获授权的第三方媒体：若公开仓库不适合分发，`Input/2643.mp4`、`Input/Extracted/`、`Input/QOI/` 及 `Assets/ROG_ANIMATION.ROGPAK` 应仅在确认版权/商标许可后上传；Release 包中是否附带动画资源也请按同样标准判断。
- 任何 `*.pfx`、`*.pem`、私钥、签名证书、BitLocker 恢复密钥或固件变量转储。

**Release Notes 建议模板**：写清版本号（v27.0.1，首个公开版本）、变更点（85% 居中缩放、去水印、HackBGRT 链式目标、短格式 Boot#### 设备路径回退、更新模式；详见 `CHANGELOG.md`）、校验方法（`Get-FileHash -Algorithm SHA256`）、已知限制（未签名 Secure Boot、v27.0.1 实机验证状态）与升级方式（`一键部署Windows链式启动.cmd` → `UPDATE` → `REBOOT`，只覆盖 ESP `\EFI\ROG\`，不改 NVRAM）。

---

## 贡献

欢迎提交 Issue 与 Pull Request：

1. Fork 仓库并创建特性分支（`feature/...` 或 `fix/...`）。
2. 代码风格与现有文件保持一致；UEFI C 代码使用 EDK II 类型与 `STATIC` 约定，Python 使用标准库 + 现有工具风格。
3. 提交前请执行：
   - `python3 Tools/verify_rogpak.py --input Assets/ROG_ANIMATION.ROGPAK --png-dir Input/Extracted --compare-frames`
   - `python3 Test/UnitTests/test_tools.py`
   - `python3 Test/QEMU/run_tests.py --suite all --out Test/TestResults`
   - PowerShell 脚本修改后至少在 Windows PowerShell 5.1 与 PowerShell 7 下执行解析检查与 `-DryRun`。
4. 不要在 Issue/PR 中上传 `ROGBOOT.LOG` 中的个人路径、启动项 GUID 之外的隐私信息，也不要把 `DeploymentBackups/` 或受版权保护的原始视频/派生素材提交到公开仓库。
5. 涉及新增硬件/固件测试时，请说明主板型号、BIOS 版本、GOP 模式与测试结果；模拟测试与实机测试请明确区分。

---

## 许可证与声明

- **项目代码与原创文档**：采用 **MIT + No Capture License 1.1（MITNC-1.1）**，SPDX 标识 `LicenseRef-MITNC-1.1`，Copyright (c) 2026 ROG Boot Animation Loader contributors。许可证全文见根目录 [`LICENSE`](LICENSE) 与 [`LICENSES/MITNC-1.1.txt`](LICENSES/MITNC-1.1.txt)。该许可证为 source-available（非 OSI 开源），允许非 Excluded Party 自由使用、修改、合并、发布、分发、再许可及销售；保留文本与数据挖掘权利，并限制符合排除条件的 AI 模型提供方。完整定义与条件以 `LICENSE` 全文为准。
- **EDK II**：项目使用 EDK II（`edk2-stable202508`，BSD-2-Clause-Patent）的头文件、库与构建系统；EDK II 源码不随本仓库分发，请单独检出并遵守其许可证。
- **QOI**：QOI 格式由 Dominic Szablewski 创建（“Quite OK Image”，规范/参考实现为 MIT 许可证）。本项目 `Tools/qoi_codec.py` 与 `RogBoot/Animation/RogQoi.c` 按公开规范独立实现，不包含参考实现源码副本。
- **HackBGRT**：第三方独立项目，不随本仓库分发；本项目仅通过固件启动项调用用户自行安装的 HackBGRT。
- **测试辅助工具**：`RogBoot/Testing/Provision.*` 与 `WindowsStub.*` 仅用于 QEMU/OVMF 自动化测试，不是产品启动路径，也不会在真实部署中替换 `bootmgfw.efi`。
- **品牌与媒体素材**：详见 [`LICENSES/NOTICE.md`](LICENSES/NOTICE.md)。本项目不包含或修改 GIGABYTE BIOS/固件、ASUS 固件或 Microsoft Windows 启动文件；`2643.mp4` 及派生的 PNG/QOI/ROGPAK 属于用户提供的第三方媒体，不在代码许可证授权范围内。

---

## 变更日志

完整版本变更记录见 [`CHANGELOG.md`](CHANGELOG.md)。当前公开版本为 **v27.0.1**（2026-12-20，首个公开版本）。

---

## 文档索引

- 变更日志：[`CHANGELOG.md`](CHANGELOG.md)
- 架构与格式：[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)、[`docs/ROGPAK_FORMAT.md`](docs/ROGPAK_FORMAT.md)
- 硬件与安全：[`docs/HARDWARE_COMPATIBILITY.md`](docs/HARDWARE_COMPATIBILITY.md)、[`docs/SECURE_BOOT.md`](docs/SECURE_BOOT.md)、[`docs/BITLOCKER.md`](docs/BITLOCKER.md)
- 测试与部署：[`docs/USB_TEST_GUIDE.md`](docs/USB_TEST_GUIDE.md)、[`docs/INSTALL_GUIDE.md`](docs/INSTALL_GUIDE.md)、[`docs/RECOVERY_GUIDE.md`](docs/RECOVERY_GUIDE.md)、[`docs/TROUBLESHOOTING.md`](docs/TROUBLESHOOTING.md)
- 测试报告：[`docs/TEST_REPORT.md`](docs/TEST_REPORT.md)
- 可选增强研究：[`docs/OPTIONAL_RESEARCH.md`](docs/OPTIONAL_RESEARCH.md)
- 第三方与品牌声明：[`LICENSES/NOTICE.md`](LICENSES/NOTICE.md)

---

## 致谢

- [TianoCore EDK II](https://github.com/tianocore/edk2)：UEFI 开发框架与标准库；
- [QEMU](https://www.qemu.org/) 与 [OVMF](https://github.com/tianocore/edk2/tree/master/OvmfPkg)：UEFI 模拟测试环境；
- [QOI — Quite OK Image Format](https://qoiformat.org/)：Dominic Szablewski；
- [FFmpeg](https://ffmpeg.org/)、[Pillow](https://python-pillow.org/)：视频抽帧与图像处理；
- [HackBGRT](https://github.com/Metabolix/HackBGRT)：第三方 Windows Boot Manager 定制引导工具；
- 以及所有在真实硬件上测试、反馈日志与提出建议的用户。
