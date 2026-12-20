# 可选增强研究：BGRT、UEFI 音频与高分辨率优化（OPTIONAL_RESEARCH）

Phase 7 的增强项**不是 MVP 验收前提**，本项目仅做规范/兼容性研究与接口预留，未把它们编译进 `RogBoot.efi` 的启动路径，也不会让它们影响基础启动功能。

---

## 1. BGRT 静态 Logo 过渡

### 1.1 目标设想

```
ROG 完整动画 → ROG Logo 最后一帧 → BGRT 静态图像 → Windows 原生启动进度动画 → Windows 11
```

### 1.2 ACPI BGRT 的规范约束

BGRT（Boot Graphics Resource Table，ACPI 表签名 `BGRT`）是固件向操作系统提供“启动时已显示过的静态 Logo”的机制，规范要点：

- 表头包含 `Version`、`Status`、`ImageType`、`ImageAddress`（64 位物理地址）、`ImageOffsetX`、`ImageOffsetY`；ACPI 表头有标准校验和（Checksum 使整表字节和为 0）。
- `Status` 位：bit 0 `Displayed` 表示固件已把该图显示在屏幕上；bit 1 `OrientationOffset` 表示偏移量是相对屏幕右下角（旋转 180° 方向）。Windows 会读取该表并据此决定是否/如何显示启动 Logo；当启动画面被中断或 Logo 被覆盖时，固件需要正确更新 `Displayed` 状态（这是固件的责任）。
- `ImageType=0` 表示位图（BMP 格式的无文件头 DIB 像素数据）；Windows 也支持其他类型取决于版本，本次未做实现级验证。
- `ImageAddress` 指向的图像内存必须在 `ExitBootServices` 之后仍然有效（通常放在 `EfiReservedMemoryType` 或运行时可用保留区域），否则 OS 读取时可能已损坏/被覆盖。
- 规范要求同一系统只应有一个有效的 BGRT；主板已有 BGRT 时不得随意安装重复或冲突的表。

### 1.3 为什么本项目不实施

1. **BGRT 是静态图，不是视频**：无法通过 BGRT 在 Windows Boot Manager 内播放 MP4/H.264；它最多让 Windows 启动阶段显示一张静态 Logo。
2. **安装/替换 BGRT 通常需要修改固件**：BGRT 由固件在 POST 阶段发布。第三方 UEFI 应用要在启动前注入或替换 ACPI 表，通常需要改固件卷、DXE 驱动常驻或通过修改 ACPI 表的方式实现，这与本项目“禁止刷写/修改 GIGABYTE BIOS/固件卷”的硬约束直接冲突。
3. **Windows 对 BGRT 的信任/校验与行为不可控**：Windows 11 可能校验 ACPI 表、优先显示自身 logo 或忽略不受信任的表；不同版本行为差异未验证。若无法可靠让 Windows 识别自定义 BGRT，必须保留原 Windows 启动方式，不得魔改 Windows 文件。
4. **风险收益不成比例**：在 `bootmgfw.efi` 之前我们已经把最终 ROG Logo 定格显示（本程序末帧定格）；进入 Windows Boot Manager 后屏幕会切换到 Windows 自身的启动体验。强行注入 BGRT 风险高、收益只是一张静态图。

### 1.4 结论

**不实施 BGRT 注入。** 保留主板原有 BGRT（若有）与 Windows 原生启动方式；不安装重复或冲突的 BGRT 表。若未来有合规的固件合作/白名单签名渠道并取得明确授权，可另行研究在固件层更新 BGRT（不属于本独立 EFI 项目范围）。

---

## 2. UEFI 阶段音频（AAC → PCM → 硬件输出）

### 2.1 第一版为什么不实现

- 普通 UEFI 固件不提供通用音频播放协议（没有类似 GOP 的标准音频输出协议）；`EFI_SIMPLE_TEXT_OUTPUT` 等不支持音频。
- 主流主板板载 Realtek HDA codec 需要针对 HDA controller + codec 的驱动（verb 配置、stream、DMA、时钟、引脚路由）；仅靠 UEFI 标准接口无法假定可用。
- 即使有 HDMI/DP 音频，UEFI 阶段显卡音频驱动也不可用；AAC 解码还需要 AAC 解码器（FFmpeg 动态库在 UEFI 不可用）。
- 因此第一版 ROGPAK 不含音频、不播放音频；即使未来音频失败也不能影响动画与启动。音频不是第一版验收项。

### 2.2 预留架构接口（仅设计占位，不在当前 v27.0.1 构建中）

`RogBoot/Audio/RogAudio.h` 为未来扩展预留了接口定义（未加入 `RogBoot.inf` 编译，以免增加当前镜像体积与风险）：

```
AudioModule
 ├─ Audio Device Detection      （探测 HDA/其他可控制设备）
 ├─ Audio Output Initialization （配置控制器/Codec/采样率/声道/缓冲）
 ├─ PCM Decoder                 （AAC→PCM 离线预处理或轻量解码，第一版不启用）
 └─ Playback Controller         （与动画时间线同步、音量/静音保护、失败自动跳过）
```

未来实现约束（设计约定）：

- 离线工具可把源 AAC 转为 16-bit PCM WAV/自定义 PCM 块（独立资源），UEFI 运行时只做 PCM 输出；**不在 UEFI 中实现完整 AAC 解码器**。
- 设备不支持/无音频设备/初始化失败/缓冲欠载时**静默跳过**，不影响视频动画与链式启动。
- 固定安全音量上限与默认静音策略（或配置项），防止启动时爆音。
- 需逐主板验证音频控制器/Codec（Realtek ALC 系列型号差异大），并确保不干扰 Windows 音频驱动初始化。
- 当前 v27.0.1 完全不链接该模块，不读取音频，不改变动画/链式启动路径。

---

## 3. 高分辨率显示与平滑度优化

| 方向 | 现状 | 未来可研究 |
|---|---|---|
| 4K 输出 | `DisplayMode=Keep` 时按当前模式（若 4K）最近邻缩放；`DisplayMode=1080p` 可在固件提供 1080p 模式时切到 1080p 输出，由 GOP 缩放/显示器处理 | 双线性/面积缩放（代价：UEFI 下 CPU 与内存带宽）；分块缩放缓冲；硬件 2D/GPU Blt 加速（不可假设存在） |
| 2560×1440 | 算法为 1.5× 最近邻满屏（未实机） | 实测不同 GOP 模式/显卡的耗时，必要时增加预计算双线性权重 |
| 帧节奏 | 30 FPS 周期定时器 + 自适应 24 FPS + 迟到跳帧 | 检测显示器刷新/VSync（UEFI 无标准 VSync 协议）；双缓冲减少 Blt 等待；统计每帧 decode/draw 耗时细分 |
| 2K/4K 实机兼容性 | 未验证 | 在 B760M + RTX 5060 + 2K/4K 显示器上采集 `ROGBOOT.LOG` 的实测 FPS/缩放/late 统计 |

## 4. 其他可选方向

- 动画淡出/原生 Windows 进度衔接（需要 Windows Boot Manager 侧配合，非独立 EFI 能可靠控制）。
- 多语言 UI / 配置文件热加载（当前已支持 INI，但配置在启动时读取一次）。
- 更多链式启动消歧：图形化选择列表（当前多候选时安全拒绝并提示 `BootEntry=Boot####`）。
- 更强的实机自检：读取 SMBIOS/ACPI 信息写入日志（当前已记录 UEFI 架构、GOP、启动卷标/路径、Secure Boot 状态；未解析 SMBIOS PCB Revision）。