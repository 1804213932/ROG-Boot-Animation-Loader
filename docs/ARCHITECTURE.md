# 架构设计（ARCHITECTURE）

## 1. 总体流程

```
上电
  ↓
GIGABYTE 固件 POST / 内存训练（本项目不改 BIOS，无法覆盖）
  ↓
F12 Boot Menu 选择 U 盘（Demo）或固件 BootOrder 启动项（正式）
  ↓
固件加载并验证 \EFI\BOOT\BOOTX64.EFI 或 \EFI\ROG\RogBoot.efi（x64 UEFI Application）
  ↓
RogBoot.efi
  ├─ 取 EFI_LOADED_IMAGE_PROTOCOL，定位自身所在的 SimpleFileSystem 卷
  ├─ 读 \EFI\ROG\config.ini（缺失时用内置默认值）
  ├─ 读 SecureBoot / SetupMode / AuditMode / DeployedMode / PK / KEK / db / dbx（只读）
  ├─ 初始化键盘（SimpleTextInputEx + SimpleTextInput）
  ├─ 初始化 GOP：读取当前模式、PixelFormat、PixelsPerScanLine、FrameBuffer；查询 720p/1080p
  ├─ 清屏 + RogPakOpen（头/索引/CRC/长度/边界校验）
  ├─ RogAnimationRun（Timer 驱动逐帧读取 → CRC → QOI 解码 → 缩放 → 一次 GOP Blt）
  │     ├─ 任一时刻 ESC / S：跳到最终完整 Logo（250 ms 定格）→ 结束
  │     └─ F1：暂停并显示真实调试信息，Enter 继续
  ├─ BootMode=Demo：显示结果页 → 等待按键/30 秒 → 返回固件（或 R 重启）
  └─ BootMode=Chainload：WindowsBoot 识别并加载原 Windows Boot Manager
```

异常路径：GOP 不可用 → 明确的 GOP 错误页（若 ConOut 可用）→ 按任意键/30 秒返回固件；ROGPAK 缺失/损坏 → 资源错误页；链式启动失败 → 诊断页（显示 BootOrder 数量、名称匹配数、是否调用过 LoadImage/StartImage、错误码）→ 返回固件。

**从不调用 `ExitBootServices()`**；链式启动完全交给 `LoadImage()` + `StartImage()`，由固件和原 Windows Boot Manager 完成后续启动。

---

## 2. 模块职责

| 模块 | 文件 | 职责 |
|---|---|---|
| 应用入口 | `RogBoot/RogBoot.c` | 主流程、配置加载、错误页、Demo 结果页、F1 暂停页、链式启动调用 |
| 公共定义 | `RogBoot/RogCommon.h` | 路径常量、大小限制、超时、日志级别 |
| 配置 | `Config/RogConfig.c` | ASCII INI 解析（`;`/`#` 注释、大小写不敏感键、缺省默认值、未知键警告） |
| 图形 | `Graphics/RogGraphics.c` | GOP `LocateProtocol`、模式查询、可选 `SetMode`、16:9 整数等比 letterbox、最近邻缩放缓冲、`Blt` 呈现 |
| 动画引擎 | `Animation/RogAnimation.c` | UEFI 周期定时器 + `WaitForEvent` 帧节奏、按需读取帧、自适应 24 FPS、迟到跳帧、末尾 Logo hold、跳过/暂停回调 |
| 容器 | `Animation/RogPak.c` | ROGPAK v1.0 头/索引/数据区校验（魔数、版本、尺寸、索引连续性、CRC、文件长度、溢出与越界保护） |
| QOI 解码 | `Animation/RogQoi.c` | UEFI 运行时 QOI 解码到复用 BGRA 缓冲；检查输出尺寸/流完整性；最坏情况大小 `14 + w*h*5 + 8` |
| CRC-32 | `Animation/RogCrc32.c` | 标准 IEEE 802.3 CRC-32（与 Python `zlib.crc32` 一致） |
| 输入 | `Input/RogInput.c` | 优先 `EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL`，回退 `EFI_SIMPLE_TEXT_INPUT_PROTOCOL`；ESC/S 跳过、F1 调试、R 重启、任意键继续 |
| 链式启动 | `Boot/WindowsBoot.c` | 解析 `BootOrder` / `Boot####` / `EFI_LOAD_OPTION` / 设备路径；唯一匹配才加载；验证 FAT 卷与 PE 文件；`LoadImage` + `StartImage` |
| 安全状态 | `Security/SecureBoot.c` | 读取 `SecureBoot`/`SetupMode`/`AuditMode`/`DeployedMode`；探测 PK/KEK/db/dbx 是否存在及大小（先 ImageSecurityDatabase 命名空间，再 GlobalVariable 命名空间）；解析自身 PE 证书表；只读 |
| 日志 | `Debug/RogDebug.c` | 64 KiB 内存日志缓冲；`RogLogFlush()` 重写 `\EFI\ROG\ROGBOOT.LOG`；串口（`EFI_SERIAL_IO_PROTOCOL`）实时输出；测试事件 `@@ROGBOOT_EVENT:<NAME>@@` |
| 文件 | `Common/RogFile.c` | FAT 卷打开/文件读取（分块）、大小查询、UTF-16 路径处理 |
| 测试辅助 | `Testing/Provision.c`、`Testing/WindowsStub.c` | **仅测试用**：写入测试 NVRAM 启动项并重启；假冒 `bootmgfw.efi` 写标记后关机。不进入正式 Release |

