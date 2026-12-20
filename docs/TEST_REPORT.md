# 测试报告（TEST_REPORT）

报告日期：2026-12-20（UTC+8）  
项目：ROG Boot Animation Loader **v27.0.1**（首个公开版本；1080p、去水印、内容 85% 居中缩放、HackBGRT 链式启动与短格式设备路径回退）  
目标机：GIGABYTE B760M GAMING X DDR4 GEN5（BIOS F3，只读探测 Secure Boot 已启用）

**结论先行：** 资源转换（1920×1080@30，136 帧，去近黑底噪与水印，内容 85% 居中缩放）、EDK II DEBUG/RELEASE 编译、Python 单元测试 **13/13**、QEMU + OVMF 自动化测试 **18/18** 全部通过。用户已反馈 U 盘 Demo 正常；首次一键部署与原地更新已在本机 Windows 11 + B760M 成功执行。**v27.0.1 的真机链式启动结果（`Boot0001 "HackBGRT"` → 进入 Windows）尚待实机重启后的 `ROGBOOT.LOG` 最终确认**；本报告中的 QEMU 结果仅代表模拟环境验证，不等同于真实主板验收。

---

## 1. 测试环境

| 项目 | 值 |
|---|---|
| 云主机 OS | Ubuntu 22.04.5 LTS，Linux 6.6.95 x86_64 |
| 编译器 | gcc 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.5） |
| EDK II | `edk2-stable202508`，commit `d46aa46c8361194521391aa581593e556c707c6e`；工具链 GCC5 |
| Python | 3.12.11 + Pillow 10.4.0 |
| FFmpeg / FFprobe | 4.4.2-0ubuntu0.22.04.1 |
| QEMU / OVMF | QEMU 6.2.0；OVMF 2022.02（`OVMF_CODE_4M*.fd` / `OVMF_VARS_4M*.fd`），测试签名 snakeoil |
| 本地 Windows | Windows 11 专业工作站版 Insider Preview 10.0.29716 x64，PowerShell 5.1 / 7.6.4；部署脚本以管理员执行 |
| 测试驱动 | `Test/QEMU/run_tests.py`（`-machine q35 -m 512 -smp 2`，USB xHCI + FAT32 临时镜像，UNIX monitor 截图/按键） |

所有 QEMU 测试仅操作临时目录中的 FAT32 镜像副本与 OVMF 变量副本，不接触宿主机磁盘、ESP 或 NVRAM。最新结果位于 `Test/TestResults/`。

---

## 2. 源视频与 85% 去水印资源

### 2.1 源文件（未改动）

| 属性 | 实测值 |
|---|---|
| 文件 | `Input/2643.mp4` |
| 大小 / SHA-256 | 1,243,162 字节 / `b7b9a3c6c868d5a5b73eda469cf1abb3ad75f2b64e3fce61dd674a5e5f66b164` |
| 视频流 | H.264 High，3840×2160，`yuv420p`，60/1 FPS，4.516667 s |
| 音频流 | AAC LC，44.1 kHz 双声道（UEFI 阶段不处理/不播放） |
| 原画面 | 黑底 ROG 字母出现 → FOR THOSE WHO DARE 变形 → ROG 标志 → REPUBLIC OF GAMERS → 最终 Logo；右上角含 “ROG玩家国度官方UP bilibili” 水印 |

### 2.2 抽帧、去水印、85% 缩放与 QOI 编码

| 项目 | 结果 |
|---|---|
| 转换命令 | `python3 Tools/build_assets.py --input Input/2643.mp4 --output Assets/ROG_ANIMATION.ROGPAK --width 1920 --height 1080 --fps 30 --clean-near-black 8 --watermark-rect 1280,0,1919,169 --content-scale 0.85` |
| 抽帧 | FFmpeg `fps=30,scale=1920:1080:flags=lanczos`，136 帧（`frame_0000.png`..`frame_0135.png`），连续无缺号，尺寸均 1920×1080 |
| 去水印方式 | ① 三通道均 ≤8 的近黑压缩底噪像素置为纯黑（共 276,022,660 像素）；② 右上角闭区间矩形 `1280,0,1919,169` 填充纯黑（共 14,796,800 像素）；清理后遮罩区非黑像素为 0 |
| 85% 居中缩放 | 在去水印/清理之后，将 1920×1080 帧内容按 Lanczos 缩为 **1632×918**，居中贴到 1920×1080 纯黑画布：左右各 144 px、上下各 81 px 纯黑边；ROGPAK 画布尺寸仍为 1920×1080，播放器无需改动 |
| 相邻重复帧 | `frame_0132.png`..`frame_0135.png` 与前一帧相同（末尾纯黑帧；frame 131 起内容清空） |
| PNG 总量 | 5,505,062 字节 |
| QOI 输出 | 136 个文件，共 8,649,889 字节；最小 33,468 / 最大 101,311 字节；纯 RGB、sRGB（channels=3, colorspace=0） |
| 往返校验 | 136 帧全部解码并与清理/缩放后的 PNG 逐像素一致（282,009,600 像素比较，`round_trip_verified=true`） |
| 末尾空帧检测 | `hold_frame_index=130`，`trailing_blank_frames=5`，`active_pixel_threshold=2073`，最后 12 帧活跃像素 `[28592×4, 28592×3, 0×5]` |

