# TD 简体中文汉化（DLL 注入真修）

![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)

本项目是《命令与征服：泰伯利亚之日》（Command & Conquer: Tiberian Dawn，C\&C95，Westwood Studios 1995）的**简体中文运行时汉化**。

它注入的是 `vanillatd.exe`——开源项目 [Vanilla-Conquer](https://github.com/TheAssemblyArmada/Vanilla-Conquer) 构建的《泰伯利亚之日》可执行文件。Vanilla-Conquer 是社区基于 EA 公开的初代 C\&C 源码做的可移植重建，目标是忠实于 1995 年原版的体验，同时修 bug、改兼容性，可直接替换原版 exe 放进游戏目录使用。启动器在**不改盘上任何游戏文件**的前提下，把整个游戏界面变成中文：主菜单、任务列表、简报、选项、按钮、侧边栏、任务选择地图的简介，以及战役结算的统计面板。

> 本项目不含任何游戏数据。你需要自己在 Steam 上安装《Command & Conquer》。

## 汉化效果预览

|                                             |                                                 |
| ------------------------------------------- | ----------------------------------------------- |
| ![主菜单](docs/screenshots/01-mainmenu-zh.png) | ![任务列表](docs/screenshots/02-missionlist-zh.png) |

*截图取自真实游戏画面。底层游戏美术归其权利人所有，这里只展示汉化层。*

## 为什么是"注入"，而且是"真修"

《泰伯利亚之日》是一次性编译的老程序，界面文字被写死在 exe 和 MIX 资源里，字体表只有 255 个单字节字形——装不下汉字。社区里常见的做法是盖一层半透明窗口把中文"贴"上去，但那样文字和按钮是两张皮：鼠标热区、按钮按下效果、字体颜色、字幕动画全都对不上，看着就假。

这里走的是另一条路：**用一个启动器把汉化 DLL 注入游戏进程，在游戏内部改写它自己的绘制逻辑。**

- 游戏启动时处于挂起状态，启动器通过远程线程调用 `LoadLibraryW` 把 DLL 加载进去；
- DLL 挂钩文本提取、字体绘制、按钮绘制、字幕打字机、统计面板等关键函数；
- 当游戏请求一段英文时，DLL 换成中文；当游戏要画字符时，DLL 用它自己的 CKF 点阵字库把汉字画出来。

结果就是中文直接长在游戏原本的按钮、菜单和字幕位置上：按钮还是那个按钮，按下效果和原版一模一样；字幕还是一个字一个字打出来；结算面板的对齐和配色也跟着中文宽度重新排过。**没有任何覆盖层，没有改写一个字节的游戏文件。**

## 项目状态

| 功能            | 状态                         |
| ------------- | -------------------------- |
| 主菜单、任务选择、阵营选择 | 已汉化，按钮与字体为真修               |
| 任务简报、过场字幕     | 已汉化，按字符边界换行，不截断            |
| 任务选择地图：地区简介   | 已汉化，字幕打字机、擦除遍、调色板已逐项对齐     |
| 选项页           | 已汉化，修正了中英混排时的文字重叠          |
| 侧边栏三按钮        | 已汉化，图标与中文标签分别绘制            |
| 消息框 / 确认框     | 已汉化，按钮与正文排版已修正             |
| 战役结算 / 统计面板   | 已汉化，数字千分位、颜色、对齐、多次读档状态已修复  |
| 多人游戏          | 未专门测试；汉化层对联网流程不敏感，但不在承诺范围内 |
| 游戏中单位/建筑名称    | 依赖游戏原有文本路径，随界面一并汉化         |
| RA / TS 内容    | 已彻底清除，本项目只针对 TD            |

已验证的环境：Vanilla-Conquer 的 `vanillatd.exe` 搭配 Steam 版《命令与征服》游戏数据（profile ts=`0x6afd74be`、img=`0x19a000`），Windows 11。

## 与其他汉化方案的区别

- **真修，不是覆盖层。** 中文进入游戏自己的绘制流程，按钮热区、字体颜色、字幕动画都是原生的。
- **不动原版文件。** `vanillatd.exe` 与各 MIX 包保持原样，关闭启动器就是原版英文游戏，Steam 文件校验不会失败。
- **字体是自绘的点阵字库。** 不占用原版那张 255 字形表，按 Unicode 码点直接从 CKF 取字模；ASCII 仍走原版字体，观感一致。
- **只针对 TD。** 早期从 Vanilla-Conquer 一起带进来的 RA、TS 文本已经清理干净，校验脚本会反复确认。
- **换编译器也能安全降级。** hook 地址不是写死的：优先用内置 profile，其次是外部 profile 文件，都不匹配时用唯一 24 字节签名在内存里定位。签名找不到时只关闭依赖硬编码地址的地图字幕真修，基础 hook 继续工作，绝不往猜测地址写东西。

## 快速开始

你需要：

- Steam 上安装的《Command & Conquer》游戏数据；
- Vanilla-Conquer 的 `vanillatd.exe`，以及 Windows 下配套的 `SDL2.dll`、`OpenAL32.dll`，放进游戏目录；
- 本项目的汉化文件。下载 Release 的 `td-vanilla-zh-cn-v0.1.0-bin.zip` 时，包内是 `td_launcher.exe` 和 `i18n/zh-cn/`；如果从源码构建，则是 `launcher/td_launcher.exe` 和 `assets/zh-cn/`。

然后：

1. 把 `td_launcher.exe` 放到 `vanillatd.exe` 所在目录（Steam 上是 `...\Command & Conquer\`）。
2. 放好语言包：
   - 用二进制包：把包内的 `i18n` 目录整个复制到游戏目录，得到 `<游戏目录>\i18n\zh-cn\`。
   - 用源码构建：把 `assets/zh-cn/` 复制到 `<游戏目录>\i18n\zh-cn\`。
   目录里应有 `zh-cn.tsv` 和 `fnt8.ckf` 到 `fnt20.ckf`。
3. 双击 `td_launcher.exe`。它会扫描 `<游戏目录>\i18n\` 下所有带 `fnt*.ckf` 的子目录，列在语言下拉框里，默认选 `zh-cn`；确认游戏目录后点启动。
4. 启动器把内嵌的 DLL 释放到游戏目录，以挂起状态启动 `vanillatd.exe`，再注入 DLL 并恢复运行。二进制包根目录另附的 `vc_i18n_inject.dll` 仅供校验，不需要手动复制。

第一次启动如果 Windows 弹出 SmartScreen 提示，选择 *更多信息* → *仍要运行*。

### 译文表可以单独改

游戏里的译文来自 `<游戏目录>\i18n\zh-cn\zh-cn.tsv`。这是一张 TSV，每行 `key<TAB>译文`：

- 数字 key 对应游戏内部的 `TXT_` 编号（如 `34`、`594`）；
- 英文 key 对应游戏里直接写死的原文（如 `BROTHERHOOD OF NOD`、`NOD BUGGY`）。

两套 key 指向同一个概念时，译法保持一致（比如 `NOD 兄弟会`、`NOD 战线推进`、`NOD：`）。改完保存，重启游戏即可生效——不需要重新编译 DLL，也不需要重新构建启动器。

## 已知限制

- **字幕等长替换**：部分地图字幕在游戏里是定长缓冲区，译文长度受原文字节数限制。已经按这个限制调整过措辞（例如"正在分离战区"），新增翻译时需要留意。
- **字体授权**：仓库里的 CKF 字库由 SimHei / SimSun 字形生成。微软字体不能再分发；如果要公开发布构建包，请换成有可再分发授权的字体（如 SIL OFL 字体）重新生成 CKF。
- **不同 exe 版本**：内置 profile 针对已验证的 Vanilla-Conquer 构建。用其他编译器或不同版本源码自行编译的 `vanillatd.exe` 会走签名扫描；若二进制差异过大导致签名失配，地图字幕真修会自动关闭，其余汉化仍可用。
- **读档路径**：多次读档后的字幕与结算状态已修复，但自动化脚本无法精确复现所有读档时序，最终以真人按原路径复核为准。

## 从源码构建

构建脚本是 Windows 批处理，使用 MSVC 与 CMake/Ninja。脚本顶部把 Visual Studio、Windows SDK、CMake 和 Ninja 的路径写成了本机安装位置；换机器时按实际路径修改这些变量。

```bat
build.bat                    :: 编译注入 DLL，输出 build\vc_i18n_inject.dll
launcher\build_launcher.bat  :: 把 DLL 嵌入资源，生成 launcher\td_launcher.exe
```

改过 DLL 源码后两个脚本都要跑——启动器内嵌的是**构建时**的 DLL 字节，只重编 DLL 不会更新启动器。

`tools/verify_deploy.py` 用来校验部署结果：检查各文件 SHA-256、启动器内嵌 DLL 是否与当前 DLL 一致、译文表关键条目、旧表与 TS 字幕是否清理干净。全部通过时输出 `VERIFY_OK`。脚本顶部的 `GAME` 常量写死了本机 Steam 路径，换机器也要改。

## 参考与致谢

汉化路线（运行时加载、原文查表替换、自绘点阵中文字库）参考了 [`ChenKe404/SUN_I18N`](https://github.com/ChenKe404/SUN_I18N)——针对《命令与征服：泰伯利亚之日》2.03 的国际化补丁。它验证了老引擎单字节码表、定长字符串和贴图文字这一整套问题的解法，是本项目最重要的架构参考。SUN_I18N 绑定 TS 2.03 二进制、无法直接移植；本项目是在 Vanilla-Conquer 上的独立实现，没有复制其代码。CKF 字体格式参考了 ChenKe404 的 ckfont / cktext。

引擎底座是 [`TheAssemblyArmada/Vanilla-Conquer`](https://github.com/TheAssemblyArmada/Vanilla-Conquer)。术语译名参考了社区通行译法。

## 法律声明

本项目为**非官方社区作品**，与 Electronic Arts、Westwood Studios 无隶属或背书关系。《命令与征服》及其内容归权利人所有；本项目不包含任何游戏原始 exe 或资源文件，只支持用户自行提供的 Steam 正版数据。

上游 Vanilla-Conquer 采用 GNU GPL v3 与 Electronic Arts 依据 GPL 第 7 条增加的附加条款，见 `GPLv3_EA_ADDITIONAL_TERMS.txt`；其中明确不授予 EA 商标权、修改版须标明非官方来源。完整许可说明见 `LICENSES.txt`。简体中文译文为本项目原创。
