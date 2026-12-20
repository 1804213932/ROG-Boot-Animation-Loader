# 故障排查（TROUBLESHOOTING）

## 1. 启动 / U 盘阶段

| 现象 | 可能原因 | 排查与处理 |
|---|---|---|
| F12 菜单里没有 U 盘 | U 盘未插好/未识别；不是 FAT32；用了 Legacy 方式制作；U 盘在另一台机未安全弹出 | 换 USB 口（优先主板后置 USB 2.0/3.0）；确认 FAT32；直接写 `ROG_USB_TEST.img` 方式验证；BIOS 中确认 CSM 关闭/纯 UEFI |
| 选择 U 盘后立即回到菜单/黑屏后回到固件，无任何 ROG 画面 | ① 选到了 Legacy/非 UEFI 项；② Secure Boot 开启且镜像未签名（固件拒绝）；③ `\EFI\BOOT\BOOTX64.EFI` 路径不对/文件损坏 | 先确认选的是 **UEFI:** 项；检查 U 盘根目录结构；检查本机 Secure Boot（注册表/BIOS）。若 Secure Boot=Enabled 且用当前未签名包，固件拒绝是预期行为——按 `docs/SECURE_BOOT.md` 处理（测试场景先备份 BitLocker 密钥后人工临时关闭 Secure Boot，或使用受信任签名） |
| 屏幕提示 `Security Violation` / `Access Denied` / “安全启动违规” | Secure Boot 已启用，镜像未签名或签名不受信任 | 同上；程序自身不会被执行，因此 `ROGBOOT.LOG` 不会生成。不要删除 PK/KEK/db/dbx；不要假设自签名可用 |
| 只看到 Windows 直接启动，没有 ROG 动画 | 未从 U 盘启动（F12 未选中 U 盘/开机没按到 F12）；或正式部署未成功 | 重新开关机，开机立刻连续按 F12；正式部署检查 `bcdedit /enum firmware` 是否有 ROG 项且位于第一 |
| 画面在 Windows 里打开 U 盘看到的 `ROGBOOT.LOG` 不存在 | `WriteLog=0`；U 盘只读/写保护；启动镜像与看日志的不是同一个盘；程序未运行（被拒/未选中） | 确认 `config.ini` 中 `WriteLog=1`；换可写 U 盘；对照串口日志；确认确实从该 U 盘 UEFI 项启动 |

## 2. 画面 / 动画阶段

| 现象 | 可能原因 | 处理 |
|---|---|---|
| 显示 `ROG BOOT ANIMATION LOADER - GRAPHICS ERROR`（GOP 错误页）或黑屏无动画 | 固件未提供 GOP（`LocateProtocol` 失败/无 Mode/FrameBuffer 不可用） | 尝试使用独显输出/核显输出；更新显示器连接；程序会安全退出不无限等待；记录日志 `GOP:` 行 |
| 显示 `ROG BOOT ANIMATION LOADER - ANIMATION RESOURCE ERROR`（资源错误页） | `\EFI\ROG\ROG_ANIMATION.ROGPAK` 缺失、文件名/大小写/路径不对、拷贝不完整、被截断或损坏（Header/Index/Data CRC32 不匹配） | 重新从 `Release` 或 `ROG_USB_TEST.img` 拷贝；用 `python3 Tools/verify_rogpak.py --input Assets/ROG_ANIMATION.ROGPAK` 校验原始文件 SHA-256 `f338f3e1...`；看日志具体是 `file not found`、`length mismatch`、`header CRC32 mismatch`、`index CRC32 mismatch` 还是 `data region CRC32 mismatch` |
| 画面比例不正确/被拉伸或有奇怪边框 | 使用了旧版本/被修改过的程序；当前 GOP 模式超出预期 | 正常行为是整数等比 letterbox：1080p 源在 1024×768 → `1024×576 @ (0,96)`；1280×720 等比缩放；1920×1080 → 满屏直出。检查日志 `GOP: scaler ...`；截图与 `Test/TestResults` 对照 |
| 动画卡顿/低于 30 FPS | 实机固件 Blt/内存带宽慢，或 4K 模式缩放耗时 | 看 `ROGBOOT.LOG`：`adaptive24=YES` 表示已自动降级 24 FPS；`lateSkips>0` 表示跳过迟到帧；可尝试 `DisplayMode=1080p`（若固件提供 1080p 模式）；不要期望模拟环境数字等于实机 |
| 动画结束后停在黑屏而不是最终 Logo | 极旧版本/构建问题；当前素材末尾有 5 帧黑底（131..135） | 当前版本在 `HoldFrameIndex=130` 后把最终 Logo 保持覆盖尾槽并额外定格 1200 ms。确认 ROGPAK 头 `holdFrame=130`、日志 `final logo frame 130 displayed`；若 `adaptive24` 或跳帧，最终帧仍会渲染 |
| 最终 Logo 有轻微错位/条纹 | 缩放使用最近邻（设计如此，尤其 4K） | 正常现象，非花屏/未初始化；如需更平滑可研究双线性/GPU 缩放扩展，但不建议为 MVP 增加复杂度 |
| 播放时右上角水印去不掉 | 使用了旧版 v1.0.0 资源或旧 ROGPAK | 资源转换流程在派生帧用遮罩矩形 `1280,0,1919,169` 清为纯黑；当前版本进一步按 85% 居中缩放。请用最新 `Release` 并核对 ROGPAK 大小 8,652,600 字节、SHA-256 `f338f3e1...` |
| 播放仍卡/有长尾 | 固件未提供 1920×1080 GOP 模式导致软件缩放，或 U 盘读写慢 | 看 `ROGBOOT.LOG` 的 `Graphics Mode`/`GOP: scaler ...`/`Animation: profile`；若在缩放可试在 BIOS 开启 1080p GOP 或保留 `DisplayMode=1080p`；可试 `DirtyRect=1/0` 对比并把日志发回分析 |
| ESC/S 没反应 | 键盘在 UEFI 阶段不可用/接在需要驱动的 USB 控制器；`AllowSkip=0`；按得太晚（动画已结束） | 换主板后置 USB 2.0 口键盘；确认 `AllowSkip=1`；播放期间或最终 Logo 定格阶段均可按；日志应有 `SKIP_KEY`、`ANIMATION_SKIPPED` |
| F1 无反应或暂停页信息为空 | 键盘问题；`Debug.Enabled=0` 时仍可 F1？——当前 F1 调试页由按键回调触发，但若配置禁用调试可先设 `Enabled=1` 再试 | 使用 `Enabled=1`；确认日志 `DEBUG_PAUSE`/`DEBUG_SCREEN`；按 `Enter` 恢复 |
| 按 R 没重启 | R 仅在 Demo 结果页有效 | 回到结果页再按；或在固件菜单重启 |
| Demo 结果页自动消失 | 30 秒无操作自动继续返回固件 | 设计如此 |

