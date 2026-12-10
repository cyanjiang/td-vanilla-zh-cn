# TD 简体中文汉化（DLL 注入真修）

![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)
![Version](https://img.shields.io/badge/version-v0.2.0-brightgreen.svg)

本项目是《命令与征服：泰伯利亚之日》（Command & Conquer: Tiberian Dawn，C&C95，Westwood Studios 1995）的**简体中文运行时汉化**。

汉化对象是开源项目 [Vanilla-Conquer](https://github.com/TheAssemblyArmada/Vanilla-Conquer) 构建的 `vanillatd.exe`（上游基准 commit `9103a8e5`，vanilla 分支）。启动器在**不改盘上任何游戏文件**的前提下，把整个游戏界面变成中文：主菜单、任务列表、简报、选项、按钮、侧边栏、任务选择地图的简介，以及战役结算的统计面板。

> 本项目不含任何游戏数据。你需要自行准备《命令与征服》的游戏数据，推荐 EA 官方免费放出的 **Gold CD 版**（GDI / NOD ISO），具体见上游 Vanilla-Conquer 的说明。

---

## 目录

- [汉化效果预览](#汉化效果预览)
- [为什么是注入，而且是真修](#为什么是注入而且是真修)
- [功能状态](#功能状态)
- [快速开始](#快速开始)
- [启动器与配置](#启动器与配置)
- [译文表可以单独改](#译文表可以单独改)
- [技术原理](#技术原理)
- [从源码构建](#从源码构建)
- [项目结构](#项目结构)
- [版本历史](#版本历史)
- [已知限制](#已知限制)
- [参考与致谢](#参考与致谢)
- [法律声明](#法律声明)

---

## 汉化效果预览

|                                             |                                                 |
| ------------------------------------------- | ----------------------------------------------- |
| ![主菜单](docs/screenshots/01-mainmenu-zh.png) | ![任务列表](docs/screenshots/02-missionlist-zh.png) |
| ![过场字幕](docs/screenshots/03-fmv-subtitle-zh.png) | ![过场字幕配色](docs/screenshots/05-fmv-colorfix-zh.png) |

*截图取自真实游戏画面。底层游戏美术归其权利人所有，这里只展示汉化层。*

---

## 为什么是注入，而且是真修

《泰伯利亚之日》是一次性编译的老程序，界面文字被写死在 exe 和 MIX 资源里，字体表只有 255 个单字节字形——装不下汉字。社区里常见的做法是盖一层半透明窗口把中文"贴"上去，但那样文字和按钮是两张皮：鼠标热区、按钮按下效果、字体颜色、字幕动画全都对不上，看着就假。

这里走的是另一条路：**用一个启动器把汉化 DLL 注入游戏进程，在游戏内部改写它自己的绘制逻辑。**

- 游戏以挂起状态启动，启动器通过远程线程调用 `LoadLibraryW` 把 DLL 加载进去；
- DLL 挂钩文本提取、字体绘制、按钮绘制、字幕打字机、统计面板等 18 个关键函数；
- 当游戏请求一段英文时，DLL 换成中文；当游戏要画字符时，DLL 用它自己的 CKF 点阵字库按 Unicode 码点取字模。

结果就是中文直接长在游戏原本的按钮、菜单和字幕位置上：按钮还是那个按钮，按下效果和原版一模一样；字幕还是一个字一个字打出来；结算面板的对齐和配色也跟着中文宽度重新排过。**没有任何覆盖层，没有改写一个字节的游戏文件，关闭启动器就是原版英文游戏。**

### 贯穿项目的四条硬性约束

1. **不改上游源码** —— 不 fork、不重编主程序；
2. **不改磁盘上的游戏文件** —— `vanillatd.exe` 与各 MIX 包保持原样；
3. **不写死 RVA** —— hook 地址通过内置 profile / 外部 profile / 唯一签名扫描三级定位；
4. **兼容 MSVC 与 GCC 两种编译器** —— 两种 `vanillatd.exe` 的汉化表现必须一致。

---

## 功能状态

| 功能 | 状态 |
| --- | --- |
| 主菜单、任务选择、阵营选择 | 已汉化，按钮与字体为真修，阵营名称颜色与英文版一致 |
| 任务简报 | 已汉化，按字符边界换行，不截断、不挤压 |
| 任务选择地图：地区简介 | 已汉化，打字机、擦除遍、调色板逐项对齐 |
| 选项页 | 已汉化，修正中英混排时的文字重叠 |
| 侧边栏三按钮（维修 / 出售 / 地图） | 已汉化，图标与中文标签分别绘制，MSVC/GCC 按下态一致 |
| 消息框 / 确认框 | 已汉化，短中文按字符宽度计算，不再出现超大对话框 |
| 战役结算 / 统计面板 | 已汉化，千分位、颜色、对齐、多次读档状态已修复 |
| 过场动画字幕 | 在 VQA 320×200 帧缓冲内、缩放之前绘制；单文件 SRT 按真实语音时间对齐，译文持续补全中 |
| 游戏中单位 / 建筑名称 | 依赖游戏原有文本路径，随界面一并汉化 |
| 多人游戏 | 未专门测试；汉化层对联网流程不敏感，但不在承诺范围内 |

已验证环境：Vanilla-Conquer 的 `vanillatd.exe`，游戏数据 profile ts=`0x6afd74be`、img=`0x19a000`，Windows 11；MSVC 与 GCC 两种构建均已手工实测。

> 上游 Vanilla-Conquer 明确说明：Tiberian Dawn 用最终免费 Gold CD 版即可；Remastered Collection、The Ultimate Collection、The First Decade 的游戏数据**不受支持**，非官方再打包版本同样不受支持。遇到数据相关的异常（贴图消失、特定单位崩溃），请先换用 Gold CD 数据复测。

---

## 快速开始

你需要：

- 《命令与征服》游戏数据，推荐最终免费 **Gold CD 版**（见上游 Vanilla-Conquer 说明；Remastered / Ultimate / First Decade 等版本不受上游支持）；
- Vanilla-Conquer 的 `vanillatd.exe`，以及 Windows 下配套的 `SDL2.dll`、`OpenAL32.dll`，放进游戏目录；
- 本项目的汉化文件。从 [Releases](https://github.com/cyanjiang/td-vanilla-zh-cn/releases) 下载 `td-vanilla-zh-cn-v0.2.0-bin.zip`；若从源码构建，则使用 `launcher/td_launcher.exe` 与 `assets/zh-cn/`。

然后：

1. 把 `td_launcher.exe` 放到 `vanillatd.exe` 所在目录。
2. 放好语言包：
   - **二进制包**：把包内 `i18n` 目录整个复制到游戏目录，得到 `<游戏目录>\i18n\zh-cn\`；
   - **源码构建**：把 `assets/zh-cn/` 复制到 `<游戏目录>\i18n\zh-cn\`。

   目录里应有 `zh-cn.tsv` 和 `fnt8.ckf` 到 `fnt20.ckf`；过场字幕在独立的 `subtitles/fmv_zh-cn.srt`（可选）。
3. 双击 `td_launcher.exe`。启动器会扫描 `<游戏目录>\i18n\` 下所有带 `fnt*.ckf` 的子目录列在语言下拉框，默认选 `zh-cn`；确认游戏目录后点启动。
4. 启动器把内嵌 DLL 释放到游戏目录，以挂起状态启动 `vanillatd.exe`，注入 DLL 后恢复运行；后台线程在游戏退出后删除临时 DLL。二进制包根目录另附的 `vc_i18n_inject.dll` **仅供校验**，不需要手动复制——启动器用的是自己内嵌的那份。

第一次启动若 Windows 弹出 SmartScreen 提示，选择 *更多信息* → *仍要运行*。

---

## 启动器与配置

启动器界面分为三组：**游戏与语言**、**字库**、**运行选项**。运行选项用复选框操作，配置保存在启动器同目录的 `td_launcher.ini`，**不再读取注册表**。

| ini 键 | 作用 |
| --- | --- |
| `GameDir` | 上次使用的游戏目录 |
| `Language` / `GameLang` | 界面语言 / 选中语言包 |
| `Trace` | 写诊断日志 `vc_fmv_trace.jsonl`（排障用，平时建议 0） |
| `FmvOutline` | 过场字幕描边 |
| `FontGen` | 字库补充策略：`auto` 每次启动检查补字（默认）/ `force` 强制重扫 / `off` 关闭。界面勾选为 `auto`，取消为 `off`，手填的 `force` 不会被界面覆盖 |
| `FontUiChoice` / `FontTtf` | 界面「字库字体」下拉的选择，以及渲染字形用的 TTF/TTF 路径（可多个，分号分隔） |

游戏目录里 `td_launcher.ini` 的完整示例：

```ini
[Launcher]
GameDir=D:\Games\RTS\WestWood\C&C95
Language=0
GameLang=zh-cn
Trace=0
FmvOutline=0
FontGen=off
FontUiChoice=SimSun (宋体)
FontTtf=C:\Windows\Fonts\simsun.ttc
```

历史开关 `SaveAny`、`NoBtnFix`、`放弃 / 取消 / 重新开始` 按钮修复等已随 v0.2.0 全部移除。

---

## 译文表可以单独改

游戏里的译文来自 `<游戏目录>\i18n\zh-cn\zh-cn.tsv`。这是一张 TSV，每行 `key<TAB>译文`：

- 数字 key 对应游戏内部的 `TXT_` 编号（如 `34`、`594`）；
- 英文 key 对应游戏里直接写死的原文（如 `BROTHERHOOD OF NOD`、`NOD BUGGY`）。

两套 key 指向同一个概念时，译法保持一致（比如 `NOD 兄弟会`、`NOD 战线推进`、`NOD：`）。改完保存、重启游戏即可生效——**不需要重新编译 DLL，也不需要重新构建启动器**。

过场字幕**彻底独立于字串表**，单独放在 `<游戏目录>\i18n\zh-cn\subtitles\fmv_zh-cn.srt`——一个标准 SRT 文件保存全部影片的中文翻译，用 `NOTE movie=xxx` 行分隔影片：

```srt
NOTE movie=gdi1

1
00:00:00,000 --> 00:00:03,000
你收到了吗？

2
00:00:03,000 --> 00:00:05,867
很好。我知道你需要

NOTE movie=nod1

3
00:00:01,200 --> 00:00:04,000
……

```

时间戳是**真实语音时间**（从音轨转写得到），不是帧号；运行时把 VQA 回调的帧号按 15 fps 换算成秒去匹配字幕，并加了半帧容差对齐边界。影片名不在这张表里的、或没有条目的，保持原样不显示字幕；文件缺失时过场动画照常播放。改完保存、重启游戏即生效，**无需重编译**。

这是字幕的**唯一数据源**：不再有 `fmv_zh-cn.tsv`。可以用任意 SRT 编辑器（Aegisub 等）直接改时间轴和译文；序号只是标准 SRT 的块编号，DLL 忽略它。`NOTE movie=` 后接 VQA 文件名去扩展名、转小写。

> 翻译时注意：部分地图字幕在游戏里是定长缓冲区，译文长度受原文字节数限制；某些 typer 路径会吞掉全角括号里的 ASCII，因此 `(OLD)` 一类应保留半角括号。

### 过场动画字幕是怎么来的

原版 VQA 视频里**没有字幕轨**（`CAP0` / `EVA0` 块在 Vanilla-Conquer 里仍未实现，`CONQUER.INI` 的 `Subtitles=0` 只是遗留开关）。本项目新增了一套：hook `Play_Movie` 拿到片名，hook `VQ_Call_Back` 在游戏解码出的 320×200 帧缓冲里直接画中文，位置在 2× 插值放大之前——和游戏自己的画面是同一张图，不是外部窗口，也不是覆盖层。

时间轴来自音轨：本地语音转写得到带时间戳的 SRT，中文译文的时间戳直接沿用语音时间。颜色用固定索引（亮黄正文、黑描边、八邻域加粗）以适配不同影片各自的调色板，不读取运行时可能失效的调色板指针。目前有对白的影片已筛出 57 部、874 条字幕，中文译文持续补全。

---

## 技术原理

### 运行链路

```
td_launcher.exe（内嵌 DLL 于 RCDATA#101）
   │
   ├─ 扫描游戏目录，AdaptExe 自动定位 hook 点 → 写外部 profile
   ├─ 把 DLL 释放到游戏目录（临时文件）
   ├─ 以 CREATE_SUSPENDED 启动 vanillatd.exe
   ├─ 远程线程 LoadLibraryW 注入 DLL
   └─ 恢复主线程；后台线程等游戏退出后删除临时 DLL
          │
          ▼
   vc_i18n_inject.dll
   ├─ 读 profile，装 18 个 inline hook（detour）
   ├─ Extract_String / 文本提取 → 查 zh-cn.tsv 换中文
   ├─ 字体绘制 hook → CKF 点阵字库按 Unicode 码点取字模
   ├─ 按钮 / 侧边栏 / 消息框 / 简报 / 统计面板 → 逐项真修
   └─ Play_Movie + VQ_Call_Back → 在 320×200 帧缓冲内画中文字幕
                                   （帧号÷15fps→秒，匹配 SRT 真实语音时间）
```

### Hook 地址四级定位

| 优先级 | 机制 | 说明 |
| --- | --- | --- |
| 1 | 内置 profile | 针对已验证的 MSVC 构建（ts=`0x6afd74be` / img=`0x19a000`） |
| 2 | 外部 profile 文件 | `vc_hooks_<ts>_<img>.txt`，启动器每次启动重扫覆盖 |
| 3 | 唯一签名扫描 | 24 字节 prolog 签名，要求 `.text` 中唯一命中 |
| 4 | 编译器无关定位器 | GCC 下 MSVC prolog 全不匹配，靠源码常量 / 调用图定位（`LocateBuildFrameUniversal`、`LocateHiresRetrieveUniversal`、`LocateExtractStringUniversal` 等） |

签名找不到时只关闭依赖硬编码地址的地图字幕真修，基础 hook 继续工作，**绝不往猜测地址写东西**。

### 关键实现要点

- **字库**：自绘点阵 CKF，不占用原版 255 字形表；按 Unicode 码点取字模，ASCII 仍走原版字体，观感一致。缺字可在启动时按 `FontGen` 策略自动补入。
- **简报排版**：hook `Format_Window_String` 入口，用整数定点计算换行宽度；不在函数中间落点，避免 `movaps` 栈对齐与破坏 `rsp` 两类崩溃。短中文 UTF-8 字节按每字节 7px 计入宽度，避免对话框被算得过大。
- **打字流**：`TyperStream` 维护 `pendingGlyph` / `halo` 与本行调色板快照（`xlat[16]` + `xlatValid`），补刷走 `DrawDeferredGlyph` 恢复本行调色板，修正跨屏幕 / 读档后的卡死与串色。
- **侧边栏按钮**：GCC 构建用 `LocateBuildFrameUniversal` 定位 `Build_Frame`，保留贴图与按下态；阵营颜色只在真实调色板通道更新快照，避免误抓描白边 ramp 导致三行全白。
- **代码规模**：v0.2.0 经三轮审计与隔离副本实删验证，移除 615 行死代码，hook 数 19 → 18，DLL 体积 192,512 → 187,904 字节。

### 存档说明

跨编译器存档**不互通**，这是上游行为：MSVC 与 GCC 的 `SAVEGAME_VERSION` 分别为 `0x010038b7` / `0x0100384f`，且源码多处 `file.Read(this, sizeof(*this))` 直接读写结构体。本项目曾尝试打通，结果 GCC 加载 MSVC 存档触发 `idiv` 崩溃，已彻底回滚——请用同一编译器的 `vanillatd.exe` 读写存档。

---

## 从源码构建

构建脚本是 Windows 批处理，使用 MSVC 与 CMake/Ninja。脚本顶部把 Visual Studio、Windows SDK、CMake 和 Ninja 的路径写成本机安装位置；换机器时按实际路径修改这些变量。当前验证过的工具链是 **MSVC 14.52.37025** + Windows SDK `10.0.26100.0`。

```bat
build.bat                    :: 编译注入 DLL，输出 build\vc_i18n_inject.dll
launcher\build_launcher.bat  :: 把 DLL 嵌入资源，生成 launcher\td_launcher.exe
```

改过 DLL 源码后两个脚本都要跑——启动器内嵌的是**构建时**的 DLL 字节，只重编 DLL 不会更新启动器。

`tools/verify_deploy.py` 用来校验部署结果：检查各文件 SHA-256、启动器内嵌 DLL 是否与当前 DLL 一致、译文表关键条目。全部通过时输出 `VERIFY_OK`。脚本顶部的 `GAME` 常量写死了本机游戏路径，换机器也要改。

> 测试纪律：需要测试时先通知，由人手工进行；不要用脚本自动启动游戏、模拟按键点击、自动导航菜单或自动截图判断结果。

---

## 项目结构

```
cnc95-i18n/
├── README.md                   本文档
├── LICENSES.txt / GPLv3_EA_ADDITIONAL_TERMS.txt
├── build.bat                   注入 DLL 构建入口
├── assets/zh-cn/               发布用语言包（TSV + CKF 字库）
├── assets/fmv/fmv_zh-cn.srt    单文件过场字幕（标准 SRT + NOTE movie= 分段）
├── i18n_inject/                注入 DLL 源码
│   ├── dllmain.cpp             主逻辑：hook 安装与各功能实现
│   ├── symbols.cpp/.h          函数符号与地址定位
│   ├── td_signatures.h         prolog 签名表（9 项）
│   ├── hook.cpp/.h             inline hook detour 实现
│   ├── injector.cpp            远程线程注入
│   └── engine/                 CKF 字库、SHP 贴图文字、绘制工具
├── launcher/                   启动器源码
│   ├── td_launcher.cpp         GUI、ini 开关、资源释放
│   ├── universal.cpp/.h        编译器无关定位器
│   └── td_launcher.rc/.ico     资源与图标
├── docs/screenshots/           汉化效果截图
└── tools/                      校验与一次性诊断脚本
```

---

## 版本历史

### 字幕系统改造（当前工作树）

- **彻底独立**：过场字幕从字串表目录移出，改为单文件 `subtitles/fmv_zh-cn.srt`，标准 SRT 语法 + `NOTE movie=xxx` 分段；删除 `fmv_zh-cn.tsv`，SRT 成为字幕的唯一数据源。
- **真实语音时间对齐**：时间戳直接沿用音轨转写的 SRT 时间（`HH:MM:SS,mmm`）；运行时把 VQ 帧号按 15 fps 换算成秒匹配，并加半帧容差（实测 874 条边界误差 ≤ 0.0333 s，修正后 874/874 命中、译文零差异）。
- 配套更新 `verify_deploy.py` 校验新格式、`.gitignore` 为 SRT 加白名单。

### v0.2.0

对应 commit `81a4233`。在 v0.1.0 基础上的清理与一致性发布：

- **死代码清理**：移除失效的 FMV 调色板采样链、`RebakeButton` / `LcwEncodeLiteral`、空转的 `CcDrawShape` hook（含贴纸叠加链）、`GameSymbols::LogicPage` 与 `tdMapLayoutValid` 死字段；保留 GCC 回退路径与按钮汉化所需函数。
- **MSVC / GCC 一致性**：签名索引 11 → 9 重映射（`td_signatures.h` / `symbols.cpp` / `universal.cpp` / `probe_compare`）；GCC 侧边栏三按钮贴图与按下态、阵营选择颜色与 MSVC 对齐。
- **启动器改版**：复选框界面、开关仅从 `td_launcher.ini` 读取（移除注册表回退）、TD 亮绿主题图标与横幅。
- **修复**：短中文 UTF-8 按字节计算宽度导致确认框过大（放弃任务框约 820px → 约 471px）；字库缺字补入；`zh-cn.tsv` id 692 `(OLD)` 改用半角避免 CJK typer 吞 ASCII。
- **构建**：修正编译器路径 14.51 → 14.52，统一从 `build_fmt` 构建。

验证：隔离副本 DLL / launcher / probe 三项编译全通过；人工实测 FMV 字幕、侧边栏三按钮按下态、阵营颜色、简报、确认框尺寸、双版本一致性均正常。

二进制 SHA-256：

| 文件 | SHA-256 |
| --- | --- |
| `td_launcher.exe`（v0.2.0 发布版） | `87CF35F56C6459CC18959310B50A71EFCF9E70D8174CA8449269B81D7DAE2005` |
| `vc_i18n_inject.dll`（v0.2.0 发布版） | `5E19949CF4C3BF818020BE8F14CCF783B7411185C75D4496E58E1CB95452C554` |

> 注意：当前工作树包含上文字幕改造，二进制哈希已更新为 `td_launcher.exe` = `1337AB54…`、`vc_i18n_inject.dll` = `6391A737…`；此处表格记录的是 v0.2.0 Release 的发布版哈希。

### v0.1.0

首个公开版本：打通 FMV 字幕、字库 / GUI、简报排版；修复 NOD2 挂起、MSVC / GCC 崩溃；发布二进制包与源码包。

---

## 已知限制

1. **字体授权**：仓库里的 CKF 字库由 SimHei / SimSun 字形生成，微软字体不可再分发。若要正式公开发布构建包，请换成有可再分发授权的字体（如 SIL OFL 字体）重新生成 CKF。这是当前最实质的合规风险。
2. **过场字幕覆盖度**：57 部有对白影片、874 条字幕已收入单文件 SRT，中文译文仍在补全（目前覆盖开场与泰伯利亚介绍等主干）；时间轴来自语音转写，个别行可能有零点几秒偏差。
3. **等长替换约束**：部分地图字幕是定长缓冲区，译文长度受原文字节数限制。
4. **多人游戏**：未专门测试，不在承诺范围内。
5. **读档时序**：已修复多次读档后的字幕与结算状态，但自动化脚本无法精确复现所有时序，以真人复核为准。
6. **其他 exe 版本**：内置 profile 只针对已验证的 Vanilla-Conquer 构建；换编译器或版本时走签名扫描，差异过大则地图字幕真修自动关闭，基础汉化仍可用。
7. **存档不互通**：见上文「存档说明」，MSVC 与 GCC 构建的存档互不兼容。

---

## 参考与致谢

汉化路线（运行时加载、原文查表替换、自绘点阵中文字库）参考了 [`ChenKe404/SUN_I18N`](https://github.com/ChenKe404/SUN_I18N)——针对《命令与征服：泰伯利亚之日》2.03 的国际化补丁。它验证了老引擎单字节码表、定长字符串和贴图文字这一整套问题的解法，是本项目最重要的架构参考。SUN_I18N 绑定 TS 2.03 二进制、无法直接移植；本项目是在 Vanilla-Conquer 上的独立实现，没有复制其代码。CKF 字体格式参考了 ChenKe404 的 ckfont / cktext。

引擎底座是 [`TheAssemblyArmada/Vanilla-Conquer`](https://github.com/TheAssemblyArmada/Vanilla-Conquer)。术语译名参考了社区通行译法。

---

## 法律声明

本项目为**非官方社区作品**，与 Electronic Arts、Westwood Studios 无隶属或背书关系。《命令与征服》及其内容归权利人所有；本项目不包含任何游戏原始 exe 或资源文件，只支持用户自行提供的游戏数据。

上游 Vanilla-Conquer 采用 GNU GPL v3 与 Electronic Arts 依据 GPL 第 7 条增加的附加条款，见 `GPLv3_EA_ADDITIONAL_TERMS.txt`；其中明确不授予 EA 商标权、修改版须标明非官方来源。完整许可说明见 `LICENSES.txt`。简体中文译文为本项目原创。