### 2.3 ROGPAK 产物

| 字段 | 值 |
|---|---|
| 文件 | `Assets/ROG_ANIMATION.ROGPAK`（与 `Release/EFI/ROG/`、`ROG_USB_TEST.img` 内为同一文件） |
| 大小 | **8,652,600 字节** |
| 版本 / 尺寸 / FPS / 帧数 | ROGPAK 1.0 / **1920×1080** / 30/1 / 136 |
| HoldFrameIndex / 尾部保持槽 | 130 / 5（136−1−130） |
| IndexOffset / DataOffset | 72 / 2,248（8 字节对齐） |
| 索引 / 数据区 | 2,176 字节 / 8,650,352 字节 |
| CRC32 | header `efd82cd0`、index `3a795fc3`、data `52803e79`、整文件 `2517e463` |
| SHA-256 | `f338f3e142518cd9051ed81aaee760de3c6dce812b10dc78fbcb298fd0d9a238` |
| 独立校验 | `valid=true`，`errors=[]`，`frames_decoded=136`，`frames_pixel_compared=136` |

报告位于 `Input/Meta/`：`extract_report.json`、`qoi_encode_report.json`、`rogpak_build_report.json`、`rogpak_verify_report.json`、`build_assets_summary.json`。

---

## 3. 编译结果（v27.0.1）

| 产物 | 构建 | 大小（字节） | 说明 |
|---|---|---:|---|
| `RogBoot.efi` | RELEASE_GCC5 | **73,536** | `Release/EFI/BOOT/BOOTX64.EFI`、`Release/EFI/ROG/RogBoot.efi`；SHA-256 `ff39bcafcd3c80e1c84dc3e0dfc75b48d4278004cb4c49517f80cc7abe2d22fc` |
| `RogBoot.efi` | DEBUG_GCC5 | 73,536 | 自动化测试默认使用；SHA-256 `820c759ee250bfda7c69183b22a4fe3b3861a484ca3dd221442b621103c7564d` |
| `Provision.efi` / `WindowsStub.efi` | DEBUG/RELEASE | — | 仅 QEMU 自动化测试辅助应用，不在产品 Release 包 |

- 格式：`PE32+ executable (EFI application) x86-64`；DEBUG/RELEASE 均通过 EDK II GCC5 编译。
- 链式目标从固定 `\EFI\Microsoft\Boot\bootmgfw.efi` 泛化为 Boot#### 条目实际 EFI 路径，支持 `Target=HackBGRT` 与手动 `BootEntry=Boot####`。
- `WindowsBoot.c` 在 `LocateDevicePath` 对短格式 Boot#### 设备路径返回 `NOT_FOUND` 时，回退扫描 `SimpleFileSystem` 句柄，按 HD 分区节点或包含目标文件的卷匹配，校验 `MZ` 后用 `FileDevicePath(volumeHandle, path)` 构造完整路径再 `LoadImage`。

---

## 4. Python 单元测试（13/13 PASS）

`python3 Test/UnitTests/test_tools.py`：**13 tests / 13 PASS**（约 25.5 s，`Test/TestResults/unit_tests.log`）。

覆盖：QOI 纯黑长 RUN、渐变/索引命中、随机 RGB、非法输入/截断；真实 1080p ROGPAK 校验（1920×1080、136 帧、hold=130、8,652,600 字节、DataOffset=2248）；第 130 帧解码与源 PNG 独立比对；bad magic、Header/Data/Frame CRC、截断、尾随字节、HoldFrameIndex 越界；`pack_rogpak.py` CLI 小包往返。

---

## 5. QEMU + OVMF 自动化测试（18/18 PASS）

运行命令：`python3 Test/QEMU/run_tests.py --suite all --out Test/TestResults`。  
汇总：**18 PASS / 0 FAIL / 0 SKIP**（`Test/TestResults/results.json`，时间 2026-12-20 20:52 +0800）。

