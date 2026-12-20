# ROG-Boot-Animation-Loader
一个独立的 x64 UEFI 开机动画加载器：在固件 POST 之后、Windows Boot Manager 之前播放自定义 ROG 动画，并在动画结束后链式拉起指定的固件启动项（默认支持 HackBGRT 2.6.0，也可直接指向 Windows Boot Manager）启动 Windows 11。 项目包含完整的素材转换流水线（MP4 → PNG → QOI → ROGPAK）、EDK II UEFI 应用、Windows 一键部署/更新脚本、回滚工具，以及 QEMU + OVMF 自动化测试框架。不修改 BIOS、不覆盖 Windows 启动文件、不修改 BCD，也不修改 Secure Boot 密钥或 BitLocker。