---

## 3. GOP 图形子系统

### 3.1 初始化

- `gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid)`；若失败则进入 GOP 错误安全退出，不无限等待。
- 记录当前模式索引、`Mode`/`MaxMode`、当前分辨率、`PixelFormat`、`PixelsPerScanLine`、`FrameBufferBase`、`FrameBufferSize`。
- 遍历 `QueryMode()` 查找 `1280×720` 与 `1920×1080`（任取 PixelFormat 可用的精确尺寸模式），仅记录，不强制切换。
- `DisplayMode=Keep`：保留固件当前模式。
- `DisplayMode=1080p`（默认）或 `720p`：仅当固件支持对应精确模式时调用 `SetMode()`；`SetMode()` 失败为非致命警告并继续使用当前模式。**不会尝试固件未报告的分辨率**。
- 模式切换后重新读取 `Mode->Info` 的当前分辨率与 PixelFormat。

### 3.2 像素格式与 Blt

- 不直接写线性 FrameBuffer，所有输出走 `EFI_GRAPHICS_OUTPUT_PROTOCOL->Blt()`：
  - 清屏：`EfiBltVideoFill`（纯黑，整屏一次）。
  - 每帧：`EfiBltBufferToVideo`（整帧一次提交，避免同帧内多次写入造成撕裂/闪烁）。
- 源帧解码为 `EFI_GRAPHICS_OUTPUT_BLT_PIXEL`（BGRA 字节序 `B,G,R,X`，X=0xFF 或 0），GOP 支持 `PixelRedGreenBlueReserved8BitPerColor`、`PixelBlueGreenRedReserved8BitPerColor`、`PixelBitMask`、`PixelBltOnly` 等由固件 Blt 处理；不假设线性帧缓冲格式。
- 若某帧 `Blt` 返回错误，计入 `DrawErrors`，继续安全流程；错误累积会被统计并在结果页/日志中报告。

### 3.3 等比适配算法

设源 `SrcW×SrcH`（1920×1080），当前 GOP 屏 `W×H`：

```
若 W * SrcH >= H * SrcW  （屏幕比源更宽，如 1024×768）:
    DestH = H
    DestW = (H * SrcW + SrcH/2) / SrcH      // 四舍五入整数
否则（屏幕更窄，如 4:3 不适用时的超窄屏）:
    DestW = W
    DestH = (W * SrcH + SrcW/2) / SrcW
DestW = min(DestW, W); DestH = min(DestH, H)
DestX = (W - DestW) / 2; DestY = (H - DestH) / 2
```

