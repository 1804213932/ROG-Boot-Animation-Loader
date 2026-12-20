ROG Boot Animation Loader v27.0.1 - 测试盘使用说明（先读我）
==========================================================

本目录是 U 盘独立测试包（Demo 模式）。它不会刷写 BIOS、不会修改 Windows 启动文件/BCD、
不会修改内部 ESP，也不会修改 UEFI NVRAM 启动顺序。所有文件都从 U 盘读取。

U 盘根目录结构（FAT32）：
  \EFI\BOOT\BOOTX64.EFI                 测试启动入口（RogBoot.efi，RELEASE 编译）
  \EFI\ROG\RogBoot.efi                  同一程序的独立副本（正式部署 Stage 时使用）
  \EFI\ROG\ROG_ANIMATION.ROGPAK         原视频 2643.mp4 转换的 1080p 动画资源（136 帧，1920x1080@30，已清除近黑底噪与右上角 bilibili 水印；画面内容按原视频 85% 居中缩放，四周纯黑）
  \EFI\ROG\config.ini                   默认 Demo 配置
  \EFI\ROG\config.chainload.sample.ini  正式链式启动配置样例（默认 Target=HackBGRT，不启用）
  ROG_USB_TEST.img                      可直接用 Win32DiskImager/Rufus/balenaEtcher 写入 U 盘的 72MB FAT32 镜像
  SHA256SUMS.txt                        文件校验值

最快的测试方法（不制作 U 盘，直接写镜像）：
  1. 用管理员身份运行 Win32DiskImager 或 Rufus，把 ROG_USB_TEST.img 写入一个空白 U 盘（会清空该 U 盘）。
  2. 目标主机关机，插入 U 盘，开机连续按 F12 进入 GIGABYTE BOOT MENU。
  3. 选择该 U 盘的 UEFI 启动项（名称通常含 UEFI 与 U 盘品牌/LABEL ROGTEST），回车。
  4. 屏幕应播放完整 ROG 动画（约 4.5 秒，默认请求 1920x1080 GOP 直出），定格完整 Logo 约 1.2 秒，然后显示 DEMO 结果页（含各阶段耗时 Profile 统计）。
  5. 结果页按任意键返回固件启动菜单；或 Ctrl+Alt+Del / 电源键重启回 Windows。
  6. 若播放仍感觉卡顿，请把 U 盘 \EFI\ROG\ROGBOOT.LOG 中的 `GOP: ...`、`Animation: summary`、`Animation: profile` 行发给开发者分析；可在 config.ini 试 DirtyRect=0 对比。
  播放中：ESC 或 S 立即跳到最终 Logo；F1 打开/关闭调试暂停页（再按 Enter 继续）。

也可以手工制作 U 盘（Windows 资源管理器）：
  把本 Release 目录中的 EFI 文件夹整体复制到 FAT32 U 盘根目录，确保路径为 \EFI\BOOT\BOOTX64.EFI。

关于 Secure Boot（安全启动）：
  - 本测试包的 BOOTX64.EFI 没有微软/UEFI CA 或 GIGABYTE 固件信任的签名。
  - 如果目标主板开启了 Secure Boot，固件会在执行前拒绝该程序（黑屏/返回菜单/提示 Security Violation），
    这是固件正常的安全行为，不是程序崩溃。
  - 不要为了测试而删除 PK/KEK/db/dbx。测试阶段可在 BIOS 中临时关闭 Secure Boot（仅在你有权限并确认
    BitLocker 恢复密钥已备份后由人工操作）；正式部署见 docs/SECURE_BOOT.md。
  - 程序本身只读检测 Secure Boot/SetupMode/PK/KEK/db/dbx 状态并写入日志，绝不修改任何安全启动变量。

关于 BitLocker：
  仅从 U 盘启动不会修改 BitLocker/TPM。正式部署（NVRAM 启动项、ESP 文件）前必须先备份 Windows 11
  BitLocker 恢复密钥；本项目不会自动解密或修改 BitLocker。

日志：
  程序会把真实检测结果写到 U 盘 \EFI\ROG\ROGBOOT.LOG（同一启动介质）。若 U 盘只读则仅串口输出。

正式部署 / 更新：
  v27.0.1 链式启动不再强制目标路径必须是 \EFI\Microsoft\Boot\bootmgfw.efi；
  会校验并加载所选 Boot#### 条目的真实路径（例如 HackBGRT 的 \EFI\HackBGRT\loader.efi）。
  在项目根目录双击 `一键部署Windows链式启动.cmd`：
    - 首次运行：输入 DEPLOY，写入 ESP \EFI\ROG 并新增置顶启动项；
    - 已有部署时再次双击：自动进入更新模式，输入 UPDATE，仅覆盖 ESP 上的 \EFI\ROG 文件，
      保留现有启动项，不修改 NVRAM。

更多文档见项目 docs/ 目录：ARCHITECTURE.md、USB_TEST_GUIDE.md、SECURE_BOOT.md、BITLOCKER.md、
INSTALL_GUIDE.md、RECOVERY_GUIDE.md、TROUBLESHOOTING.md、HARDWARE_COMPATIBILITY.md、TEST_REPORT.md。