## 3. Windows 链式启动阶段

| 诊断/现象 | 含义 | 处理 |
|---|---|---|
| `No active Windows Boot Manager entry found (nameMatches=0, pathOnlyMatches=N); not guessing` | BootOrder 中没有描述匹配 `Target` 且活动的启动项 | 用管理员 `bcdedit /enum firmware` 确认真实 Windows 启动项描述（中文系统可能仍是英文 `Windows Boot Manager`，但也可能被改过）；把 `[Windows] Target=` 改成实际描述；或用 `BootEntry=Boot####` 指定原 Windows 项（绝不填 ROG 项）。不要猜测 |
| `Multiple active Windows Boot Manager entries found (N); set [Windows] BootEntry=Boot#### explicitly` | 有多个名称匹配的候选（如原 Windows + 恢复/多系统） | 用 `bcdedit /enum firmware` 找出**原 Windows** 对应的 `Boot####`（不是描述为 `ROG Boot Animation Loader` 的项，也不是路径为 `\EFI\ROG\RogBoot.efi` 的项），写入 `config.ini` `[Windows] BootEntry=BootXXXX`；保存后重试 |
| `Manual BootXXXX not found in BootOrder, inactive, or not pointing to bootmgfw.efi` | `BootEntry` 写错/该项不在活动 BootOrder/路径不是 `\EFI\Microsoft\Boot\bootmgfw.efi` | 核对 `BootEntry` 四位十六进制值与 BootOrder；用 `bcdedit /enum firmware /v` 对照路径 |
| `Selected BootXXXX failed validation: EFI file missing, unreadable, wrong path, or not PE` | 启动项设备路径指向的 ESP 不存在/不可访问；`bootmgfw.efi` 文件缺失（Windows 安装损坏或 ESP 未挂载）；或目标不是有效 x64 PE | 用 Windows 安装 U 盘修复启动（`bcdboot` 等标准方法）；本项目不会修改/删除 Microsoft 文件 |
| `LoadImage(bootmgfw.efi) failed: ...` | 固件 LoadImage 失败（内存不足、安全策略、无效镜像等） | 记录状态码；检查 Secure Boot/db 是否信任原 bootmgfw（Windows 自带一般受信任）；检查 ESP 完整性；按任意键回退；若需可 Uninstall |
| `StartImage(bootmgfw.efi) failed: ...` | bootmgfw 启动失败 | 记录状态码；Run `bcdedit`/启动修复；可能是 BCD/系统盘问题，不是 RogBoot 修改所致；回滚 ROG 项后用 F12 原 Windows 启动确认 |
| 诊断页显示 `Entry chosen: NO / LoadImage / Start: not called` | 程序主动拒绝猜测或前置校验失败，未调用 LoadImage | 按上方对应原因修正配置；这是安全设计，不是崩溃 |
| 链式成功后 Windows 提示 BitLocker 恢复 | 启动链/测量变化触发 | 按 `docs/BITLOCKER.md` §5 输入恢复密钥；进入系统后备份新密钥；可先 Uninstall ROG 项 |
| 链式成功后直接进入 Windows 桌面，没有看到 ROG 动画 | 启动项未生效/不是从 ROG 项启动；`Debug` 无关；可能固件没按 BootOrder 第一项启动 | 检查 `bcdedit /enum firmware` 顺序；检查 `\EFI\ROG\ROGBOOT.LOG` 是否有本次启动记录；用 F12 显式选择 `ROG Boot Animation Loader` 验证 |