- 目标区域严格保持 16:9，不拉伸、不裁切主体。
- `DestW == SrcW && DestH == SrcH`：直接把解码缓冲 `Blt` 到 `(DestX, DestY)`（1920×1080 GOP 即此直出路径）。
- 其他尺寸：预分配一块 `DestW×DestH` 的 `ScaleBuffer` 和长度 `DestW` 的 `XMap`（`XMap[x] = (x*SrcW)/DestW`）；每帧逐行 `y → (y*SrcH)/DestH`，最近邻复制到 `ScaleBuffer`，再一次 `Blt` 到 `(DestX, DestY)`。
- 黑边：清屏时整屏写黑一次；每帧只覆盖中间 16:9 区域，因此黑边保持纯黑且无需每帧重绘整个背景。
- 已测（QEMU OVMF，1080p 源）：1920×1080 → 直接 Blt；1280×720 → `1280×720` 缩放；1024×768 → `1024×576 @ (0,96)`；最终帧与 Python 按同一公式生成的期望图逐像素一致（0 差异）。2560×1440 与 3840×2160 未实机/未在 QEMU 中测试，但算法与 1024×768 同为等比缩放路径。

---

## 4. 动画播放引擎

### 4.1 资源生命周期

- `RogPakOpen` 在播放前一次性校验文件头、版本、尺寸、索引边界、Header/Index/Data CRC32、每帧范围连续性与文件总长度；失败立即进入资源错误页，**不会播放半损坏动画**。
- 每次从 ROGPAK 读取当前帧压缩数据到 `Compressed` 缓冲（上限 `maxFrameSize`）；`RogPak` 带 256 KiB 顺序预读缓存，把每帧一次 `SetPosition+Read` 合并为约 4 帧一次大块读，避免大块读造成长尾卡顿。逐帧 CRC32 → QOI 解码到唯一复用的 `FrameBuffer`（1920×1080 BGRX，约 8.3 MiB）。**不一次性解码或常驻全部 136 帧**。
- 缩放缓冲仅在需要缩放时分配一次并复用。

### 4.2 帧时序

- 定时器周期：`Period = round(10,000,000 * FpsDen / FpsNum)`（100ns 单位；30/1 → 333,333 → 约 33.333 ms），最小 1 ms。
- 使用 `gBS->SetTimer(TimerEvent, TimerPeriodic, Period)` + `gBS->WaitForEvent(1, &TimerEvent, &EventIndex)` 驱动每一帧；不使用忙等待。
- 首帧（index 0）解码显示后触发 `PLAYBACK_START`，后续帧在周期定时器节拍上逐帧呈现。
- 时间统计使用 TSC（启动时用 100 ms UEFI `Stall` 校准 ticks/µs）；实测 FPS 在每次运行中由真实帧间隔计算，不硬编码。

### 4.3 末尾空帧与最终 Logo 定格

对当前素材的实测：30 FPS 抽帧共 136 帧（index 0..135）；第 130 帧（`frame_0130.png`）是最后一个完整 ROG Logo；131..135 仅黑底（原视频在完整 Logo 后硬切黑，右上角水印已在派生帧中清为纯黑）。处理方式：

- ROGPAK 保留全部 136 帧（不篡改原序列、不删过渡帧）。

### 播放性能优化（当前版本）

