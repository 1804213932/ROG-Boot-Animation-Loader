# ROGPAK v1.0 容器格式规范

`ROG_ANIMATION.ROGPAK` 是本项目自定义的只读动画容器。所有多字节整数均为**小端（little-endian）**；结构体按 1 字节紧凑排列（C 侧 `#pragma pack(1)` + `STATIC_ASSERT` 固定大小）。实现必须保持 `Tools/pack_rogpak.py`、`Tools/verify_rogpak.py` 与 `RogBoot/Animation/RogPak.{h,c}` 同步；修改格式需升级 `Major/Minor` 并同步更新三处。

## 1. 文件布局

```
+---------------------------+ offset 0
| File Header (72 bytes)    |
+---------------------------+ offset 72 (IndexOffset)
| Frame Index Table         | FrameCount * 16 bytes
+---------------------------+ DataOffset (8-byte aligned)
| Frame 0 payload           |
| padding to 8-byte boundary|
| Frame 1 payload           |
| ...                       |
+---------------------------+ FileSize (EOF, exactly)
```

- 没有尾随字节：最后一帧 payload 的 8 字节对齐补零之后必须恰好是文件末尾。
- 索引与数据区之间的对齐间隙（如有）必须为 0 字节。

## 2. File Header（72 字节）

| 偏移 | 类型 | 字段 | v1.0 取值 / 含义 |
|---:|---|---|---|
| 0 | `char[4]` | `Magic` | ASCII `"ROGP"`（`52 4F 47 50`） |
| 4 | `u16` | `Major` | `1` |
| 6 | `u16` | `Minor` | `0` |
| 8 | `u32` | `HeaderSize` | 固定 `72` |
| 12 | `u32` | `HoldFrameIndex` | 最后一个完整 Logo 的帧索引；必须 `< FrameCount`。当前素材为 `130` |
| 16 | `u32` | `Width` | 动画宽，必须 `1..4096`；当前 `1920` |
| 20 | `u32` | `Height` | 动画高，必须 `1..4096`；当前 `1080` |
| 24 | `u32` | `FpsNumerator` | FPS 分子，`>0`；当前 `30` |
| 28 | `u32` | `FpsDenominator` | FPS 分母，`>0`；当前 `1` |
| 32 | `u32` | `FrameCount` | 帧数，`1..100000`；当前 `136` |
| 36 | `u32` | `IndexOffset` | 必须等于 `72` |
| 40 | `u32` | `IndexEntrySize` | 必须等于 `16` |
| 44 | `u32` | `DataOffset` | 数据区起始绝对偏移；必须 `>= IndexOffset + 16*FrameCount`、`<= FileSize`、8 字节对齐 |
| 48 | `u32` | `IndexCrc32` | 索引表全部字节（`FrameCount*16` 字节）的 CRC-32 |
| 52 | `u32` | `DataCrc32` | 数据区 `[DataOffset, FileSize)` 全部字节（含帧间对齐补零）的 CRC-32 |
| 56 | `u64` | `FileSize` | 精确文件总长度；必须等于实际文件大小，且 `<= 512 MiB` 安全上限 |
| 64 | `u32` | `Codec` | 必须为 `1`（QOI） |
| 68 | `u32` | `HeaderCrc32` | 头部前 68 字节（偏移 0..67）的 CRC-32 |

CRC-32 为 IEEE 802.3 多项式 `0xEDB88320`（反射），初值 `0xFFFFFFFF`，结果取反，与 Python `zlib.crc32(data) & 0xFFFFFFFF`、EDK II 无关（项目自带 `RogCrc32.c`）一致。

## 3. Frame Index Table（每项 16 字节）

| 偏移 | 类型 | 字段 | 含义 |
|---:|---|---|---|
| 0 | `u32` | `FrameOffset` | 本帧压缩数据绝对偏移；必须 8 字节对齐，首帧等于 `DataOffset`，后续等于上一帧 `Offset + Size` 向上对齐到 8 字节 |
| 4 | `u32` | `FrameSize` | 压缩 QOI 字节数（不含对齐补零）；必须 `>0` 且 `<= min(14 + Width*Height*5 + 8, 32 MiB)` |
| 8 | `u32` | `FrameCrc32` | 本帧压缩 payload 的 CRC-32 |
| 12 | `u32` | `Flags` | 低 8 位为 codec id，必须为 `1`（QOI）；高 24 位必须为 0（当前校验要求整个值等于 1） |

## 4. Frame Data

- 每帧为完整 QOI 流：`"qoif"` 头（宽/高/通道=3/色彩空间=0）+ 数据块 + 8 字节结束标记 `00 00 00 00 00 00 00 01`。
- QOI 头中的宽高必须等于 ROGPAK 头的 `Width/Height`；`channels` 必须为 3，`colorspace` 必须为 0。
- 每帧 payload 后补 `(-Size) mod 8` 个 `0x00` 字节；补零不计入 `FrameSize`，但计入 `DataCrc32`。
- 当前素材（85% 居中缩放、去水印版本）：136 帧，总 8,652,600 字节；`IndexOffset=72`、`DataOffset=2248`（72 + 136×16 = 2248，恰好 8 字节对齐）、数据区 8,650,352 字节；单帧压缩大小范围 33,468..101,311 字节。画布为 1920×1080，有效内容经 85% Lanczos 缩放后为 1632×918 居中（左右 144 px、上下 81 px 纯黑边）；水印矩形 `1280,0,1919,169` 与近黑底噪在编码前已填为纯黑。
- 当前关键校验值：`HeaderCrc32=efd82cd0`、`IndexCrc32=3a795fc3`、`DataCrc32=52803e79`、整文件 CRC32 `2517e463`；整文件 SHA-256 `f338f3e142518cd9051ed81aaee760de3c6dce812b10dc78fbcb298fd0d9a238`。

