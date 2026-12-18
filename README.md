# Pi Java Vita — PlayStation Vita J2ME / MIDP 模拟器

<p align="center">
  <img src="assets/icon.png" width="120" alt="Pi Java Vita 图标">
</p>

<p align="center">
  <strong>面向 PlayStation Vita 自制软件环境的原生 C++17 J2ME / MIDP 手机游戏模拟器</strong><br>
  移植自上游项目 <a href="https://github.com/incuryou/PiJava">incuryou/PiJava</a> · 由 <strong>AI 辅助完成移植与运行说明编写</strong>
</p>

---

> [!IMPORTANT]
> **版权与无游戏资源声明**
> - **上游项目仓库**：[https://github.com/incuryou/PiJava](https://github.com/incuryou/PiJava)（原作者：B 站 UP 主 **乔治的蛋**）。
> - **AI 辅助移植说明**：本项目的 PlayStation Vita 原生平台移植适配（包括三核 Cortex-A9 SMP 调度、ARMv7 NEON 软件 3D 光栅加速、异步图标与异步合并式 RMS 持久化、自适应显示缩放及 PS Vita 实体按键图标适配）、自动化测试工作流以及本移植运行说明文档，均**由 AI 辅助完成移植与编写**。
> - **不包含游戏资源本体**：**本代码仓库以及 GitHub Actions 自动构建发布的 `.vpk` 安装包内均不包含任何商业或受版权保护的游戏资源本体（`.jar` / `.jad`）**；文档截图仅作界面与运行效果演示。请自行准备您合法享有使用权的 J2ME 游戏文件。

---

## 真实 UI 与游戏运行截图

以下均为 PS Vita 原生分辨率（`960×544`）下的模拟器真实前端 UI 与 3D 游戏运行画面：

| 主游戏库（九行列表、真实图标与快捷设置） | 3D 游戏运行画面（手柄米白遮罩与帧率显示） |
| :---: | :---: |
| ![主游戏库界面](docs/screenshots/01-game-library.png) | ![3D 游戏运行画面](docs/screenshots/04-ingame-3d.png) |
| **更多设置（显示缩放与每游戏画布尺寸预设）** | **中文拼音首字母 `A-Z / #` 快速定位浮层** |
| ![更多设置面板](docs/screenshots/02-more-settings.png) | ![按首字母定位浮层](docs/screenshots/03-pinyin-index.png) |
| **游戏内即时存档与退出菜单** | **19 键手机键盘与 PS Vita 按键映射编辑器** |
| ![即时存档与退出菜单](docs/screenshots/05-save-menu.png) | ![按键映射编辑器](docs/screenshots/06-keymap-editor.png) |

---

## 核心特性

- **原汁原味高保真 UI 与 PS Vita 按键图标精灵**
  - 完整继承上游 `1280×720` 白红视觉体系并等比适配至 PS Vita `960×540`（上下各留 2 px 安全边），内嵌 15 枚抗锯齿 PS Vita 按键图标精灵（`× / ○ / □ / △`、`L / R`、`START / SELECT`、双摇杆、十字键与背触四象限）。
  - 内置 **6 款手机/手柄遮罩皮肤**（含无边框模式）与 **6 种画面滤镜**（`原画`、`Bilinear`、`Scale2x`、`LCD`、`CRT`、`ScanlinesDX`）。
- **自适应显示缩放与多分辨率画布支持**
  - **显示缩放**（`更多设置 → 显示缩放`，默认 **`等比适应居中`**）：支持在 `等比适应居中`（保持原始宽高比最大化居中显示、零拉伸零裁切，完美适配 `208×208` / `176×208` / `128×160` 等非 `3:4` 游戏）、`拉伸铺满`、`整数倍居中` 三档间实时切换。
  - **每游戏画布尺寸预设**：无需连接电脑手写配置文件，直接在 `更多设置 → 画布尺寸` 一键切换 `自动 / 240x320 / 208x208 / 176x208 / 176x220 / 128x160 / 128x128 / 320x240 / 360x360`，并支持自动识别文件名中的 `(208x208)` 等显式分辨率标签。
- **PS Vita 三核 Cortex-A9 SMP + ARMv7 NEON 深度性能优化**
  - **软件 3D 加速（JSR-184 M3G & MascotCapsule Micro3D v3）**：内置完整 337 个引导类库；M3G 采用 `QueueBatch` 渲染队列整帧三核 8 行条带并行光栅化、ARMv7 NEON 4 像素透视/混合/光照内核、512 槽局部 AABB 8 角点视锥预裁剪及零堆分配原生 `Object3D.animate` / `SkinnedMesh` / `Group.pick`；Micro3D v3 配备 SHA-256 校验的全新原生 C++/NEON/三核分带后端（完整覆盖 8 种仿射着色器 × 4 种混合模式与顶点光照排序）。
  - **GXM 3 槽环形纹理、2D NEON 光栅与并行 GC（`P7GC`）**：双缓冲 60 Hz 交换链稳态零 GPU 栅栏等待并消除未缓存 CDRAM 回读；`PagedStore` 分页堆存储与 `16 KiB` L1I 友好解释器内核搭配 TTAS/三核并行标记清扫 GC；2D Blitter、字形缓存、6 种显示滤镜查表与 `ScanlinesDX` 三核 NEON 全面向量化。
  - **独立线程音频、开箱即用 SoundFont 2 (`.sf2`) 真实采样音源与异步 I/O 消峰**：独立 `PiJavaAudioOut` 无锁环形音频线程负责音频合成输出；随包内置开源 General MIDI 采样音色库 **`TimGM6mb.sf2`**（`app0:soundfont/gm.sf2`）与原生 SF2 2.01 引擎（支持指数分贝 AHDSR、调制包络动态低通滤波、力度亮度、颤音 LFO、`CC 91` 立体声混响与 `exclusiveClass` 止音组），支持放入 `ux0:data/PiJava/soundfont.sf2` 自定义替换，并配备 128 乐器 FM 备用合成器与 PCM 8/16/24-bit、IMA-ADPCM、MS-ADPCM、A-law、μ-law WAV 原生解码；后台 `PiJavaIconWorker` 与 `PiJavaRmsWorker` 异步落盘消除长帧卡顿。
- **即时存档、数值修改、多入口选择与纯应用内检索**
  - 支持带 SHA-256 完整性校验的 **`J2S5` / `J2S6` 即时存档**（游戏库按 `□` 直接恢复进度）、**跨章节游戏 RMS 存档继承**（按 `△`）、游戏内 **「修改数值」（Game Data Editor）**、**多 MIDlet 入口选择器**、硬件 **0°/90°/180°/270° 旋转** 与每游戏独立三槽按键映射。
  - 纯应用内渲染中文拼音首字母 **`A-Z / #` 快速定位** 与 **游戏收藏夹**，不依赖系统原生输入法对话框，兼顾稳定性与千款游戏库秒级检索。

---

## 安装与运行说明

### 1. 安装 VPK 与数据目录配置

1. 在已解锁支持自制软件的 PS Vita 上，前往本仓库 GitHub [**Releases**](https://github.com/KoWming/PiJava-Vita/releases) 页面下载最新发布的 `PiJava-Vita-v*.vpk` 安装包（覆盖升级旧版本前，建议先备份 `ux0:data/PiJava/`）。
2. 使用 **VitaShell** 安装 `.vpk` 文件。
3. **配置 `data` 数据目录**：
   - **data 下载链接**：[https://pan.quark.cn/s/3c579897179c?pwd=c213](https://pan.quark.cn/s/3c579897179c?pwd=c213)（提取码：`c213`）
   - 下载后将 **`data.zip`** 数据文件解压至 **`ux0:`** 下覆盖 **`/data`** 目录即可。
   - 如需自行添加其他合法享有使用权的 J2ME 游戏 `.jar` 文件（及可选同名 `.jad`），将其放入 `ux0:data/PiJava/games/` 目录即可。
4. 从 LiveArea 气泡启动 **Pi Java Vita**（Title ID：`PJAV00001`），启动应用（或从游戏退回主列表）时会自动扫描 `ux0:data/PiJava/games/` 目录。

### 2. PS Vita 运行时数据目录结构

```text
ux0:data/PiJava/
├── games/          # 用户自行放入的 J2ME 游戏 (.jar / 同名 .jad / 自动生成的 .screen)
├── rms/            # 按游戏 SHA-256 身份隔离的手机游戏内存档 (RecordStore) 与备份
├── state/          # J2S5 即时存档快照 (.sav)
├── favorites.cfg   # 收藏游戏列表
├── icons.cache     # 游戏库 40×40 图标与无图标负项持久化二进制缓存
├── playtime.cfg    # 累计游玩时长与最近游玩时间戳记录
├── menu.cfg        # 遮罩、滤镜、显示缩放、帧数开关与列表排序配置
├── speed.cfg       # 按游戏保存的目标帧率档位 (原生 / 30 / 60)
├── keymap.cfg      # 全局与单游戏独立三槽按键映射配置
├── soundfont.sf2   # （可选）用户自定义 GM SoundFont 2 音色库，存在时优先覆盖内置 TimGM6mb（<=32 MiB）
└── logs/           # 运行诊断日志 (j2me-vm.log)
```

### 3. PS Vita 按键与触屏操作说明

#### 游戏库主界面操作

| PS Vita 输入 | 功能说明 |
| :--- | :--- |
| **十字键 / 左摇杆** | 上下选择游戏；左右切换「游戏列表」与「右侧快捷设置栏」焦点 |
| **L / R 肩键** | 按 9 行整页快速上翻页 / 下翻页（支持长按连翻） |
| **×（交叉键）** | 冷启动当前选中的游戏；在右侧设置栏中确认切换当前选项 |
| **□（方块键）** | 直接读取并继续当前选中游戏的 `J2S5` 即时存档 |
| **△（三角键）** | 打开跨章节 RMS 存档继承面板 |
| **右摇杆** | **上**：打开 `A-Z / #` 首字母定位 · **下**：收藏/取消收藏 · **左**：收藏列表 · **右**：全部游戏 |
| **○（圆圈键）** | 在首字母筛选生效时一键清除筛选返回全部游戏；在弹窗中返回/取消 |
| **前触摸屏** | 直接点击顶部胶囊按钮（`按首字母定位`、`收藏游戏`、`＋ 更多设置`）、列表项与底部按钮，支持上下滑动列表 |
| **START + SELECT** | 安全刷盘并退出模拟器应用 |

#### 游戏运行中默认按键映射

> 可在游戏运行中随时按 **`START`** 呼出「存档与退出 / 修改按键映射」双页菜单，为全局或当前游戏自定义任意 19 个手机按键的三槽绑定，按 `SELECT` 保存映射。

| PS Vita 输入 | 默认对应手机按键 |
| :--- | :--- |
| **左摇杆** | 手机导航方向键（`UP / DOWN / LEFT / RIGHT` 动作键） |
| **十字键 / 右摇杆** | 数字方向键 `2`（上）/ `8`（下）/ `4`（左）/ `6`（右） |
| **×（交叉键）** | 确认键 / `FIRE` |
| **□（方块键）** | 左软键（`Left Softkey`） |
| **○（圆圈键）** | 右软键（`Right Softkey`） |
| **△（三角键）** | 数字键 `5` |
| **L / R 肩键** | 数字键 `1` / 数字键 `3` |
| **SELECT** | `*` 键 |
| **START** | 打开模拟器「存档与退出 / 修改按键映射」菜单 |
| **前触摸屏** | 点击/拖动屏幕中央游戏画面触发触屏手机事件；点击两侧皮肤虚拟按键触发对应手机按键 |
| **后触摸板四角** | 左上=`7`、右上=`9`、左下=`#`、右下=`0`（为防双手握持误触默认关闭，可在自定义映射中绑定或在 `ux0:data/PiJava/` 创建空文件 `rear-touch.enable` 开启） |

---

## 仓库目录结构

```text
.
├── .github/workflows/   # GitHub Actions 自动构建发布 VPK 与宿主回归测试工作流
├── assets/              # 应用图标、手机/手柄皮肤源资源与 PS Vita LiveArea 气泡素材
├── docs/screenshots/    # 模拟器前端界面与游戏运行真实 UI 截图 (960×544)
├── java/                # 内置开源 J2ME / MIDP / Nokia UI / M3G / Micro3D v3 运行库源码
├── licenses/            # 随包分发的各开源组件许可证文本与来源清单
├── romfs/               # 打包进 VPK app0: 的引导类库 (337 classes)、开源字体、6 款皮肤与内置 TimGM6mb GM 音色库
├── shaders/             # 上游 Switch 端离线滤镜着色器源码
├── src/                 # C++17 核心虚拟机、M3G/Micro3D 原生加速引擎与 PS Vita 原生宿主 (src/vita/)
├── third_party/         # Unifont、文泉驿点阵字体与 UI 开源字体来源及许可证
├── tools/               # 跨平台构建 (build.py)、VPK 打包校验 (vita_pack.py / vita_verify.py) 与回归测试
├── VERSION              # 当前发布版本号（更新提交或推送 v* Tag 自动触发构建发布对应版本 VPK）
├── LICENSE              # 项目主许可证 (GPL-3.0-or-later)
├── NOTICE.md            # 版权、商标与无商业游戏分发声明
├── THIRD_PARTY.md       # 第三方代码、字体与美术资源逐项溯源表
└── PORTLOG.md           # PS Vita 移植版本演进记录
```

---

## 从源码构建与自动化发布

### 1. 本地编译 PS Vita VPK

准备 Python 3.10+ 与已安装 `libvita2d` 的官方 [VitaSDK](https://vitasdk.org/) 工具链：

```bash
# 1. 安装 VitaSDK 与 libvita2d（如尚未安装）
git clone https://github.com/vitasdk/vdpm /tmp/vdpm
VITASDK=/usr/local/vitasdk INSTALLDIR=/usr/local/vitasdk /tmp/vdpm/bootstrap-vitasdk.sh
export VITASDK=/usr/local/vitasdk
export PATH="$VITASDK/bin:$PATH"
vdpm install libvita2d

# 2. 工具链与生产资源预检
python3 -B tools/build.py --vita --vita-preflight

# 3. 编译并打包 VPK（默认读取根目录 VERSION 文件，生成 build/PiJava-Vita-v0.89.vpk）
python3 -B tools/build.py --vita --frozen-java

# 4. 也可以显式指定发布版本号构建（若重新编译 java/ 源码可去掉 --frozen-java，需安装 JDK 8+）
python3 -B tools/build.py --vita --vita-release-version v0.89

# 5. 校验生成的 VPK 包结构、ELF 段安全余量与许可证完整性
python3 -B tools/vita_verify.py build/PiJava-Vita-v0.89.vpk --title-id PJAV00001
```

版本演进与历史优化明细请参阅根目录 [PORTLOG.md](PORTLOG.md)。

### 2. GitHub Actions 自动构建与发布最新 VPK

本仓库已配置 [`.github/workflows/vita-release.yml`](.github/workflows/vita-release.yml) 自动化发布流水线：

- **自动触发方式（任选其一）**：
  1. **版本文件更新提交**：修改根目录 [`VERSION`](VERSION) 文件中的版本号（例如由 `v0.88` 更新为 `v0.89`）并推送到 `main` 或 `master` 分支，工作流检测到该版本尚未发布 Release 时，会自动构建、校验并创建对应版本的最新 GitHub Release；
  2. **推送 Git 版本标签**：直接推送 `v*` 标签（例如 `git tag v0.89 && git push --tags`），工作流自动以该标签版本号构建并发布 GitHub Release；
  3. **手动触发**：在 GitHub Actions 页面选择 `Build and Release PS Vita VPK` 点击 `Run workflow`。
- **带版本号的安装包命名与安全门禁**：
  - 自动产出的安装包文件名固定包含发布版本号：**`PiJava-Vita-<版本号>.vpk`**（附带同名 `.vpk.sha256` 校验文件），同时自动将版本号同步写入 `sce_sys/param.sfo` 的 `APP_VER`。
  - 工作流内置构建前与打包后双重审计：一旦仓库或 `.vpk` 内检出任何 `.jar` / `.jad` 游戏文件即刻阻断构建，确保公开仓库与发布产物纯净合规。

---

## 致谢与开源协议

- **上游项目**：[incuryou/PiJava](https://github.com/incuryou/PiJava) —— 感谢原作者 **乔治的蛋** 开源 C++17 J2ME 虚拟机、UI 设计与渲染管线。
- **相关开源致谢**：
  - [TASEmulators/freej2me-plus](https://github.com/TASEmulators/freej2me-plus)（JSR-184 M3G Java 类库基础，GPL-3.0-or-later）
  - [nikita36078/MascotME](https://github.com/nikita36078/MascotME)（MascotCapsule Micro3D v3 类库基础，MIT License）
  - [KiddRwxSsj/j2vita](https://github.com/KiddRwxSsj/j2vita)（PS Vita 原生工程组织与 SELF/VPK 打包流程参考，未复制其代码或资源）
  - [VitaSDK](https://vitasdk.org/) 与 `libvita2d` 社区维护者，以及 `stb_image`、`stb_truetype`、`zlib/puff`、`DejaVu Sans`、`Droid Sans Fallback`、`Unifont`、`文泉驿点阵宋体` 等开源项目贡献者。
- **AI 辅助声明**：本 PS Vita 移植版代码适配、性能优化、CI 工作流与移植运行文档由 AI 辅助开发整理；模拟器无法保证所有商业 J2ME 游戏 100% 兼容或满帧运行，且暂不支持 MP3/AAC 等 FFmpeg 压缩音频解码（支持 MIDI / WAV）。
- **开源许可证**：项目自有代码遵循 [**GPL-3.0-or-later**](LICENSE) 协议；各第三方源码、字体与资源保留其原始许可证与署名，详见 [NOTICE.md](NOTICE.md) 与 [THIRD_PARTY.md](THIRD_PARTY.md)。
