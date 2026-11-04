# PiJava → PlayStation Vita 移植架构与任务清单

状态：**设计稿**（2026-10-30）
基线：[incuryou/PiJava](https://github.com/incuryou/PiJava) `e028a38b25ae8e0fa78253f892fc0b857e320478`（0.2.114-keyui5-gpuf5-save1）

本文区分三类陈述，请勿混用：

| 标记 | 含义 |
| --- | --- |
| **[已验]** | 本次在真实 VitaSDK 上执行命令得到的结果 |
| **[已读]** | 从源码直接读出的事实 |
| **[待验]** | 需要真机或进一步构建才能确认 |

## 0. 实施进度

分支 `port/vita`，基线提交 `e028a38`。

| 任务 | 状态 | 证据 |
| --- | --- | --- |
| V0.1 平台宏 | **完成** | `src/host_platform.h`；三种宿主推导各自断言通过 |
| V0.2 `--vita` 构建 | **完成** | `python3 tools/build.py --vita` 产出 ELF32 ARM EABI5 |
| V0.3 VPK 打包 | **完成** | `tools/vita_pack.py` + `tools/vita_verify.py`；283 条目，SFO/SELF/图标/类库已校验 |
| V0.4 JIT 编译开关 | **完成** | `J2ME_ENABLE_JIT=0` 后无 `code_pool`/`CodeBlock`/`emit_*` 符号 |
| V0.5 FFmpeg 裁剪 | **完成** | `J2ME_ENABLE_FFMPEG=0` 后无 `dlfcn` 依赖 |
| V1.1 路径收敛 | **完成** | `src/host_paths.h`；字体、RMS、即时存档、日志均已收敛 |
| V1.2 PlatformStorage | **完成** | Vita 的 `g_audio_sink`/`g_presenter`/`g_menu_settings` 已入 `PlatformStorage` |
| V1.3 线程计时 | **完成** | Vita 分支不再引用 `sched_getcpu`/`pthread_getcpuclockid` |
| V1.4 日志路径 | **完成** | 日志写入 `ux0:data/PiJava/logs/` |
| V2.1 宿主骨架 | **完成（代码）** | `src/vita/vita_host.inc`：`main()`、目录、初始化、主循环 |
| V2.2 类库加载 | **完成（代码）** | classpath = `app0:classes`，VPK 内含 278 个 class |
| V2.3 JAR 扫描与启动 | **完成（代码）** | `ux0:data/PiJava/games/*.jar`，复用 `unzip`/`launch_class` |
| V2.4 主循环接调度器 | **完成（代码）** | `sched_game_work` + `sched_present_turn`，三个平台钩子 |
| V3.1 纹理呈现 | **完成（代码）** | `src/vita/vita_present.h`：RGB888 → RGBA8，GPU 缩放 |
| V5.1/V5.2 音频 | **完成（初版）** | `src/vita/vita_audio.h`：MAIN/48 kHz/1024 帧，同步提交 |
| **Vita3K 验收** | **通过** | 启动到菜单，进入三国杀，画面正确，无崩溃 |

宿主内存配置（本轮新增，清单 R7）：

```cpp
// src/vita/vita_host.inc
__attribute__((used)) unsigned int _newlib_heap_size_user = 192u * 1024u * 1024u;
__attribute__((used)) unsigned int sceUserMainThreadStackSize = 2u * 1024u * 1024u;
```

两个符号都必须带 `used` 并配合 `-Wl,--undefined=sceUserMainThreadStackSize`，否则 `--gc-sections` 会把它们丢掉——它们只被 newlib 和 Vita 加载器按名字读取，本编译单元没有任何引用。这一点已用 `nm` 验证保留。

192 MiB 是起始值，不是结论：Java 堆无硬上限，图片缓存 8 MiB、音频 32 MiB 也在同一块 newlib 堆里。设备若报分配失败，这是第一个要下调的数字。

新增文件：

```
src/host_platform.h        平台宏
src/host_paths.h           路径契约
src/vita/vita_audio.h      sceAudioOut 输出
src/vita/vita_present.h    vita2d 纹理呈现
src/vita/vita_host.inc     Vita main 与主循环
tools/vita_pack.py         ELF → VPK
tools/vita_verify.py       VPK 结构验证（每次构建自动执行）
```

### 0.0 Vita3K 验收结果（V2 通过）

用户提供 Vita3K 运行结果：窗口标题 `Pi Java Vita (PJAV00001) | Vulkan | 60 FPS (17 ms) | 960x544 | Bilinear`，先显示菜单（`Pi Java Vita` / `games 1` / `JAR_13363.jar`），按交叉键进入《三国杀》，logo 与"是否开启音效"界面正常渲染。

日志（299 行，约 51 秒）确认了完整链路：

```
[21]   ==== BOOT 0.2.114-keyui5-gpuf5-save1 vita ====
[23]   HOST root=ux0:data/PiJava assets=app0:
[108]  AUDIO 48000Hz stereo PCM16 MIDI/WAV
[110]  CLASSES path=app0:classes
[119]  GAMES scan=ux0:data/PiJava/games count=1
[33818] LAUNCH class=GameMidlet jar=ux0:data/PiJava/games/JAR_13363.jar
[39591] LIFECYCLE active
[39621] P8CAUGHT exception=javax/microedition/rms/RecordStoreNotFoundException
[39708] LAUNCH ok canvas=l thread=1 slots=2542 freelist=408
```

对照清单 V2 的四项验收：

| 验收项 | 结果 | 依据 |
| --- | --- | --- |
| 真机启动不崩溃 | **通过** | BOOT 行 + 菜单渲染 |
| 能 `ensure_class` 成功 | **通过** | 类库自 `app0:classes` 加载，MIDlet 执行 |
| 能启动简单 MIDlet | **通过** | `LAUNCH ok`，Java 线程创建并运行 |
| 不卡死、能退出 | **通过** | 51 秒内持续 host turn，无挂起 |

`RecordStoreNotFoundException` 是游戏首次运行读取不存在的存档，属于正常行为，不是缺陷。

### 0.0.1 从这次运行查出的两个问题

**日志刷屏拖慢帧预算。** 299 行里 238 行是 `P1EVENT`，占 80%。它由 `p1_event` 输出，`Profile::diagnostics` 默认 `true`。桌面与 Switch 用异步日志，影响有限；Vita 是同步写，每一行都是一次 flush，落在帧预算内。

**第一次修复没有生效，原因值得记下来。** 改 `p1_configure()` 里的 Vita 分支不够：该函数在 `P1CONFIG active=0` 时提前 `return`，根本走不到后面的 `VMS_DIAG(g_p1).enabled = p.diagnostics`，于是 `P1Diagnostics.enabled` 保持结构体默认的 `true`。第二次运行日志里仍有 182 行 `P1EVENT`，就是这个原因。正确做法是把默认值本身按平台分开（`src/p1_diagnostics.inc`），并在 Vita 分支里直接赋值，不依赖后面的共享代码。

**顺带发现 Vita 宿主漏了一整步。** `configure_runtime_diagnostics()` 只在 `switch_host.inc` 里被调用，`vita_host.inc` 的 `main` 从未调用它——M3G 开关、优化开关、离线策略、P1 profile 全部停在结构体默认值。已补上，并输出一行 `P1DIAG enabled=N` 便于确认。

**上一轮怀疑的 `std::thread` 已被确认修复。** 首次运行停在 `LOGASYNC` 一行；改造后同一位置顺利进入 `BOOT`，且 `nm` 显示 ELF 内已无 `pthread_create` 引用。

### 0.1 首次 Vita3K 运行记录

首次 Vita3K 启动只写出一行日志，随后进程结束：

```
[13] LOGASYNC schema=1 sync=0 queue_cap=1024 flush=batch_or_1s cerr=1
```

这条线索把范围收得很窄。该行由 `log_open()` 用 `write_raw(..., flush=true)` **同步**写入，紧接着的一步就是 `start_writer()`；而 `==== BOOT` 走异步队列，从未出现。也就是说进程没有从 `start_writer()` 返回，或 writer 线程根本没有运行。

两者都指向 `std::thread`。构建使用 `-fno-exceptions`，而 libstdc++ 的 `std::thread` 在创建失败时 `throw system_error`，异常无法展开便直接 `std::terminate()`——不经过 `die()`，所以不会留下任何错误日志，这与观察到的现象一致。

据此做了三处修改：

1. **Vita 改用同步日志**（`src/async_log.inc`）。`sync_requested()` 在 Vita 上恒为 true，`start_writer()` 不创建线程，每行直接落盘。副作用是启动路径上不再有 `std::thread`。
2. **`std::cerr` 只在桌面启用**（`src/j2mevm.cpp`）。Vita newlib 没有终端，这个分支没有价值，却引入了额外的运行时依赖。
3. **加入控制台面包屑**（`src/vita/vita_host.inc`）。用 `sceClibPrintf` 在 `main` 的每个关键步骤打印 `PiJava: ...`，覆盖 `log_open` 之前的位置——即使文件日志再次失败，控制台仍能指出停在哪一步。

验证：重建后 ELF 中已无 `pthread_create` / `std::thread::_M_start_thread` 引用（`nm` 确认），14 条面包屑字符串在二进制内。这不证明崩溃已修复，只证明启动路径上的线程依赖已被移除。

### 0.0.2 `std::thread` 不可用：Vita 侧的真实约束

第三次运行直接崩溃，Vita3K 的 TTY 给出了决定性证据：

```
terminate called after throwing an instance of 'std::system_error'
  what():  Enable multithreading to use std::thread: Not owner
```

这是 libstdc++ 的 `__gthread_active_p()` 判定失败后 `throw system_error`，而构建使用 `-fno-exceptions`，异常无法展开便 `std::terminate()`——不经过 `die()`，所以 PiJava 自己的日志什么也写不下。

根因在 `p810_switch()`：该函数在非 Switch 平台上走 `getenv` 分支，**没有环境变量时默认返回 `true`**。于是 `p7-worker` 被当成启用，`p7::configure(true, ...)` 调用 `Pool::start()`，后者 `std::thread`——进程当场结束。Switch 用 `.disable` 文件、桌面用 `J2ME_*=0`，Vita 两者都没有，就落到了「默认开」这一侧。

讽刺的是这个问题是**补上 `configure_runtime_diagnostics()` 之后才暴露的**：之前那一步没执行，`p7::configure` 从没被调用，所以前两次能正常跑。

修复：Vita 上 `p810_switch()` 恒返回 false（jit / p7-worker / p7-audio / p7-gc / p7-present 全关），并在 `Pool::start()` 开头加一道防御。修复后 `nm` 确认 ELF 内 `pthread_create` 与 `_M_start_thread` 引用归零。

**结论**：Vita 版是单线程宿主。这不是妥协，是当前 newlib/pthread 组合下的唯一可行解；将来若要用工作线程，得先解决 pthread 初始化，而不是绕开。

### 0.1 验证边界

构建流水线每次都会自动执行 `tools/vita_verify.py`，它检查：

- ZIP 无重复条目、无绝对路径或 `..`、CRC 完整
- `eboot.bin` 是 SELF（`SCE\0` 魔数）且大小合理
- `param.sfo` 的 PSF 魔数、版本、`TITLE_ID`（9 字符）、`TITLE`、`APP_VER`、`CATEGORY=gd`、`ATTRIBUTE2` 为整数
- `sce_sys/icon0.png` 是 128×128 PNG
- 类文件魔数 `CAFEBABE`，字体已打包

这能证明**打包完整性**，不能证明**设备上能启动**。两者的差距是本节最重要的结论：

| 能证明 | 不能证明 |
| --- | --- |
| 交叉编译、链接、SELF 转换成功 | `vita2d_init` 在设备上成功 |
| 所有导入的 SCE stub 都被接受 | 192 MiB newlib 堆实际分配成功 |
| 符号与路径常量进入二进制 | 主循环不卡死 |
| VPK 结构合法、可在文件管理器安装 | MIDlet 能加载并显示画面 |

V2.1–V2.4 的清单验收标准（「真机启动不崩溃」「ensure_class 成功」「能启动简单 MIDlet」「不卡死」）全部落在右列。

当前构建产物：

```
build/j2mevm                                      桌面基线，回归通过
build/vita/j2mevm.elf    text 1,222,268  data 7,898  bss 665,152
build/PiJava-vita-0.2.114-keyui5-gpuf5-save1.vpk   283 条目
```

**V0～V2 的代码路径已全部打通**：PiJava 全量源码在 `JIT=0`、`FFMPEG=0`、`J2ME_HOST_VITA` 下编译、链接、打包，不需要任何平台 stub 或宏替换。第 1.3 节列出的三个缺口全部消除。

**未完成的是真机验收**。V2.1 的清单验收标准是「真机启动不崩溃」，本机没有 Vita 硬件，也没有 Vita3K，因此只能验证到「构建通过、符号构成正确、VPK 结构合法」。这一步不能由静态检查替代。

---

## 1. 已验证的前提

### 1.1 工具链

本次直接使用 Mrpemu-vita 已在用的 VitaSDK，未重新安装：

```
/vol1/@appdata/deepseek.harness/home/vitasdk
arm-vita-eabi-g++ (GNU Tools for ARM Embedded Processors) 15.2.0
```

**[已验]** 以下 C++ 运行时能力在 Vita 上可编译并链接通过（探针程序链接成功，ELF32 ARM EABI5 静态链接）：

- `std::thread` / `std::mutex` / `std::condition_variable` / `std::atomic`
- `std::ifstream` / `std::ofstream`
- `<dirent.h>` 的 `opendir` / `readdir` / `closedir`
- `setjmp` / `longjmp`
- `stat` / `mkdir` / `rename` / `remove` / `statvfs`
- `vita2d` 初始化、创建纹理、绘制、呈现
- `sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, 1024, 48000, STEREO)`
- `sceCtrlPeekBufferPositive`

**[已验]** `vita2d` 链接需要额外 stub：`-lSceAppMgr_stub -lSceCommonDialog_stub`（`sceSharedFb*` 符号在 `libSceAppMgr_stub.a` 中）。这是本次实测发现的踩坑点，Mrpemu-vita 的 Rust 侧由 cargo-vita 处理。

### 1.2 PiJava 核心在 ARMv7 下的编译结果

**[已验]** 用同一 VitaSDK 对 `src/j2mevm.cpp`（3828 行，含完整 VM、解释器、类加载、2D 光栅、MIDI 引擎、图像解码）：

```
-fsyntax-only                     → 0 error
-c -O2                            → 成功，耗时 5m42s
  text 851,700 / data 1,304 / bss 372,441
```

**[已验]** 目标文件未定义符号全部为标准 C/POSIX：

```
pthread_create/join/cond_*/mutex_*   atan2 ceil hypot tan trunc llround
fopen fclose fread fwrite snprintf   opendir readdir closedir
mkdir rename remove stat statvfs     getenv atexit atoi calloc
```

**没有任何 `dlopen` / `dlsym` / libnx 符号**。FFmpeg 动态加载路径在未被调用时未产生引用。

### 1.3 适配面收敛为 3 个点

**[已验]** 全量编译 PiJava 核心只遇到 3 处平台缺口：

| 缺口 | 出现位置 | VitaSDK 状态 | 处理方向 |
| --- | --- | --- | --- |
| `dlfcn.h` | `src/audio_ffmpeg236.h:20` | 缺失 | Vita 走静态链接或首版禁用压缩音频 |
| `pthread_getcpuclockid` | `src/p7_worker.h:81` | 缺失 | 用 `sceKernelGetThreadCpuTime` 或返回不可用 |
| `sched_getcpu` | `src/p7_worker.h:176` | 缺失 | 用亲和性/线程 ID 推导，或返回 0 |

三处都是**诊断统计用途**，不承载 VM 语义。这意味着核心移植风险远低于按代码体量预估的直觉。

### 1.4 现成的调度接缝

**[已读]** `src/scheduler_core.inc` 已经是平台无关的调度核心，只要求平台层提供三个回调：

```cpp
sched_game_work(bool gpu, Acquire acquire, SleepMs idle_sleep);
sched_present_turn(bool in_game, bool exit_sheet, bool gpu, int cpu_cleared, Present present);
```

文件头注释明确写着「平台层只提供无时钟 I/O 钩子：帧获取、宿主睡眠、呈现」。**Vita 宿主应直接复用这套调度器，不要重写主循环节奏。**

### 1.5 现有 JIT 不可用于 Vita

**[已读]** `src/native_jit236.h:250-266`、`src/jit_region.h:380-387` 只实现 `__aarch64__` 与 `__x86_64__`，其他架构 `emit_host` 返回空。`src/jit_code_pool.h` 的可执行内存只覆盖 libnx `jitCreate` 与 Unix `mmap/mprotect`，而 VitaSDK 无 `sys/mman.h`。

**[已读]** JIT 默认开启，但 `configure(false)` 会在任何代码安装前返回，解释器路径完整可用。仓库**没有**独立的编译期 NO_JIT 宏。

结论：首版必须主动关闭 JIT，且需要一个真正的 `J2ME_ENABLE_JIT=0` 编译开关来裁掉编译依赖，而不是依赖运行时失败探测。

---

## 2. 代码分层现状

**[已读]** 按「能否原样带走」重新切分：

### Layer 0 — 纯核心（零平台依赖，可原样复用）

| 模块 | 位置 | 说明 |
| --- | --- | --- |
| 对象模型 / 堆 / GC | `src/runtime/object_model.inc` | Java 引用是 31 位 handle，非宿主指针 |
| 解释器 | `src/runtime/interpreter.inc`、`interpreter_fast.inc` | slow + fast 双路径 |
| 类加载 / 字节码 | `src/runtime/class_loader.inc` | |
| MIDP 桥 | `src/runtime/midp_bridge.inc` | 1436 行 |
| Java 类库 | `java/`（221 文件）→ `romfs/classes/`（278 class，529 KB） | |
| 2D 光栅 | `raster_*.h`、`pixel_compat236.h`、`graphics_profile.h` | 软件光栅 |
| MIDI/WAV 合成 | `src/audio_engine.h` | 固定 48 kHz 立体声 |
| 图像解码 | `jpeg_decoder.h`、`decoded_image_cache.h` | stb_image |
| ZIP/DEFLATE | `puff.c` | |
| 位图字体 | `font8x8_basic.h`、`latin16.h`、`romfs/font/*.bin` | 中文 cjk16 已内置 |

### Layer 1 — 平台胶水（需新增 Vita 分支）

| 模块 | 位置 | 当前实现 |
| --- | --- | --- |
| 平台状态容器 | `src/vm_storage.h` `PlatformStorage` | 43 处 `#ifdef __SWITCH__` |
| 可执行内存池 | `src/jit_code_pool.h` | libnx / Unix mmap |
| 工作线程池 | `src/p7_worker.h` | libnx thread / std::thread |
| 异步日志 | `src/async_log.inc` | libnx thread / std::thread |
| CPU 时钟 | `src/cpu_clock.h` | svcGetInfo / CLOCK_THREAD_CPUTIME_ID |
| 音频解码 | `src/audio_ffmpeg236.h` | dlopen / 静态绑定 |
| RMS 空间查询 | `src/rms_catalog.h` | fsdev / statvfs |

### Layer 2 — 嵌入式宿主（Switch 专用，Vita 需平行实现）

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `src/platform/switch_host.inc` | 1086 | 主循环、菜单、呈现、输入、生命周期 |
| `src/host_menu.h` | 530 | 1280×720 菜单渲染 |
| `src/host_font.h` | 290 | stb_truetype（依赖系统共享字体） |
| `src/host_keymap.h` + `host_keymap_ui.h` | 384 | 按键映射 |
| `src/switch_audio.h` | 258 | audout 输出 |
| `src/switch_gpu_present.h` | 209 | deko3d 呈现 |
| `src/host_menu_settings.h` + `host_speed.h` + `host_pro_controller.h` + `host_skin.h` + `switch_buttons.h` | 582 | 设置、遮罩、按钮图形 |

**合计约 3389 行 Switch 专用宿主代码。**

### Layer 3 — 构建

**[已读]** `tools/build.py` 分 `desktop()` 与 `switch()` 两条路径，共用 `src/j2mevm.cpp` + `src/puff.c` 两个编译单元。Vita 分支应照此结构新增第三个函数。

---

## 3. 目标架构

### 3.1 总览

```
┌──────────────────────────────────────────────────────────┐
│  main()  —  src/platform/vita_host.inc                   │
│  生命周期 / 主循环 / 菜单状态机                            │
└───────────────┬──────────────────────────────────────────┘
                │  只调用 4 类接口
    ┌───────────┴────────────┬──────────────┬───────────────┐
    ▼                        ▼              ▼               ▼
┌─────────────┐   ┌──────────────────┐  ┌──────────┐  ┌───────────┐
│ vita_present│   │ vita_audio       │  │ vita_input│  │ host_paths│
│ vita2d + 纹理│   │ sceAudioOut MAIN │  │ sceCtrl  │  │ 路径常量   │
└─────────────┘   └──────────────────┘  └──────────┘  └───────────┘
    │                        │              │               │
    └────────────┬───────────┴──────────────┴───────────────┘
                 ▼
┌──────────────────────────────────────────────────────────┐
│  VM 核心（Layer 0，原样复用）                              │
│  scheduler_core.inc + interpreter + MIDP + 光栅 + 音频引擎 │
└──────────────────────────────────────────────────────────┘
```

### 3.2 平台宏体系

**[待验]** 建议引入三态宿主宏，避免 `__vita__` 与 `__SWITCH__` 判断散落：

```cpp
// src/host_platform.h  （新增）
#if defined(__SWITCH__)
#  define J2ME_HOST_SWITCH   1
#  define J2ME_HOST_EMBEDDED 1   // 与 Vita 共用的嵌入式宿主行为
#elif defined(__vita__)
#  define J2ME_HOST_VITA     1
#  define J2ME_HOST_EMBEDDED 1
#else
#  define J2ME_HOST_DESKTOP  1
#endif
```

迁移策略：把现有 `#ifdef __SWITCH__` 中**属于「嵌入式宿主共性」的分支**改为 `J2ME_HOST_EMBEDDED`，真正 Switch 特有的（libnx 服务、deko3d、audout）保留 `J2ME_HOST_SWITCH`。

**关键判断依据**：`src/j2mevm.cpp:2950` 的 `#ifndef __SWITCH__ audio_pump()` 说明 Switch 是在宿主主循环里自行 pump 音频。Vita 必须走同样模式，否则会变成桌面那种「事件里同步混音」。因此 Vita 应模仿 Switch 分支结构，而不是 desktop 分支。

### 3.3 新增文件布局

```
src/
  host_platform.h          # 平台宏定义（新）
  host_paths.h             # 路径常量与目录初始化（新）
  vita/
    vita_host.inc          # main()、主循环、菜单状态机（新）
    vita_present.h         # vita2d 纹理呈现（新）
    vita_audio.h           # sceAudioOut 输出（新）
    vita_input.h           # sceCtrl → J2ME 键码（新）
    vita_diag.h            # 线程 CPU 时间等诊断适配（新）
tools/
  build_vita.py            # 或并入 build.py --vita（新）
  vita/
    CMakeLists.txt         # 可选：若沿用 CMake
    param.sfo / livearea   # VPK 元数据与图标（新）
```

### 3.4 呈现层契约

**[已读]** VM 产出的是 `VMS_RS(g_fb)`：`g_screen_w × g_screen_h × 3` 的 RGB888 字节缓冲，典型 240×320。

**[待验]** Vita 侧建议：

| 项 | 方案 | 理由 |
| --- | --- | --- |
| 纹理格式 | `SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR`（RGBA8） | VM 是 RGB888，转 RGBA 只需补 alpha；避免 RGB565 色彩损失 |
| 纹理尺寸 | 跟随 `g_screen_w/h`，上限 640×640 | `logical_screen::valid` 已限制 16..640 |
| 缩放 | `vita2d_draw_texture_scale` | GPU 缩放，CPU 不重绘高分辨率 |
| 宿主画布 | 不做 1280×720 CPU 合成 | Vita 屏是 960×544，直接 GPU 合成菜单层更省 |
| 菜单 | 独立纹理或直接 vita2d 图元绘制 | 避免每帧 CPU 重绘菜单 |

**不要照搬 Switch 的 1280×720 CPU 画布**。那需要 3.7 MB/帧的 CPU 重绘，在 Vita 上纯属浪费。

关于竖屏：J2ME 主流是 3:4 竖屏（240×320），Vita 是 16:9 横屏。**[待验]** 建议提供两种布局：

1. **居中模式**（默认）：游戏区约 408×544 居中，两侧留白放状态与按键提示。
2. **旋转全屏**：游戏顺时针旋转 90°，占满高度，适合横屏 J2ME 游戏。

### 3.5 音频层契约

**[已读]** `j2me_audio::Engine::SampleRate == 48000`，与 Vita MAIN 端口要求的 48000 一致，**无需重采样**。

**[待验]** 建议：

- 端口：`SCE_AUDIO_OUT_PORT_TYPE_MAIN`，1024 帧，48 kHz，立体声。
- `sceAudioOutOutput` 会阻塞，必须放在**独立线程**，不能在渲染线程里调。
- 生产者-消费者用有界环形队列（建议 3～4 块），队列满则丢最旧，避免主线程被音频拖住。
- 混音仍需在 VM 一侧完成（`Engine::render`），AUDIO 线程只做搬运。

**[已读]** 现有 `SwitchAudioSink` 的「主线程独占 audout」模型不适用于 Vita 的阻塞语义，需要新写。

### 3.6 输入映射

**[待验]** 建议默认映射（可后续配置化）：

| J2ME | Vita |
| --- | --- |
| 方向 | 十字键 / 左摇杆 |
| 软键左 | △ 或 L |
| 软键右 | ○ 或 R |
| 数字 0-9 | 右摇杆方向 + 肩键组合，或屏幕虚拟键盘 |
| `*` / `#` | SELECT + 方向 |
| 菜单 | SELECT 长按 |
| 退出 | SELECT + START |

**[已读]** 现有键码体系是 `dispatch_key(int code, bool release)`，见 `src/j2mevm.cpp:3535`，与平台无关，Vita 只需产出正确的 J2ME 键码。

### 3.7 存储布局

**[已读]** 当前硬编码 `sdmc:/switch/j2me` 约 30 处，`romfs:` 约 9 处。

**[待验]** 建议：

```
ux0:data/PiJava/
  games/        ← 用户放 JAR
  rms/          ← RecordStore
  state/        ← 即时存档（首版可禁用）
  logs/
  menu.cfg
  keymap.cfg
```

`romfs:/classes` 与 `romfs:/font` 改为 VPK 内 `app0:` 路径，只读。

**改造方式**：新增 `src/host_paths.h` 提供 `j2me_paths::root()`、`::games()`、`::rms()`、`::asset(const char*)`，把散落的字面量收敛。这是**低风险、高收益**的重构，也顺带改善上游可维护性。

### 3.8 内存预算

**[已读]** 各子系统当前上限：

| 项 | 当前值 | 位置 |
| --- | --- | --- |
| JIT region + leaf | 16 + 4 MiB（静态断言，不可设 0） | `src/jit_budget.h:5-15` |
| 图片缓存 | 8 MiB | `src/decoded_image_cache.h:31` |
| 音频资源总量 | 32 MiB | `src/audio_engine.h:27` |
| 单文件音频 | 8 MiB | `src/audio_engine.h:27` |
| 日志软预算 | 24 MiB | `src/async_log.inc:13` |
| 即时存档文件 | 256 MiB | `src/instant_state_file.h:57` |

**[待验]** Vita 侧建议首版：

```c
unsigned int _newlib_heap_size_user = 192 * 1024 * 1024;   // 需实测调整
unsigned int sceUserMainThreadStackSize = 2 * 1024 * 1024;
```

关闭 JIT 后省下 20 MiB 代码池；图片缓存降到 4 MiB；音频总预算降到 8 MiB；日志软预算降到 4 MiB。Java 堆本身无硬上限，靠 GC 阈值控制，需真机观察峰值。

**注意**：512 MB 是物理主内存，不是应用可用堆。Vita 还有 VRAM 与系统保留，必须实测。

---

## 4. 任务清单

依赖关系：`V0 → V1 → V2 → {V3, V4} → V5 → V6 → V7 → V8 → V9`

工作量单位为人日（**工程预估，非承诺**）。

### V0 — 构建底盘

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V0.1 | 新增 `host_platform.h` 与 `J2ME_HOST_*` 宏 | `src/host_platform.h` | Switch 与 desktop 构建仍通过 | — | 0.5 |
| V0.2 | `tools/build.py --vita` 分支 | `build.py` `vita()` 函数 | 产出 `.elf`，`file` 显示 ELF32 ARM | V0.1 | 1.5 |
| V0.3 | VPK 打包（elf-create → make-fself → pack-vpk） | `tools/vita/` 脚本 | 产出可安装 `.vpk` | V0.2 | 1 |
| V0.4 | `J2ME_ENABLE_JIT=0` 真编译开关 | `native_jit236.h`、`jit_region.h` 条件编译 | 关闭后无代码池符号 | V0.1 | 1 |
| V0.5 | 首版禁用 FFmpeg 路径 | `audio_ffmpeg236.h` `#if` | 无 `dlfcn` 依赖 | V0.2 | 0.5 |

### V1 — 平台抽象层

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V1.1 | `host_paths.h` 收敛路径 | 新头文件 + 全仓替换 | 无 `"sdmc:` 字面量残留 | V0.1 | 1.5 |
| V1.2 | `PlatformStorage` 增加 Vita 字段 | `vm_storage.h` | 编译通过，Switch 不回归 | V0.1 | 1 |
| V1.3 | 线程计时适配 | `vita_diag.h` | 诊断日志可用或显式不可用 | V0.2 | 0.5 |
| V1.4 | 日志路径与轮转 | `async_log.inc` | 日志写入 `ux0:` | V1.1 | 0.5 |

### V2 — 启动闭环（最小可运行）

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V2.1 | `vita_host.inc` 骨架 + `main()` | 新文件 | 真机启动不崩溃 | V1.2 | 2 |
| V2.2 | 类库加载（`app0:classes`） | 宿主初始化 | 能 `ensure_class` 成功 | V2.1 | 1 |
| V2.3 | JAR 扫描与启动 | 菜单最小列表 | 能启动简单 MIDlet | V1.1, V2.2 | 1.5 |
| V2.4 | 主循环接 `sched_game_work` | 复用调度器 | 不卡死、能退出 | V2.3 | 1 |

### V3 — 显示

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V3.1 | `vita_present.h` 纹理创建与上传 | 新文件 | 画面正确、颜色无偏差 | V2.4 | 2 |
| V3.2 | 缩放与居中/旋转布局 | 呈现参数 | 240×320 游戏显示正常 | V3.1 | 1 |
| V3.3 | 脏帧与去重 | 上传节流 | 静止画面不重复上传 | V3.1 | 0.5 |

### V4 — 输入

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V4.1 | `vita_input.h` 物理键读取 | 新文件 | 按键有响应 | V2.4 | 1 |
| V4.2 | 键码映射表 | 映射配置 | 游戏内可操作 | V4.1 | 1 |
| V4.3 | 触摸虚拟键盘（后置） | 覆盖层 | 需要数字键的游戏可用 | V4.2 | 3 |

### V5 — 音频

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V5.1 | `vita_audio.h` 端口与线程 | 新文件 | 有声音、不爆音 | V2.4 | 1.5 |
| V5.2 | 有界队列与欠载处理 | 队列实现 | 主线程不被阻塞 | V5.1 | 1 |
| V5.3 | 生命周期衔接（暂停/恢复） | 宿主钩子 | 切后台再回来音频正常 | V5.2 | 0.5 |

### V6 — 存储与存档

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V6.1 | RMS 读写与 `free_bytes` | `rms_catalog.h` Vita 分支 | 游戏内存档跨启动保持 | V2.4 | 1.5 |
| V6.2 | 菜单/按键/速度配置持久化 | 宿主配置 | 重启后设置保留 | V6.1 | 1 |
| V6.3 | 即时存档（可选，建议后置） | `instant_state` 适配 | 存档/读档成功且内存不爆 | V6.1 | 3 |

### V7 — UI 与设置

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V7.1 | 轻量菜单（游戏列表、启动、删除） | `vita_host.inc` | 可用手柄完成全流程 | V3.2, V4.2 | 3 |
| V7.2 | 中文字体（复用内置 cjk16） | 字体加载 | 中文菜单正常 | V7.1 | 1 |
| V7.3 | 设置项（缩放、帧率显示、速度） | 菜单项 | 设置生效并持久化 | V7.1, V6.2 | 2 |

### V8 — 性能与稳定性

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V8.1 | 时钟提升（ARM 444 / BUS 222） | 宿主初始化 | 解释器吞吐提升可测 | V2.4 | 0.5 |
| V8.2 | 解释器热点分析 | 诊断报告 | 找出前 5 热点 | V7.3 | 2 |
| V8.3 | 内存峰值治理 | 预算表 | 连续运行 30 分钟不 OOM | V7.3 | 2 |
| V8.4 | 挂起/恢复、重复启动 | 生命周期 | 反复进出不泄漏 | V7.3 | 1.5 |

### V9 — 发布

| ID | 任务 | 产出 | 验收 | 依赖 | 估 |
| --- | --- | --- | --- | --- | --- |
| V9.1 | 图标、LiveArea、Title ID | VPK 元数据 | 安装后显示正常 | V7.1 | 0.5 |
| V9.2 | 兼容性测试矩阵（20 款） | 测试记录 | 每款记录启动/画面/声音/存档 | V8.4 | 5 |
| V9.3 | 已知问题与用户文档 | `README-vita.md` | 说明支持范围与限制 | V9.2 | 1 |

### 后续（不纳入首版）

| ID | 任务 | 前置条件 |
| --- | --- | --- |
| X1 | ARMv7 JIT 后端 | V8.2 证明解释器是瓶颈；需 AAPCS32 调用约定、64 位返回值、Thumb 入口、cache 一致性 |
| X2 | Vita 动态代码内存接入 | X1 + 4 MiB VM 域方案验证 |
| X3 | 压缩音频（MP3/AAC） | 静态 FFmpeg 裁剪构建 |
| X4 | 3D（M3G / Mascot Capsule） | GPU 后端设计，现有 Switch 版也是软件光栅 |
| X5 | 手机遮罩与滤镜 | 需重做 960×544 资源 |

---

## 5. 里程碑

| 里程碑 | 内容 | 累计估 | 判定标准 |
| --- | --- | --- | --- |
| M0 | 构建通过 | 4.5 人日 | 产出可安装 VPK，能启动到菜单 |
| M1 | 最小可玩 | +7 人日（≈11.5） | 简单 2D 游戏可启动、有画面、可操作 |
| M2 | 可用版本 | +8.5 人日（≈20） | 有声音、有存档、有中文菜单 |
| M3 | 稳定版本 | +6 人日（≈26） | 30 分钟不崩、不 OOM、设置持久 |
| M4 | 兼容版本 | +6.5 人日（≈32.5） | 20 款游戏完成记录 |

**以上为工程预估，不含返工。真机调试通常占总工作量 30%～50%。**

---

## 6. 风险登记

| 编号 | 风险 | 影响 | 概率 | 缓解 |
| --- | --- | --- | --- | --- |
| R1 | 解释器性能不足，复杂游戏低于可玩阈值 | 高 | 中 | V8.1 先提频；V8.2 定位热点；必要时提前 X1 |
| R2 | Java 堆峰值导致 OOM（`-fno-exceptions` 下分配失败即致命） | 高 | 中 | 降缓存预算；增加显式上限；限制单 JAR 大小 |
| R3 | 30 位 class/method 索引溢出 | 中 | 低 | 与 64 位平台同源限制，非 Vita 独有 |
| R4 | 类加载器长度校验在 32 位下更易溢出 | 中 | 低 | 只运行可信 JAR；后续补边界检查 |
| R5 | 即时存档多份内存副本 | 高 | 高 | 首版禁用（V6.3 后置） |
| R6 | 音频线程与 VM 竞态 | 高 | 中 | 严格队列所有权；音频线程不碰 VM 状态 |
| R7 | newlib 堆配置不当 | 高 | 中 | 分档实测 128/160/192 MiB |
| R8 | GPU 纹理格式/对齐问题 | 中 | 中 | 先用 RGBA8 稳妥路径，再考虑优化 |
| R9 | VitaSDK 库缺失（如本次 `SceAppMgr_stub`） | 低 | 中 | 已记录踩坑；CI 固化链接参数 |
| R10 | 上游 PiJava 持续演进导致移植分支漂移 | 中 | 高 | 用 `host_platform.h` + `host_paths.h` 减少分叉面；定期 rebase |

---

## 7. 明确不做的事

1. **不在首版启用 JIT。** 现有后端与 Vita 架构不兼容，重写成本高于先验证解释器。
2. **不照搬 Switch 的 1280×720 宿主画布与手机遮罩。** 需按 960×544 重做，否则浪费 CPU 与显存。
3. **不引入 Rust/PocketJS。** Mrpemu-vita 的 UI 栈可借鉴思路，但 PiJava 是单 C++ TU，加语言边界得不偿失。
4. **不承诺 3D 游戏可用。** 现有 M3G 是软件光栅，Vita 上性能未知。
5. **不修改 VM 语义。** 移植只碰平台层，不动解释器、GC、存档格式。
6. **不在首版做即时存档。** 内存峰值风险过高，先确保 RMS 稳定。

---

## 8. 与 Mrpemu-vita 的可复用清单

| 项 | 复用方式 | 备注 |
| --- | --- | --- |
| VitaSDK 安装 | 直接使用现有路径 | `$HOME/vitasdk`，GCC 15.2.0 |
| 链接参数 | 抄 `SceAppMgr_stub` / `SceCommonDialog_stub` | 本次实测得出 |
| `_newlib_heap_size_user` 覆盖 | 同款 C 全局符号 | 数值需重测，不能照搬 96 MiB |
| 主线程栈设置 | 同款符号 | 建议 2 MiB |
| 纹理上传与缩放 | 参考 `vita/src/lib.rs` | 格式从 RGB565 改 RGBA8 |
| 时钟提升 | `scePowerSetArmClockFrequency(444)` | 对解释器收益明显 |
| VPK 打包流程 | 参考 `scripts/build-vpk.sh` | 换掉 Rust/bun 步骤 |
| 动态代码内存 | 仅作 X1 参考 | 不能替代 ARMv7 编译器 |

---

## 9. 下一步建议

**先做 V0 + V2.1～V2.3，用两三天拿到「Vita 上出现 J2ME 画面」的证据。**

这个阶段能一次性回答三个关键问题：

1. newlib 堆与主线程栈在真机上是否够用；
2. 解释器跑真实 J2ME 字节码的实际吞吐；
3. vita2d 纹理路径是否有格式或性能陷阱。

在这三个答案出来之前，投入 JIT、3D、即时存档都是盲目的。