## 4. 资源转换 / 校验工具

| 现象 | 原因/处理 |
|---|---|
| `verify_rogpak: DataCrc32 mismatch` | 文件被修改/截断/传输损坏；重新运行 `Tools/build_assets.sh` 并用 `sha256sum` 核对 `f338f3e1...` |
| `FileSize mismatch` | 拷贝截断或追加了字节；重新拷贝完整文件 |
| `HoldFrameIndex >= FrameCount` / `encode_qoi` 自动 hold 不符合预期 | 新视频末尾没有黑帧或阈值不同；用 `--hold-frame N` 手动指定最后完整 Logo 帧；检查 `Input/Meta/contact_sheet.png` |
| 抽帧数量不是预期 | 改 `--fps/--width/--height` 后重新看 `Input/Meta/extract_report.json` 的 `extraction.actual_frames`；`fps` 滤镜可能因源时长产生 ±1 帧，属 FFmpeg 行为，需按报告核对 |
| `python` 报 `ModuleNotFoundError: PIL` | 安装 Pillow：`pip install Pillow` 或 `apt install python3-pil` |
| `ffmpeg: command not found` | 安装 FFmpeg 并确保 `ffmpeg`/`ffprobe` 在 PATH |
| 新 MP4 转换后播放尺寸不符/拒绝播放 | ROGPAK 头尺寸与 `config.ini` 的 `Width/Height` 必须一致（当前 1920×1080）；同时 `FPS` 与 `fps_num/fps_den` 需匹配；重建后可改 `build_assets.sh --width/--height/--fps` 与配置 |

## 5. 构建问题（EDK II）

| 现象 | 处理 |
|---|---|
| `EdkCompatibilityPkg`/`GenFw` 找不到 | `make -C $EDK2_ROOT/BaseTools/Source/C`；确认 `edksetup.sh` 已 source，`WORKSPACE`/`PACKAGES_PATH` 正确 |
| `MipiSysTLib/mipisyst` 缺失 | `git -C $EDK2_ROOT submodule update --init --recursive MdePkg/Library/MipiSysTLib/mipisyst` |
| `StackCheckLib`/`RegisterFilterLib` 找不到 | 确认 `RogBoot.dsc` 的 `[LibraryClasses]` 包含 `StackCheckLib|MdePkg/Library/StackCheckLibNull/StackCheckLibNull.inf` 与 `RegisterFilterLib|MdePkg/Library/RegisterFilterLibNull/RegisterFilterLibNull.inf` |
| 启动后首次日志即页故障（CR2 异常） | 历史问题：变参函数缺少 `EFIAPI`（x64 ms_abi）或 ASCII 格式字符串误用 `%s` 处理 `CHAR8*`；当前代码已统一为 `EFIAPI` + `%a`，重新编译即可 |
| 运行 `build.sh` 提示缺少 EDK2 | 设 `EDK2_ROOT` 或 `--edk2`；Windows 用 `Scripts/build.ps1 -Edk2Root C:\edk2`（未实测，见 README） |
| `sbsign`/`sbverify` 未安装 | `apt install sbsigntool`（仅 OVMF 测试用） |

## 6. QEMU 自动化测试常见问题（开发维护）

| 现象 | 处理 |
|---|---|
| 链式/Provision 测试卡住或未重启 | 启动 QEMU 时不能加 `-no-reboot`（测试框架对需要重启的用例已不加）；`Provision.efi` 通过 `ResetSystem(EfiResetWarm)` 重启进入 RogBoot |
| `usb-storage` 报写锁/镜像被占用 | `-drive ...,file.locking=off`（测试框架已设置） |
| Secure Boot 签名测试 SKIP | 需要 `/usr/share/ovmf/PkKek-1-snakeoil.key/.pem`（小写 `ovmf` 目录）与 `sbsign`/`openssl`/`sbverify`；Ubuntu 包 `ovmf`、`sbsigntool` |
| `screendump` 失败 | 必须连 QEMU monitor socket（测试框架自动连接）；`-display none` 不影响 `screendump` |
| 测试结果里 `adaptive24` 或 `lateSkips` 非零 | 模拟环境负载过高；在空闲机器重跑；不应修改真实日志来“通过” |
| 实机结果想与 QEMU 对比 | QEMU+OVMF 结果只作逻辑/回归依据，不能替代 B760M 实机；请在 `docs/TEST_REPORT.md` 的实机待填区记录真实日志 |