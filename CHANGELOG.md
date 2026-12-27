# 更新日志（Changelog）

本项目的所有重要变更都记录在此文件中。

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本号遵循 [语义化版本（Semantic Versioning）](https://semver.org/lang/zh-CN/)。

## [Unreleased]

### 变更

- **许可证更新**：根目录 `LICENSE` 由 `BSD-2-Clause-Patent` 更换为 **MIT + No Capture License 1.1（MITNC-1.1，SPDX: `LicenseRef-MITNC-1.1`）**，Copyright (c) 2026 ROG Boot Animation Loader contributors。同步更新 README 许可证徽章与说明、`LICENSES/NOTICE.md`、`LICENSES/MITNC-1.1.txt` 及源码 SPDX 头；移除旧的 `LICENSES/BSD-2-Clause-Patent.txt`。MITNC-1.1 属于 source-available 许可证（非 OSI 开源），允许非 Excluded Party 自由使用、修改、分发与商业使用，同时保留文本与数据挖掘权利并限制符合条件的 AI 模型提供方。
- 第三方组件（EDK II、QOI、HackBGRT 等）的许可证与声明保持不变，仍按各自原许可证执行。

---

## [v27.0.1] - 2026-12-20

**首个公开版本。** 这是一个独立的 x64 UEFI 开机动画加载器：在固件 POST 之后、Windows Boot Manager 之前播放自定义 ROG 动画，并在动画结束后链式拉起指定的固件启动项（默认 **HackBGRT 2.6.0**，也可指向 **Windows Boot Manager**）启动 Windows 11。本版本合并并统一了项目全部已完成的开发成果，作为后续版本迭代的基线。

### 新增

- **UEFI x64 应用**：基于 EDK II `edk2-stable202508` / GCC5 构建的独立 `RogBoot.efi`（73,536 字节），不依赖操作系统或引导管理器。
- **1080p ROG 动画播放**：`1920×1080@30`、136 帧、最终 Logo 定格约 1.2 秒；支持 `1080p` / `720p` / `Keep` GOP 模式，非 16:9 模式自动等比居中 letterbox。
- **动画资源流水线**：完整支持 MP4 → PNG → QOI → ROGPAK，包含近黑底噪清理、右上角 bilibili 水印矩形（`1280,0,1919,169`）填黑、内容按原视频 **85%** 居中缩放（`1632×918` 置于 `1920×1080` 纯黑画布，左右各 144 px、上下各 81 px 黑边）以及 136 帧逐像素校验。
- **ROGPAK v1.0 格式**：带 72 字节头、帧索引、Header/Index/Data/Frame 多级 CRC32 与 8 字节对齐；配套 `verify_rogpak.py` 独立校验与逐帧比对工具。
- **播放性能优化**：DirtyRect 脏矩形局部缩放/Blit、整数缩放映射表、256 KiB 顺序预读、TSC 校准定时与落后时自适应降帧/跳帧；`DirtyRect` 可配置开关。
- **链式启动（Chainload）**：按 `BootOrder` / `Boot####` 选择目标启动项，支持按描述匹配（`Target=HackBGRT` 或 `Target=Windows Boot Manager`）及手动 `BootEntry=BootXXXX`；校验目标真实 EFI 路径存在、可读且具 `MZ` 头后，通过 `LoadImage` + `StartImage` 交接。
- **短格式设备路径兼容**：在 `LocateDevicePath` 对短格式 Boot#### 设备路径返回 `NOT_FOUND` 时，回退扫描 `SimpleFileSystem` 句柄，按 HD 分区节点或包含目标文件的卷匹配，并用 `FileDevicePath` 构造完整路径后加载目标。
- **安全失败策略**：多个同名候选时拒绝猜测并显示诊断页；无匹配项或路径校验失败时安全失败，不修改启动项，由固件按原 BootOrder 继续启动。
- **Windows 一键部署/更新工具**：`一键部署Windows链式启动.cmd` 与 `Tools/rogboot_onestep_deploy.ps1`，支持 UAC 提权、SHA-256 校验、只读预检（`-DryRun`）、状态查询（`-Status`）、首次部署（`DEPLOY`）、原地更新 ESP `\EFI\ROG\`（`UPDATE`，不改 NVRAM/BootOrder）、卸载启动项（`UNINSTALL`）以及部署前备份。
- **U 盘 Demo 模式**：`Release/ROG_USB_TEST.img`（72 MiB FAT32）与 `Release/EFI` 可直接用于零持久修改的 U 盘 F12 测试；支持 `ESC`/`S` 跳过、`F1` 调试暂停、30 秒自动继续与结果页信息展示。
- **自动化测试体系**：Python 单元测试 **13/13 PASS**；QEMU + OVMF 自动化回归测试 **18/18 PASS**，覆盖 10 项 Demo、6 项链式启动（包含 HackBGRT 自动/手动与短格式设备路径回退）及 2 项 Secure Boot 场景。
- **完整项目文档**：README、架构设计、ROGPAK 格式、U 盘测试、正式部署、回滚、故障排查、Secure Boot、BitLocker、硬件兼容性、可选增强研究与测试报告；附带项目许可证与第三方声明。

### 变更

- 首次公开发布统一采用 **v27.0.1** 版本号，作为项目首个正式版本；此前内部开发迭代不再单独维护变更日志条目。
- 正式链式启动的示例配置默认 `Target=HackBGRT`、`Debug.Enabled=0`；U 盘 Demo 默认 `BootMode=Demo`、`Debug.Enabled=1`，两者通过独立配置文件隔离。
- 部署脚本区分“首次部署”和“已有部署更新”：更新模式只覆盖 ESP 上的 `\EFI\ROG\` 文件并备份旧 `config.ini`，不新增或修改 NVRAM 启动项。
- README 与相关文档中的版本号、二进制大小、ROGPAK 大小与测试数量统一更新至 v27.0.1 实际状态。

### 修复

- 修复链式启动目标被固定限制为 `\EFI\Microsoft\Boot\bootmgfw.efi` 的问题，现可加载任意 active `Boot####` 条目的真实 EFI 路径（例如 `\EFI\HackBGRT\loader.efi`）。
- 修复真实 GIGABYTE/AMI 固件 Boot#### 短格式设备路径下 `LocateDevicePath` 返回 `NOT_FOUND` 导致动画结束后显示 `CHAINLOAD FAILED` 的问题；失败时固件原先会回退到下一启动项，现由 v27.0.1 在播放结束后直接交接目标启动项。
- 修复 Python 单元测试仍断言旧 ROGPAK 文件大小的问题，现按当前 85% 缩放资源（8,652,600 字节）校验。
- 清理文档与测试数据中过期的版本号、旧资源哈希与 15 项测试计数，确保与当前 18 项 QEMU 结果一致。

### 安全与已知限制

- 当前发布的 EFI **未签名**；主板开启 Secure Boot 时固件会拒绝执行，需要自行解决受信任签名，或在备份 BitLocker 恢复密钥后临时关闭 Secure Boot。项目绝不修改 PK/KEK/db/dbx。
- 项目不修改 BIOS、Windows 启动文件、BCD、Secure Boot 密钥、BitLocker/TPM；部署脚本仅写入 ESP `\EFI\ROG\` 并新增一个 `ROG Boot Animation Loader` 固件启动项。
- **真实机器验证边界**：U 盘 Demo、首次一键部署与原地更新已在 Windows 11 + GIGABYTE B760M 实机执行；v27.0.1 的短格式设备路径回退已通过 QEMU 回归，真实主板上的最终链式交接结果仍需通过实机 `ROGBOOT.LOG` 确认（查看 `LoadImage succeeded` 与 `CHAINLOAD_STARTIMAGE`）。
- 仅支持 UEFI x64 + FAT 启动介质；不支持 Legacy BIOS/CSM；不播放音频；不替换或修改固件 BGRT 静态 Logo。
- 动画素材与 ASUS/ROG/GIGABYTE/Microsoft 等商标归原权利人所有，不属于代码许可证的授权范围；公开再分发前请确认素材权利。

### 验证

- EDK II DEBUG/RELEASE GCC5 编译通过；RELEASE `RogBoot.efi` 73,536 字节，SHA-256 见 `Release/SHA256SUMS.txt`。
- 动画资源 `ROG_ANIMATION.ROGPAK`：8,652,600 字节，SHA-256 `f338f3e142518cd9051ed81aaee760de3c6dce812b10dc78fbcb298fd0d9a238`，136 帧逐像素校验通过。
- QEMU + OVMF：18 PASS / 0 FAIL / 0 SKIP（`Test/TestResults/results.json`）。
- Python 单元测试：13 PASS / 0 FAIL（`Test/TestResults/unit_tests.log`）。

---

## 版本记录格式说明

- 新增内容归入 `新增`，行为/配置/版本策略变化归入 `变更`，缺陷修复归入 `修复`，移除内容归入 `移除`。
- 每个版本使用 `## [vX.Y.Z] - YYYY-MM-DD` 作为标题，日期采用 Asia/Shanghai（UTC+8）。
- 发布新版本前，将 `Unreleased` 中的条目整理到对应版本标题下，并同步更新 `README.md` 与 `Release/SHA256SUMS.txt`。