## 5. 解析与校验要求（C 运行时）

`RogPakOpen()` 在播放前执行，任何失败返回错误码并记录明确日志，绝不进入播放：

1. 文件可打开、大小查询成功；`72 <= 实际大小 <= 512 MiB`。
2. 读取 72 字节头；`Magic=="ROGP"`、`Minor/Major==0/1`、`HeaderSize==72`。
3. `HeaderCrc32` 校验；`Codec==1`；`Width/Height` 非 0 且 `<=4096`；FPS 分子/分母非 0；`FrameCount` 在 `1..100000`。
4. `HoldFrameIndex < FrameCount`；`IndexEntrySize==16`；`IndexOffset==72`。
5. `FileSize` 字段必须等于实际文件大小（检测截断/追加）；`DataOffset` 对齐、位于索引之后且不超过文件大小；索引区计算不得整数溢出（64 位计算）。
6. 分配索引并读取索引表（受 `FrameCount` 与文件大小约束），校验 `IndexCrc32`。
7. 逐项校验：`Flags==1`、`Size` 在 `(0, min(QOI 最坏大小, 32 MiB)]`、`Offset` 8 字节对齐且严格等于期望的连续偏移（无重叠、无空洞）、`Offset+Size <= FileSize`（64 位防溢出）、对齐补零不越界。
8. 最后一帧对齐后的期望偏移必须等于实际文件大小（无尾随字节）。
9. 以 64 KiB 分块流式读取 `[DataOffset, FileSize)` 计算 `DataCrc32`，与头部比较（不一次性把整个文件读入内存）。
10. 记录 `MaxFrameSize`，仅分配该大小的压缩缓冲 + 单帧解码缓冲。

播放时 `RogPakReadFrame()` 对每帧再次检查索引、边界与缓冲大小，读取 payload 后重新计算 `FrameCrc32`，不一致返回 `EFI_CRC_ERROR`。

## 6. 资源工具与参数

| 工具 | 作用 | 主要参数 |
|---|---|---|
| `Tools/extract_video.py` | FFprobe 读取完整元数据；FFmpeg 按 `fps,scale=宽:高:flags=lanczos` 抽帧并禁用音频；检查序号连续、尺寸、重复帧 | `--input --frames-dir --meta-dir --fps --width --height --start-number --ffmpeg --ffprobe` |
| `Tools/encode_qoi.py` | PNG → QOI；往返解码校验每个像素；自动检测末尾空帧并给出 `hold_frame_index`，或 `--hold-frame` 指定 | `--frames-dir --out-dir --meta-dir --width --height --hold-frame --no-auto-hold --no-verify` |
| `Tools/pack_rogpak.py` | 生成 ROGPAK；校验 QOI 头、序号、对齐；写 Header/Index/Data | `--qoi-dir --output --meta-dir --width --height --fps-num --fps-den --hold-frame` |
| `Tools/verify_rogpak.py` | 独立校验器；可对全部帧解码并与 PNG 逐像素比对 | `--input --png-dir --compare-frames --report` |
| `Tools/build_assets.py` | 串联上述四步并写 `build_assets_summary.json` | `--input --work-dir --output --fps --width --height --fps-num --fps-den --hold-frame --no-pixel-compare --from-qoi --skip-verify` |

### 6.1 当前素材的末尾空帧说明

原视频在完整 Logo 之后硬切黑：30 FPS 抽帧的 index 130 为最后的完整 Logo，131..135 仅剩黑底（活跃像素数为 0，`active_pixel_threshold=2073`；右上角水印已在派生 PNG 中用遮罩矩形清为纯黑）。因此：

- `encode_qoi.py` 自动检测 `hold_frame_index=130`、`trailing_blank_frames=5`，写入 `qoi_encode_report.json`；`pack_rogpak.py` 读取该值写入头。
- 全部 136 帧仍完整打包，不删减过渡帧；派生帧经过去近黑底噪与右上角水印遮罩处理（`--clean-near-black 8 --watermark-rect 1280,0,1919,169`），源 MP4 未改动。
- 播放器在 0..130 逐帧显示后，用 frame 130 覆盖 131..135 的时间槽并额外保持 1200 ms，保证最终完整 Logo 定格；详见 `docs/ARCHITECTURE.md` §4.3。
- 更换新视频时，若末尾没有黑帧，`hold_frame_index` 自动等于最后一帧；若自动检测不符合预期，可用 `--hold-frame N` 显式覆盖（`build_assets.sh` 透传）。

## 7. 版本管理

- `Major` 变化表示不兼容布局变更；`Minor` 表示向后兼容扩展。当前解析器仅接受 `1.0`。
- 头部预留了 `Codec`、`Flags` 字段：未来可扩展新 codec id 或标志位，但 v1.0 解析器只接受 QOI（`1`）且 `Flags==1`。
- 修改格式后必须同步：`Tools/pack_rogpak.py`、`Tools/verify_rogpak.py`、`RogBoot/Animation/RogPak.h`、`RogBoot/Animation/RogPak.c` 以及 `Test/UnitTests/test_tools.py`，并重新运行 `Tools/build_assets.sh` 与全部 QEMU 测试。