| # | 测试 | 验证内容 | 结果 | 耗时 s |
|---:|---|---|---|---:|
| 1 | `demo_keep_1024x768` | Keep 模式 1024×768、1080p 源等比缩放 + 脏矩形 + letterbox | PASS | 11.30 |
| 2 | `demo_720p_scaled` | `DisplayMode=720p` 切 1280×720 缩放（DirtyRect ON） | PASS | 10.64 |
| 3 | `demo_1080p_exact` | `DisplayMode=1080p` 切 1920×1080 直接 Blt（DirtyRect ON） | PASS | 10.41 |
| 4 | `demo_1080p_nodirty` | 1920×1080、`DirtyRect=0` 整帧 Blt 基线 | PASS | 10.49 |
| 5 | `esc_skip` | 播放中 ESC 跳最终 Logo 与延迟 | PASS | 6.46 |
| 6 | `s_skip` | S 键跳过到最终 Logo | PASS | 5.96 |
| 7 | `f1_debug_pause_resume` | F1 调试暂停页、Enter 恢复 | PASS | 12.28 |
| 8 | `missing_rogpak` | 缺少 ROGPAK 的安全错误路径 | PASS | 4.93 |
| 9 | `corrupt_rogpak_data_crc` | 数据区翻转 1 字节被 data CRC32 拒绝 | PASS | 5.31 |
| 10 | `truncated_rogpak_length` | ROGPAK 截断 100 字节被长度检查拒绝 | PASS | 4.90 |
| 11 | `chainload_unique_release` | RELEASE EFI 唯一 Windows Boot Manager 链式交接（WindowsStub 代替 bootmgfw） | PASS | 14.37 |
| 12 | `chainload_hackbgrt_auto` | `Target=HackBGRT` 自动匹配并加载自定义路径 `\EFI\HackBGRT\loader.efi` | PASS | 14.39 |
| 13 | `chainload_hackbgrt_manual` | 手动 `BootEntry=Boot0013` 加载自定义路径 HackBGRT | PASS | 14.38 |
| 14 | `chainload_hackbgrt_shortform` | 短格式 Boot#### 设备路径（`Boot0014`）：`LocateDevicePath` 失败 → 卷回退扫描 → `FileDevicePath` → `LoadImage` 成功 | PASS | 15.04 |
| 15 | `chainload_ambiguous_no_guess` | 多个同名候选拒绝猜测、不调用 LoadImage、显示诊断页 | PASS | 14.93 |
| 16 | `chainload_missing_entry` | 无匹配启动项时安全失败、不调用 LoadImage | PASS | 10.93 |
| 17 | `secureboot_unsigned_rejected` | OVMF Secure Boot 下未签名 EFI 被固件拒绝 | PASS | 4.96 |
| 18 | `secureboot_signed_snakeoil` | OVMF snakeoil 测试签名 EFI 被接受并记录 Secure Boot 状态（不代表 B760M 信任） | PASS | 10.77 |

所有 Demo 用例均核对最终 Logo 帧与期望图 0 像素差异、黑边外非黑像素为 0；链式启动用例核对最终帧、`LoadImage succeeded`、`CHAINLOAD_STARTIMAGE` 与 WindowsStub 执行结果。

---

## 6. 真实机器部署与验证边界

| 项目 | 状态 | 说明 |
|---|---|---|
| 首次一键部署（Windows 11 + B760M） | ✅ 已实机执行 | 自动挂载 ESP、写入 `\EFI\ROG\`、新增置顶 `ROG Boot Animation Loader` 启动项；备份位于本地 `DeploymentBackups/`（不随仓库发布） |
| 原地更新 ESP `\EFI\ROG\` | ✅ 已实机执行 | 仅覆盖 ESP 文件并备份旧 `config.ini`，不改 NVRAM/BootOrder |
| 早期开发构建真机日志 | ❌ 链式交接失败 | 选中 `Boot0001 "HackBGRT"` 后在 `LocateDevicePath` 报 `SimpleFileSystem volume for boot entry not found (NOT_FOUND)`；固件回退到下一项后仍能进入 Windows（表现为“先显示失败页，过一会又能进系统”） |
| v27.0.1 真机链式启动 | ⏳ 待确认 | QEMU 短格式回退用例已 PASS；需更新 ESP 后重启，检查 `ROGBOOT.LOG` 中的 `fallback volume scan matched`、`LoadImage succeeded`、`CHAINLOAD_STARTIMAGE` 与最终进入 Windows |
| Secure Boot 正式签名 | ❌ 未完成 | 当前 EFI 未签名；仅完成 OVMF 未签名拒绝与 snakeoil 签名接受测试 |

### 实机排障记录摘要（早期开发构建问题 → v27.0.1 修复）

1. 现象：动画结束后出现 `ROG Boot Animation Loader - Windows Chainload Failed`（`Status NOT_FOUND`），稍后固件自动从下一启动项进入系统。
2. 日志证据：`WindowsBoot: unique auto-detected entry Boot0001` → `SimpleFileSystem volume for boot entry not found (NOT_FOUND)`；固件 `Boot0001` 为 HackBGRT 短格式设备路径，`LocateDevicePath` 前缀匹配失败。
3. 修复：`WindowsBoot.c` 增加卷回退扫描、`FileDevicePath` 完整路径构造与 `MZ` 校验；`Provision.c` 增加 `SHORTFORM.TAG` 生成 `Boot0014` 短格式条目；`run_tests.py` 增加 `chainload_hackbgrt_shortform`。
4. 验证：全量 18/18 PASS（见上表）。

---

## 7. 已知限制

- 仅验证 QEMU + OVMF 与单台 GIGABYTE B760M 机器；其他主板/BIOS 的 Boot#### 设备路径与 GOP 行为可能不同。
- 当前 EFI 未签名，开启 Secure Boot 时需自行签名或临时关闭并承担 BitLocker 恢复风险。
- 1920×1080 QOI 为软件解码；慢速固件可能触发自适应 24 FPS 并跳帧，最终 Logo 仍保证完整显示。
- 未实现 UEFI 音频与 BGRT 静态 Logo 替换，详见 `docs/OPTIONAL_RESEARCH.md`。
