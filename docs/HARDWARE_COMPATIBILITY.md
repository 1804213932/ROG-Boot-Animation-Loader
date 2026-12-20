# 硬件兼容性与目标平台说明（HARDWARE_COMPATIBILITY）

## 1. 目标平台（唯一绑定型号）

| 项目 | 值 |
|---|---|
| 主板 | **GIGABYTE B760M GAMING X DDR4 GEN5**（技嘉，Intel B760） |
| BIOS 类型 | UEFI（AMI Aptio V / AMI BIOS） |
| 目标固件版本（本机只读探测） | **F3**（`SMBIOSBIOSVersion=F3`，`ReleaseDate=2025-09-18`，`Manufacturer=American Megatrends International, LLC.`） |
| PCB Revision | **未能通过软件读出**：`Win32_BaseBoard.Version = "x.x"`（SMBIOS 占位符）。请目视主板 PCB 丝印上的 `REV:1.x` 并手动记录；本项目**不更新 BIOS**，也不要为了读取版本而刷写固件 |
| 启动方式 | UEFI + GPT（本机系统盘 `ZHITAI TiPlus7100 1TB` NVMe，GPT，`IsSystem=True`） |
| 操作系统 | Windows 11 x64（本机为 Windows 11 专业工作站版 Insider Preview，10.0.29716） |
| 当前显卡（Windows 驱动层探测） | `NVIDIA GeForce RTX 5060`，驱动 `32.0.16.2124`，Windows 桌面当前 2560×1440@180Hz（另有 3 个虚拟显示适配器） |
| 本机 Secure Boot（只读注册表） | `UEFISecureBootEnabled = 1`（已启用；非管理员下 `Confirm-SecureBootUEFI` 访问被拒绝） |
| 本机 BitLocker / TPM | 非管理员权限查询被拒绝，**状态未知**；正式部署前请由管理员运行 `manage-bde -status` 并备份恢复密钥 |

> 严禁混用资料：不要套用 **B760M GAMING X DDR5**、**B760M GAMING X WIFI6E** 或其他兄弟型号的手册/BIOS/固件设置。仅本型号的手册、BIOS 版本和固件行为适用于本项目。

## 2. 官方手册查阅记录

已查阅技嘉官方合并手册（Rev. 1002，简体中文 PDF，封面/适用范围包含 **B760M GAMING X DDR4 GEN5 (B760M G X DDR4 GEN5)**）：

- 来源：`https://download.gigabyte.com/FileList/Manual/mb_manual_b760m-g-x-series-gen5_1002_sc.pdf`
- 与本项目相关的要点（按手册原文含义整理）：
  - **`<F12>`：BOOT MENU** —— 开机自检时按 F12 进入启动设备选择菜单，用方向键选择本次优先启动设备并回车。手册说明该选择**只对本次开机有效**；重启后仍按 BIOS Setup 中设置的启动顺序启动。这正适合 U 盘独立 Demo 测试（不改日常启动顺序）。
  - **`<DEL>`：BIOS Setup / Q-Flash** —— 仅由用户人工进入查看/修改设置；本项目不调用 Q-Flash、不刷写 BIOS。
  - 主板支持 Windows 11 64-bit；集成 Realtek 音频等（第一版 UEFI 阶段不使用音频）。
- 手册为系列合并文档，本文档只引用与 **B760M GAMING X DDR4 GEN5** 直接对应的通用 F12/BIOS 入口说明，不引用其他型号的供电、M.2、无线或 DDR5 参数。

## 3. 启动路径

```
上电 → 技嘉 POST/内存训练（不可被本项目覆盖）
     → 连续按 F12 → GIGABYTE BOOT MENU
     → 选择 UEFI USB 设备（U 盘内 \EFI\BOOT\BOOTX64.EFI）
     → RogBoot.efi → 播放 ROG 动画 → Demo 结果页 / 链式启动
```

F12 Boot Menu 中的 U 盘项必须选择带 **UEFI** 前缀/标识的那一项；若 U 盘以 Legacy/CSM 方式出现，固件不会加载 EFI 应用（项目仅支持 UEFI）。

## 4. GOP 兼容性设计

- 不假设核显或独显：只通过 `EFI_GRAPHICS_OUTPUT_PROTOCOL` 工作，不依赖 NVIDIA/AMD/Intel 专有驱动或 UEFI 私有接口。RTX 5060 在 POST 阶段由显卡 UEFI GOP（或平台 GOP）提供 GOP；若固件没有暴露 GOP，程序显示明确错误（或返回固件）并安全退出，不无限等待。
- 不假设显示器分辨率相同：读取 GOP 当前模式的 `Width/Height`、`PixelFormat`、`PixelsPerScanLine`、`FrameBufferBase/Size`；若模式列表中存在 1280×720 / 1920×1080 仅记录；`DisplayMode=Keep` 保持当前固件模式；默认配置请求 `DisplayMode=1080p`。
- 不强制切换不支持的模式：只有 `DisplayMode=720p/1080p` 且 `QueryMode()` 找到**精确尺寸**模式时才调用 `SetMode()`；`SetMode` 失败只是警告并继续；其他任何请求保持当前模式。
- 不直接写 FrameBuffer：全部经 `EFI_GRAPHICS_OUTPUT_PROTOCOL.Blt()`，兼容 RGBX / BGRX / BitMask / BltOnly 等由固件实现的像素格式。
- 16:9 保持：任何 GOP 模式都按整数等比 letterbox 缩放（最近邻），黑边填充，不拉伸、不裁切主体 Logo。
- 4K 建议：默认 `DisplayMode=1080p` 会请求 1920×1080 GOP 模式实现零缩放直出；若固件不提供该模式则自动保持当前模式并走最近邻缩放，观察日志 `GOP: scaler ...`、`adaptive24`/`lateSkips`。也可显式设 `DisplayMode=Keep` 保留固件 4K 模式。

