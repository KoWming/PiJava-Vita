# Pi Java Vita 移植演进与更新日志

> 上游仓库：[https://github.com/incuryou/PiJava](https://github.com/incuryou/PiJava)  
> 本 PS Vita 移植版本与说明文档由 AI 辅助开发完成；代码仓库与构建产物均不包含任何商业 J2ME 游戏资源本体。

---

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