1. **1080p 直出优先**：默认 `DisplayMode=1080p`，固件提供精确 1920×1080 GOP 模式时切换并零缩放 Blit。
2. **QOI 快速解码**：像素用打包 32-bit 写，RUN 数据块用 64-bit 成对写；解码同时输出非黑内容包围盒 `ContentBounds`。
3. **脏矩形局部缩放/Blt**：`DirtyRect=1` 时只画上一帧与当前帧非黑内容包围盒的并集；对 1080p 素材平均仅占整屏约 5.3%，大幅减少缩放与 GOP 传输像素。
4. **YMap / 行复用缩放**：预计算 XMap 与 YMap 替代逐行 64 位除法；最近邻放大遇到重复源行时用 `CopyMem`，并支持按矩形局部缩放。
5. **256 KiB 顺序预读缓存**：顺序播放时一次读多帧，降低 USB 协议栈小读开销；最后仍逐帧 CRC32 校验。
6. **Profile 日志**：`Animation: profile ...` 输出平均/最大 read、decode、scale、blt、render 耗时与 dirty/full Blit 次数、总 Blit 像素数；Demo 结果页与 F1 暂停页也显示摘要。
- 头字段 `HoldFrameIndex=130`（由 `encode_qoi.py` 根据“末尾活跃像素归零”自动检测并可由参数覆盖）。
- 播放顺序：0..130 逐帧显示 → 把最后完整 Logo 持续显示覆盖 131..135 的 5 个时间槽（约 166.7 ms）→ 额外 `ROG_FINAL_HOLD_MS=1200 ms` 以 50 ms 定时器循环保持最终 Logo（可被 ESC/S 提前结束，F1 可暂停查看调试页）。
- 因此屏幕时间线：`0..130` 帧约 4.367 s + 尾槽 0.167 s + 额外定格 1.2 s ≈ 5.73 s；动画视觉长度与原视频 4.52 s 对应（最终 Logo 定格是延长显示，不是增删画面）。日志实测 `totalRun` 约 5.71 s。

### 4.4 性能自适应与失败降级

- 30 FPS 下若连续 3 帧超过帧周期，切换到 24 FPS（`ROG_ADAPTIVE_MIN_FPS=24`），记录 `adaptive24=YES` 与 `ADAPTIVE_FPS_24` 事件；实际帧率日志记录 `finalFps`。
- 24 FPS 下仍持续迟到时，跳过部分迟到帧索引，但 **最终完整 Logo 帧（HoldFrameIndex）始终渲染**；统计 `lateTicks` / `lateSkips`。
- 解码/绘制失败计数；关键帧（末帧）失败则终止动画并进入安全错误路径（Demo 结果页显示失败；Chainload 视返回状态安全处理）。不会出现未初始化图像或花屏：所有缓冲分配后零初始化，首帧写入前不会显示。
- 结果页/日志报告 `played`（实际呈现次数）、`sequential`、`intervals`、`avgInterval`、`min/max`、`measuredFPS`、`valid`、`lateTicks`、`lateSkips`、`decodeErrors`、`drawErrors`、`adaptive24`、`finalFps`。`played=131` 指 0..130 共 131 次呈现，并不表示 136 帧都被逐帧解码绘制。

### 4.5 键盘交互

| 按键 | 行为 |
|---|---|
| `ESC` / `S` / `s` | 立即结束逐帧播放，解码并显示最终完整 Logo（frame 130），停留 `ROG_SKIP_SETTLE_MS=250 ms` 后结束（Demo 进入结果页；Chainload 进入 Windows 链式启动）。若已在最终 Logo 定格阶段，则结束定格。 |
| `F1` | 暂停定时器，显示调试页（真实 GOP 当前模式/支持的 720p/1080p/PixelFormat/帧缓冲、ROGPAK 版本/尺寸/帧数/CRC、当前帧、播放统计、Secure Boot 状态、启动设备、配置）；再按 `Enter` 恢复播放并恢复定时器；`ESC` 可中止暂停并跳到最终 Logo。 |
| 其他键 | 播放期间忽略，不影响自动播放；结果页/错误页任意键返回。 |
| `R` / `r` | 仅在 Demo 结果页有效：请求 warm reset。 |

无键盘输入时动画自动播放、定格并进入后续流程（结果页 30 秒超时自动返回）。所有输入轮询基于 `RogInputPoll`（每个定时器节拍检查一次，不在播放循环忙等）。

---

## 5. Windows 11 链式启动

### 5.1 启动项识别算法