### 4.1 分辨率测试矩阵

| GOP 模式 | 路径 | 测试情况 | 结果 |
|---|---|---|---|
| 1024×768（4:3） | 缩放 + 上下黑边 | QEMU OVMF 自动测试 `demo_keep_1024x768` | 目标区域 `1024×576 @ (0,96)`，黑边外非黑像素 0，最终帧 0 像素差异 |
| 1280×720（16:9） | 等比缩放（1080p 源） | QEMU OVMF `demo_720p_scaled`（配置切到 720p） | 0 像素差异，脏矩形缩放 |
| 1920×1080（16:9） | 直接 Blt | QEMU OVMF `demo_1080p_exact`（默认 1080p） | 0 像素差异，无缩放缓冲 |
| 2560×1440（16:9） | 算法上为精确满屏 | **未在 QEMU/实机验证** | 本机 Windows 桌面为 2560×1440，但 UEFI GOP 当前模式未知，需实机日志确认 |
| 3840×2160（16:9） | 2× 最近邻放大 | **未在 QEMU/实机验证** | 预期 `nearest-neighbour` 满屏；性能与观感需实机确认 |

说明：`DisplayMode=Keep` 下 OVMF 默认 1024×768；`720p/1080p` 切换测试证明 `SetMode` + 重新取 `Mode->Info` + 缩放路径工作正常。实机 B760M 的 GOP 模式列表/当前模式以 `ROGBOOT.LOG` 中 `GOP: found; mode=...`、`GOP: modes available ...` 为准。

### 4.2 内存与性能预算

| 项目 | 大小 |
|---|---|
| 单帧解码缓冲（BGRX） | 1920×1080×4 = 8,294,400 字节 |
| ROGPAK 预读缓存 | 256 KiB |
| 缩放缓冲（最大按 1920×1080 计） | 1920×1080×4 = 8,294,400 字节（仅缩放时分配） |
| 压缩帧缓冲 | `MaxFrameSize`（当前素材 120,394 字节，上限 32 MiB 校验） |
| ROGPAK 索引表 | 136×16 = 2,176 字节 |
| 日志内存缓冲 | 64 KiB |
| 峰值估算 | 约 12–13 MiB（不含 EDK II 栈/堆开销）；QEMU 测试使用 `-m 512` 通过 |

- 帧节奏：UEFI 周期定时器 33.333 ms + `WaitForEvent`；不忙等；逐帧读取/解码，不一次性加载全部帧。
- OVMF 实测（QEMU TCG，1024×768 Keep）：`avgInterval≈33.48 ms`、`measuredFPS=29.87`、`lateSkips=0`、`adaptive24=NO`、`decodeErrors=0`、`drawErrors=0`；`PLAYBACK_START→FINAL_FRAME` 墙钟 4.341 s（含尾槽 hold），完整 `totalRun≈5.71 s`（含额外 1.2 s Logo 定格）。
- **实机性能未知**：OVMF 数字只证明逻辑正确与在模拟环境中可达到约 30 FPS，不代表 B760M 真实固件/RTX 5060 GOP 的实测帧率。若实机较慢，程序会自动降级到 24 FPS 并跳迟到帧；最终 Logo 始终显示；日志会给出真实 `measuredFPS` 与 `adaptive24`。

## 5. 实机测试前检查清单（由用户执行）

1. 目视记录主板 PCB `REV` 丝印；BIOS 版本已在系统内读为 F3（不要更新 BIOS）。
2. 管理员 PowerShell 运行 `Scripts\verify_environment.ps1 -IncludeHardware -JsonOut hardware.json` 记录真实平台信息（Secure Boot、BitLocker、GPU、BCD 摘要）；普通权限下部分查询会被拒绝。
3. 备份 BitLocker 恢复密钥（见 `docs/BITLOCKER.md`）。
4. 确认 Secure Boot 状态：若为开启（本机注册表显示 `UEFISecureBootEnabled=1`），未签名测试 EFI 会被拒绝。测试 U 盘 Demo 可在 BIOS 中人工临时关闭 Secure Boot（先完成第 3 步）；正式部署需受信任签名（见 `docs/SECURE_BOOT.md`）。
5. 按 `docs/USB_TEST_GUIDE.md` 使用 FAT32 U 盘、F12 启动；测试完成后把 `\EFI\ROG\ROGBOOT.LOG` 与屏幕结果页信息记录到 `docs/TEST_REPORT.md` 的“实机待填”栏（若你希望回传）。
6. 不修改内部 ESP、不改 BootOrder、不改 Secure Boot 密钥；只有 Demo 验证通过并明确授权后才进入正式部署。