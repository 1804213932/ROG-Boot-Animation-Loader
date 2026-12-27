# NOTICE / 第三方与品牌声明

## 本项目代码

- `RogBoot/`（除 EDK II 公共头文件外）、`Tools/`、`Scripts/`、`Test/`、`docs/` 与本仓库根目录的原创代码、构建/部署脚本及文档：
  许可证为 **MIT + No Capture License 1.1（MITNC-1.1，SPDX: `LicenseRef-MITNC-1.1`）**，Copyright (c) 2026 ROG Boot Animation Loader contributors；全文见根目录 `LICENSE` 与 `LICENSES/MITNC-1.1.txt`。该许可证属于 source-available（非 OSI 开源），允许非 Excluded Party 使用、修改、分发、再许可及销售，同时保留文本与数据挖掘权利并限制符合条件的 AI 模型提供方；完整定义与条件以 `LICENSE` 全文为准。
- 代码许可证仅覆盖上述原创代码与文档，**不授予**第三方商标、动画角色形象、视频素材（`Input/2643.mp4` 及其派生的 PNG/QOI/ROGPAK 帧）或任何第三方项目的使用权；公开再分发前请自行确认素材权利。
- 项目使用 EDK II（`edk2-stable202508`，BSD-2-Clause-Patent）的头文件、库与构建系统；EDK II 本身不随本仓库再分发，需按 README 单独检出并按 EDK II 许可证使用。
- QOI 图像格式由 Dominic Szablewski 创建（"Quite OK Image"，规范/参考实现为 MIT 许可证）。本项目的 `Tools/qoi_codec.py` 与 `RogBoot/Animation/RogQoi.c` 是按公开 QOI 规范独立编写的实现，不包含参考实现的源代码副本。

## 测试辅助工具

- `RogBoot/Testing/Provision.*` 与 `Testing/WindowsStub.*` 仅用于 QEMU/OVMF 自动化测试（写测试 NVRAM 启动项、模拟 Windows Boot Manager 交接），**不是**产品启动路径，也不会在真实部署中安装或替换 `bootmgfw.efi`。
- HackBGRT（Metabolix 等）为独立第三方项目，不包含在本仓库中；本项目仅提供 `Target=HackBGRT` 配置匹配用户自行安装的固件启动项，其许可证与安全风险由使用者自行评估。

## 品牌与素材

- “ASUS”、“ROG”、“Republic of Gamers” 是 ASUSTeK Computer Inc. 的商标/标识；“GIGABYTE” 是 GIGA-BYTE Technology Co., Ltd. 的商标；“Microsoft”、“Windows” 是 Microsoft Corporation 的商标。本项目为个人非官方项目，与上述公司无隶属、合作或背书关系。
- 动画素材由用户上传（`2643.mp4`，原视频右上角含来源水印 “ROG玩家国度官方UP bilibili”）。资源转换流程在派生帧中清除近黑压缩底噪，并用矩形遮罩 `1280,0,1919,169` 将该水印区域填为纯黑；自 85% 缩放资源版本起，清理后的画面内容进一步按 85% 居中缩放到 1920×1080 纯黑画布（1632×918，左右 144 px、上下 81 px 黑边）。用户提供的原始 MP4 文件本身保持未修改。素材版权归原权利人所有，请仅用于个人设备上的合法测试。
- 本项目不包含、不修改、不再分发任何 GIGABYTE BIOS/固件、ASUS 固件或 Microsoft Windows 启动文件；`WindowsStub.efi` 是测试用占位程序，不冒充真实 `bootmgfw.efi`。