1. 读取 `BootOrder`（`EFI_GLOBAL_VARIABLE`）：校验属性/大小/偶数长度，读取失败或为空 → 报错不猜测。
2. 按 BootOrder 顺序读取每个 `Boot####`，解析 `EFI_LOAD_OPTION`（`Attributes`、`FileListLength`、`Description` UTF-16、`DevicePath`、`OptionalData`）；跳过无 `LOAD_OPTION_ACTIVE` 的项。
3. 对每个活动项：
   - 从设备路径取出文件路径（`FILEPATH_DEVICE_PATH` 节点，支持多节点），转成反斜杠/正斜杠规范路径；
   - `NameMatch`：Description 含配置的 `Target`（默认 `"Windows Boot Manager"`，不区分大小写）；日志记录 `nameMatch/pathMatch`；
   - `PathMatch`：路径为 `\EFI\Microsoft\Boot\bootmgfw.efi`；
   - 仅 `NameMatch` 且不是本次自动识别之外的 ROG 自身项才作为候选；`PathOnlyMatchCount` 单独统计但**不**作为自动候选（防误指向其他系统）。
4. 选择策略：
   - 配置 `BootEntry=Boot####`（或 4 位十六进制）时，只接受该启动项（必须活动、名称匹配、指向 `bootmgfw.efi`），否则报错；用于多候选时的人工消歧。
   - 未指定 `BootEntry` 且 `AutoDetect=1`：名称匹配候选数必须**恰好为 1**；0 个 → `No active Windows Boot Manager entry found`；≥2 个 → `Multiple active Windows Boot Manager entries found (N); set [Windows] BootEntry=Boot#### explicitly`，**不猜测、不 LoadImage**，进入诊断页并安全返回。
   - `AutoDetect=0` 且无 `BootEntry` → 直接拒绝。
5. 对选中的项：
   - 由 `DevicePath` 的 `HARDDRIVE_DEVICE_PATH` + `SimpleFileSystem` 定位卷；验证卷存在、目标文件可读、大小合理、PE 头为 `MZ` + `PE\0\0` + `OptionalHeader.Magic=0x20B`（PE32+）。
   - `gBS->LoadImage(FALSE, ImageHandle, DevicePath, NULL, 0, &ChildHandle)`；若 Boot#### 带 `OptionalData`，附加到子 `LoadedImage->LoadOptions`。
   - `gBS->StartImage(ChildHandle, &ExitDataSize, &ExitData)`。真实 `bootmgfw.efi` 正常情况下不返回；若返回则显示链式失败页并安全返回/卸载。
   - 任何失败（卷找不到、文件不可读、LoadImage/StartImage 返回错误）都有诊断与安全退出，**不调用 ExitBootServices**，不修改 NVRAM/ESP/BCD。

### 5.2 日志关键字

`WindowsBoot: BootOrder has N entries`、逐项 `Boot%04X active=... desc="..." path="..." nameMatch=... pathMatch=...`、`WindowsBoot: unique auto-detected entry Boot0010`、`WindowsBoot: volume found, target readable, PE magic OK, size=...`、`WindowsBoot: LoadImage succeeded, child handle=...`、`LoadImage succeeded`、`StartImage` 事件与 `WindowsBoot: result status=...`。在调用 `StartImage` 前强制 `RogLogFlush()`，确保交接后不返回也能在 `ROGBOOT.LOG` 留下链式记录。

---

## 6. Secure Boot 检测（只读）

- `RogSecureBootRead()` 读取 `SecureBoot`、`SetupMode`、`AuditMode`、`DeployedMode`（GlobalVariable，1 字节）。
- 探测 `PK/KEK/db/dbx` 是否存在及变量大小：先查 `EFI_IMAGE_SECURITY_DATABASE_GUID` 命名空间，若不存在再查 `EFI_GLOBAL_VARIABLE`（OVMF 的 PK/KEK 位于全局命名空间，而 db/dbx 位于 ImageSecurityDatabase 命名空间；实机固件实现可能不同，因此两处都只读探测）。**绝不写、删或修改变量**。
- 解析自身 PE 头 `DataDirectory[EFI_IMAGE_DIRECTORY_ENTRY_SECURITY]`（文件偏移 + 大小）判断是否有 Authenticode 证书表；只报告，不执行密码学验签。
- 结论文字区分：`DISABLED`、`ENABLED`（运行中即说明固件启动策略已接受本镜像）、`NOT_PRESENT`、`UNKNOWN`；并报告 `SetupMode` 与 `certTable`。详见 `docs/SECURE_BOOT.md`。

