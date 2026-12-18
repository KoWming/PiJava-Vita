# Pi Java Vita 移植演进与更新日志

> 上游仓库：[https://github.com/incuryou/PiJava](https://github.com/incuryou/PiJava)  
> 本 PS Vita 移植版本与说明文档由 AI 辅助开发完成；代码仓库与构建产物均不包含任何商业 J2ME 游戏资源本体。

---

## v0.89 (`APP_VER 00.89`) — 2026-12-18
- **VPK 内置开源 GM 采样音色库（`TimGM6mb.sf2`）实现开箱即用真实 MIDI 音质（Issue #1 完整修复）**：
  - 随包打包开源 General MIDI 采样音色库 [romfs/soundfont/gm.sf2](romfs/soundfont/gm.sf2)（`TimGM6mb.sf2`，5.7 MB，136 组预设 / 288 万采样，PS Vita 稳态内存约 5.6 MiB），随附 [TimGM6mb copyright](third_party/timgm6mb/copyright.txt) 与 [GPL-2.0](licenses/GPL-2.0.txt) 声明及 `vita_verify.py` SHA-256 完整性校验；无需手动配置即可在《韩版疯狂坦克》等全部 MIDI 游戏中还原真实三角钢琴、竖琴、管乐与行进军鼓音色。
  - 保留用户自定义优先级：`ux0:data/PiJava/soundfont.sf2` → `gm.sf2` → `soundfonts/gm.sf2` → 内置 `app0:soundfont/gm.sf2`；创建 `ux0:data/PiJava/soundfont.reference.enable` 可临时切回内置 128 乐器 FM 合成器对照。
- **SoundFont 2.01 合成引擎精确化与零分配立体声混响**（[sf2_synth.h](src/sf2_synth.h)、[audio_engine.h](src/audio_engine.h)）：
  - 将音量包络 `Decay`/`Release` 修正为标准 **SF2 -100 dB 指数分贝衰减**并支持键位缩放（`gen 39/40`），彻底解决竖琴/钢琴音符拖尾发糊问题；
  - 新增 **调制包络 AHDSR → 动态低通滤波（`gen 11 modEnvToFilterFc` + `gen 25..30`）**、力度亮度调制与颤音 LFO（`gen 6/23/24`），解决钢琴与军鼓高频发闷问题；
  - 分离 Preset 相对偏移与 Instrument 绝对默认值，并新增零堆分配 **Schroeder 立体声混响总线**（响应 MIDI `CC 91` 与 SF2 `gen 16`），还原真实钢琴厅堂混响空间感。

## v0.88 (`APP_VER 00.88`) — 2026-12-17
- **修复 MIDI 音乐音色失真与打击乐白噪声问题（Issue #1）**：
  - 全新内置 **128 乐器 2-OP FM / 减法 GM 合成器**（[gm_synth.h](src/gm_synth.h)），为钢琴/电钢、风琴、过载/失真电吉他、拨弦/Slap/合成贝斯、弦乐合奏、铜管膨胀、萨克斯/长笛、方波/锯齿/五度合成主音等全部 128 种 GM 音色提供独立波形、调制衰减与 ADSR 包络。
  - 完整实现 **第 10 通道（Channel 9）GM 滤波打击乐组**（底鼓、军鼓、边击、三连拍手、二阶高通金属踩镲/吊镲/叮叮镲、通鼓、牛铃、拉丁打击乐、木鱼、三角铁等），修复 J2ME 短 `Note-Off` 误斩断鼓点的问题并加入标准 **Hi-Hat 止音组**（Closed/Pedal Hi-Hat 42/44 自动平滑切停 Open Hi-Hat 46）。
  - 修正 MIDI 混音与控制器语义：采用标准 **GM 平方感知力度/音量/表情曲线**、支持 **RPN 0,0 弯音范围**（CC 101/100/6/38）、**CC 1 调制轮颤音**、同音重触发防叠音、优先回收已释放音符的智能复音抢占（64/96 复音）与软膝主限幅器（彻底消除高复音硬削波爆音）；支持 `ux0:data/PiJava/midi-synth-legacy.enable` 临时回退旧合成器对照。
- **新增零依赖原生 SoundFont 2.01 (`.sf2`) 采样音色引擎**（[sf2_synth.h](src/sf2_synth.h)）：
  - 启动时自动探测 `ux0:data/PiJava/soundfont.sf2`（或 `gm.sf2`、`soundfonts/gm.sf2`，安全上限 `32 MiB`），完整支持预设/乐器 Zone 继承、立体声双区声像、循环采样、AHDSR 包络、低通滤波、Bank 128 打击乐与 `exclusiveClass` 止音组；未放置 `.sf2` 时无缝使用新版内置 GM 合成器。
- **内置零依赖压缩 WAV 解码器**（[audio_engine.h](src/audio_engine.h)）：
  - `parseWav()` 新增支持 **PCM 24-bit**、**IMA-ADPCM (`0x0011` 单/双声道)**、**MS-ADPCM (`0x0002` 单/双声道)**、**ITU G.711 A-law (`0x0006`)**、**μ-law (`0x0007`)** 及 **`WAVE_FORMAT_EXTENSIBLE` (`0xFFFE`)**，补齐 Vita 端压缩 WAV 音效兼容；新增 [test_audio_synth_and_sf2.py](tools/test_audio_synth_and_sf2.py) O2 + ASan/UBSan 回归并接入 CI。

## v0.87 (`APP_VER 00.87`) — 2026-12-17
- **上游 `v0.2.130-R53-fit12` 三批特性完整同步（引导类库扩至 `337` 个 `.class`）**：
  - 新增 `javax.microedition.io.file`（FileConnection）、`javax.microedition.pim`、`javax.microedition.pki`、`javax.microedition.sensor`、`CustomItem`、`BufferedInputStream`/`FilterInputStream`、JSR-82 蓝牙扩展、厂商背光/震动接口及规范 `PlayerEvent` 异步回调，保持 `J2S5`/`J2S6` 即时存档兼容与 `Canvas` 触屏钩子完整。
  - 新增游戏内 **「修改数值」（Game Data Editor）** 内存检索与修改、**多 MIDlet 入口选择器**、硬件 **0°/90°/180°/270° 屏幕旋转**、规范 `Form`/`StringItem`/`ImageItem` 排版、`archive_crc32` 安全校验、容错 MIDI 解析与 `type_relation` / `lookup_switch` / `StringPositions` / `arraycopy_covariance` / `private_int_scratch` 等解释器与运行时增强。
- **第 1 轮 — PS Vita GXM 3 槽环形纹理、无锁三核 SMP 与低抖动音频**：
  - `vita_present::Presenter` 升级为 3 槽 GXM 纹理环，双缓冲 60 Hz 交换链下稳态帧上传实现零 `vita2d_wait_rendering_done()` GPU 栅栏等待；边界扩展像素改由缓存 RAM 直接写入，彻底消除未缓存 CDRAM 回读，并加固首次上传失败回滚路径的 fence-before-free 守卫。
  - 新增无堆分配、无互斥锁的 `p7::Pool::parallel_3way()`（主核 + Core 1 / Core 2）并修复 Vita 核心 0 忙等空转；音频环形缓冲无锁化，帧统计指标对齐修正。
- **第 2 轮 — VM 解释器、分页无搬移堆存储与并行 GC**：
  - 引入 `PagedStore`（[paged_store.h](src/paged_store.h)）管理 `g_heap` 与 `g_classes`，消除扩容搬移；压缩 `ArrayStorage` 热字段、消除 `SmallValueVec<16>` 冗余初始化；`execute_fast_batch_threaded` 去除栈帧拷贝并严格控制体积至 `16.1 KiB` 完整驻留 Cortex-A9 32 KiB L1I 缓存；去除 `read_leaf` TLS 查询并加速流/加载/`StringBuilder`/ASCII 哈希内建；`P7GC` 采用 TTAS + 位图 + 3 核并行标记，显著缩短 GC 停顿。
- **第 3 轮 — M3G 深度提速 & 全新 MascotCapsule Micro3D v3 原生 3 核 NEON 后端**：
  - **M3G**：修复 `run_raster` 中 `sortZ` 排序反转缺陷并复用静态排序缓冲；预计算 `BaseTri` 边界与边缘方程、解锁 `TRUE_COLOR | OVERWRITE` 进入 3 核 NEON 光栅路径（保持 `alphaThreshold > 0` 回退）；新增 NEON 4 像素 `ALPHA` 混合、`run_half_mip_pot_general` 4 像素 NEON 尾部、无除法 O(1) `envelope_skip`、骨骼外循环 `skin_block`、NEON `multiply_core`/`morph_mesh_native`、原生 `skin_mesh_native`（SHA-256 校验 `SkinnedMesh$BoneData`）与 `FlushLightCache` 眼空间光源缓存。
  - **Micro3D v3**：新增 SHA-256 校验的原生 C++/NEON/3 核 SMP 后端（[micro3d_native_intrinsics.h](src/micro3d_native_intrinsics.h)），完整覆盖 `flushPrimitives`（全部 8 种仿射三角形着色器 × 4 种混合模式、Colorkey、Toon、精灵/线段/点、环境贴图，8 行无锁分带 3 核并行）、`quickSort`、`processVertices`、`processLighting` 与 3 核帧缓冲读写，同时在渲染边界自动补喂音频，并支持通过 `ux0:data/PiJava/micro3d-native.reference.enable` 一键回退纯 Java 对照。
- **第 4 轮 — 2D ARMv7 NEON 绘图器、字形缓存、显示滤镜向量化与 CI 回归**：
  - `raster_region`、`rgb_fill` 与半透明 `fill_rect` 全面 ARMv7 NEON 向量化（整个目标文件累计生成 4,534 条 NEON 向量指令），`raster_primitives::line` 改为无除法增量 Bresenham，`draw_string` 增加水平预裁剪与左对齐免测宽，新增 256 项直映 CJK 与 `small12` 字形缓存；`vita_scanlinesdx` 升级 NEON 4 像素着色 + 3 核并行，全部 6 种显示滤镜采用 1D 查表消除每帧 61 万+次 64 位除法；新增 `tools/test_vita_perf_waves.py` 全链路比特一致与 ASan/UBSan 回归套件并接入 GitHub Actions CI。

## v0.86 (`APP_VER 00.86`) — 2026-12-07
- **修复 PS Vita 存储剩余空间查询失效（部分游戏按 `确认` / `5键` 无法开启新游戏）**：`j2me_rms::free_bytes` 新增原生 `__vita__` 分支，彻底绕过 VitaSDK newlib `statvfs()` 漏返回 `0` 与每次调用泄漏 1 KiB `__realpath` 缓冲的缺陷；自动解析挂载分区前缀（默认 `ux0:`），优先调用 `sceIoDevctl(dev, 0x3001)` 获取精确剩余容量与簇大小，受限时自动回退至 `sceAppMgrGetDevInfo`，解决《宠物王国》系列、《九天仙梦》、《天下第一》等校验 `RecordStore.getSizeAvailable()` 的游戏无法进入新游戏的问题。
- **修复 15 FPS 轮询型游戏触屏/短按吞键**：`vita_frontend::Keys::poll_latched` 为带后台工作线程的 `Canvas` / `FullCanvas` / `GameCanvas(false)` 游戏新增亚帧短按释放保护（最长 `90 ms` 或经历 `2` 个渲染帧回合后自动释放），长按松手 `0 ms` 即时释放，连续切键严格先释放旧键再触发新键，并保持 `GameCanvas.getKeyStates()` 物理按住位零延迟。

## v0.85 (`APP_VER 00.85`) — 2026-12-06
- **M3G 通用 POT Mipmap 三核整帧光栅与视锥预裁剪扩容**：新增 `run_half_mip_pot_general`（支持 Gouraud 顶点色、双包裹模式、全部 `Texture2D` 调制混合、`currAlphaFactor` 及 `CompositingMode` `REPLACE`/`ALPHA`），将带顶点色与混合的 POT Mipmap 子网格纳入数学包络免备份直写与 `QueueBatch` 三核 8 行水平条带并行队列；局部 AABB 包围盒缓存由 32 槽扩至 512 槽，视锥预裁剪门槛下调至 `>=4` 顶点；新增 `Node.getTransformTo` 内建与 `Vector.indexOf(String/Integer)` 值相等快路径。
- **三核 NEON 目标缓冲桥接与深度清零去重**：`_readTarget`/`_writeTarget` 升级为 16 像素 ARMv7 NEON 向量交织转换并启用三核 `parallel_3way` 分片；对刚经 `_fillShort(..., 32767)` 清零的 `depthBuffer` 自动跳过紧接的全屏 `Graphics3D.clear` 重复写入。
- **三核并行 GC 槽位清扫与小数组保容复用**：堆容量 `>= 4,096` 时启用三核确定性并行清扫，并对 `<= 256 B` 短命数组跨 GC 保留底层缓冲原地复用。
- **崩溃安全异步合并 RMS 写盘与游戏遮罩双核预热**：新增后台 `PiJavaRmsWorker` 按路径自动去重折叠连续 `ux0:` 存档操作（暂停/休眠/即时存档/退回游戏库/退出强制同步刷盘，`rms-sync.reference.enable` 可一键回退同步写盘）；进入游戏首帧前双核并行预解码 `640×720` 外框皮肤；原生日志队列扩至 256 条。

## v0.84 (`APP_VER 00.84`) — 2026-12-06
- **新增「显示缩放」设置项（默认 `等比适应居中`）**：在 `更多设置` 中新增 `等比适应居中`（保持原始宽高比最大化居中呈现、零拉伸零裁切）、`拉伸铺满`、`整数倍居中` 三档切换并持久化至 `menu.cfg`。
- **新增每游戏「画布尺寸」可视化预设与文件名分辨率识别**：支持在菜单内一键切换 `自动 / 240x320 / 208x208 / 176x208 / 176x220 / 128x160 / 128x128 / 320x240 / 360x360`；自动识别 JAR 文件名中的 `(208x208)` 等分辨率标记，并对旧 `240×320` `J2S5` 即时存档支持纯黑未绘边缘无损裁切居中及触屏坐标精确换算。

## v0.83 (`APP_VER 00.83`) — 2026-12-05
- **M3G 渲染队列整帧三核并行光栅化**：`flushRenderQueue` 新增 `QueueBatch` 跨全队列单次 `parallel_3way` 分叉汇合，覆盖全部小包围盒子网格与 `Sprite3D`，并提供动态 `ensure_triangle_pool` 扩容。
- **零堆分配原生 `Object3D.animate(int)` 与 20 项变换/容器内建**：C++ 原生实现 `STEP`/`LINEAR`/`SLERP`/`SPLINE` 四种关键帧插值与属性写回，新增 `Transformable`/`Transform`/`Vector`/`Graphics3D` 高频直通内建及 6 字节单字段 setter 热循环快路径。
- **Vita `ux0:` RMS 内存快缓存**：新增会话级 `j2me_rms_fast_cache` 与 `.tmp`+`.previous` 原子替换。

## v0.82 (`APP_VER 00.82`) — 2026-12-05
- **原生 PS Vita 三核 Cortex-A9 SMP 工作池与并行 `P7GC`**：基于 `SceKernel` 线程与同步原语绑定 User Core 1 / Core 2 工作线程，规避 `arm-vita-eabi` 单线程 TLS 别名问题，实现三核工作窃取并行标记与 `Obj` 首缓存行紧凑重排。
- **M3G 三核水平条带光栅化与局部 AABB 视锥预裁剪**：支持逐像素一致的三核 8 行条带并行光栅化、8 角点视锥预裁剪、`queueNode` 原生扩容及解释器 `checkcast`/`instanceof`/`aastore`/`lsub` 热循环内联。
- **后台异步增量 `icons.cache` 持久化与 9 行翻页局部重绘**：后台落盘消除进游戏阻塞，L/R 满页翻页合并紧致矩形局部上传，并缓存游戏外框合成像素。

## v0.81 (`APP_VER 00.81`) — 2026-12-05
- **3D 稳帧与峰值消峰**：重写无 `fmod` 整行批量 `Background` 快清、零堆分配原生 `Group.pick`（含局部 AABB Ray-Slab 剔除）、`Camera` 脏投影矩阵原生重算、ARMv7 NEON 光栅寄存器流水线优化及 Vita `16,384` 对象自适应 GC 窗口。
- **持久化图标缓存与后台解码线程**：新增 `ux0:data/PiJava/icons.cache`（`PJIC0001` + CRC32）、单次打开 `extract_jar_icon_and_manifest`、`PiJavaIconWorker` 后台解码与 9 行整页合并提交呈现。

## v0.79 – v0.80 (`APP_VER 00.79 – 00.80`) — 2026-12-04
- **独立音频合成输出线程**：新增 64 KiB `PiJavaAudioOut` 独立线程并行执行 WAV/MIDI 合成与音频输出，彻底解耦 VM 渲染帧率与音频供给。
- **输入防误触加固**：修复游戏态门控等待与背触握持幽灵长按问题（自动映射默认关闭后触四角，支持 `rear-touch.enable` 或自定义映射显式开启）。

## v0.69 – v0.78 (`APP_VER 00.69 – 00.78`) — 2026-11-30 ~ 2026-12-03
- **上游 0.2.130 Stage 1 类库合并与主界面升级**：引导类库扩展至 293 个 `.class`（新增 `Reference`/`WeakReference`/`DateField`/`Spacer` 等）；游戏库支持 40×40 真实 JAR 图标列、游玩时长统计（`playtime.cfg`）、四种列表排序与 `更多设置` / `关于` 面板。
- **M3G 光照与 NEON 光栅增强**：新增原生带光照 `renderSubmesh`、`SubmeshLighter`、NEON 批量顶点变换与数学包络验证免备份快路径。

## v0.66 – v0.68 (`APP_VER 00.66 – 00.68`) — 2026-11-28 ~ 2026-11-29
- **15 枚抗锯齿 PS Vita 按键图标精灵**：全前端页面统一升级为预乘 Alpha 透明抗锯齿 PS Vita 实体按键与背触四象限图标。
- **完整 MascotCapsule Micro3D v3 支持与 M3G 正确性修复**：集成 MascotME（MIT 许可）16 个 Micro3D v3 运行类与 ARM NEON 像素桥接。
- **纯应用内 `A-Z / #` 中文拼音首字母定位与游戏收藏夹**：覆盖 GB2312 / Unihan 汉字首字母检索，彻底移除对系统 `SceImeDialog`/`SceAppUtil` 的依赖。

## v0.57 – v0.65 (`APP_VER 00.57 – 00.65`) — 2026-11-25 ~ 2026-11-27
- **基础移植完善与 Batch 1–5 性能优化**：完成 LiveArea 启动资源、电源休眠回调修复、计算跳转解释器、MIDI 分段包络递推软合成、M3G 融合半屏光栅内核、近平面裁剪与 ARM NEON 呈现上传管线。