---

## 7. 日志与测试事件

- 日志级别 INFO/WARN/ERROR；内存缓冲 64 KiB；`RogLogFlush()` 通过 FAT 卷重写 `\EFI\ROG\ROGBOOT.LOG`（使用 `GetInfo/SetInfo` 设置文件大小，避免依赖不存在的 `SetSize`）。`Debug.Enabled=0` 时仍记录 `WriteLog=1` 所需日志，但不在屏幕绘制调试文字。
- 串口输出（若存在 `EFI_SERIAL_IO_PROTOCOL`）：普通日志镜像 + 机器可读事件 `@@ROGBOOT_EVENT:<NAME>@@`，用于 QEMU 自动化测试同步。
- 事件：`BOOT_START`、`BOOT_BANNER`、`GOP_READY`、`PASS_BEGIN`、`PLAYBACK_START`、`FINAL_FRAME`、`ANIMATION_COMPLETE`/`ANIMATION_SKIPPED`/`ANIMATION_FAILED`、`DEBUG_PAUSE`/`DEBUG_SCREEN`/`DEBUG_RESUME`、`SKIP_KEY`、`SKIP_HOLD`、`ADAPTIVE_FPS_24`、`LOOP_RESTART`、`RESULT_SCREEN`、`ASSET_ERROR_SCREEN`、`GOP_ERROR_SCREEN`、`APP_CHAINLOAD_START`、`CHAINLOAD_BEGIN`、`CHAINLOAD_LOADIMAGE`、`CHAINLOAD_STARTIMAGE`、`CHAINLOAD_CHILD_RETURNED`、`CHAINLOAD_FAIL`、`CHAINLOAD_FAIL_SCREEN`、`ANIMATION_DONE_HOLDING_FINAL`、`APP_EXIT` 等。

---

## 8. 构建与包结构

- EDK II 包：`RogBoot/RogBoot.dec`（PACKAGE）、`RogBoot/RogBoot.dsc`（Platform）、`RogBoot/RogBoot.inf`（Application 模块），测试模块 `Testing/Provision.inf`、`Testing/WindowsStub.inf` 也列入 DSC 并在每次构建时产出。
- DSC 额外库：`StackCheckLibNull`、`RegisterFilterLibNull`；`PcdUefiLibMaxPrintBufferSize=2048`。工具链 `GCC5`（Linux）或 `VS2022`（Windows 参考脚本）。
- 入口均为 `UefiMain`；无 `RogBoot.h`（原目录清单中的占位文件由 `RogCommon.h` 承担公共声明）。
- EDK II 依赖需拉取 `MdePkg/Library/MipiSysTLib/mipisyst` 子模块，并在首次构建前 `make -C BaseTools/Source/C`。

---

## 9. 设计取舍与安全边界

- **独立应用、零固件修改**：不刷 BIOS、不改 BIOS 模块/Logo/固件卷、不安装 ASUS 固件、不覆盖 `bootmgfw.efi`、不改 BCD、不清 Secure Boot 密钥、不操作 TPM/BitLocker、不自动改 NVRAM/BootOrder。
- **Demo 默认**：默认配置 `BootMode=Demo`，所有写操作只可能发生在其自身启动介质上的 `ROGBOOT.LOG`。
- **显式部署**：正式安装只通过 `Tools/rogboot_deploy.ps1` 的 `-Action Install -ConfirmApply` + 手动键入确认；只新增一个启动项，不改动已有项；卸载只删除该自定义项。
- **可验证性**：每条动画/链式流程都有日志、串口事件、QEMU 截图与结果 JSON 支撑；实机未测项目在报告与 README 中明确标注。