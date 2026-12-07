# TD 简体中文汉化（DLL 注入真修）

针对 **Command & Conquer: Tiberian Dawn / C&C95** 的简体中文汉化。
本项目基于 [Vanilla-Conquer](https://github.com/TheAssemblyArmada/Vanilla-Conquer) 的 `vanillatd.exe`（Steam 原版目录可直接用），通过 `td_launcher.exe` **运行时注入 DLL** 实现汉化。

## 这是"真修"，不是贴字

汉化改性都是由注入的 DLL 在**游戏进程内部**完成的：挂钩游戏自身的文本提取、字体绘制、按钮绘制与统计面板绘制函数，让游戏直接用中文重绘。

- 不覆盖、不修改任何游戏原始文件（`vanillatd.exe`、MIX 资源保持原样）。
- 不使用半透明窗口/图层把中文"贴"在原英文上。
- 字体使用本项目的 CKF 点阵字库，按 Unicode 码点绘制汉字，不占用原版 255 字形表。

实现的位置包括：菜单与对话框按钮、CJK 字体绘制、消息框、侧边栏按钮、选项页重叠修正、任务选择地图字幕与地区简介、结算/统计面板排版。

## 功能

- **单一译文表** `assets/zh-cn/zh-cn.tsv`：同时支持数字 `TXT_` id 与英文原文两种 key；数字 id 进 `by_id`，英文 key 进 `by_text`。游戏中通过游戏目录 `i18n/zh-cn/zh-cn.tsv` 读取，可独立更新，无需重编译 DLL。
- **TD-only**：已清除全部红色警戒（RA）与泰伯利亚之日（TS）残留；校验脚本会复查 RA 词条与 TS 字幕目录。
- **NOD 术语统一**：`NOD`、`NOD 兄弟会`、`NOD 战线推进`、`NOD：`、`NOD 越野车`（数字 id 与英文 key 两套条目译法一致）。
- **金额本地化**：`亿美元` 单位并带千分位，如 `1,627亿美元`。
- **多语言包**：启动器扫描 `<游戏目录>\i18n\*` 下含 `fnt*.ckf` 的子目录，以下拉框列出可选语言包，默认 `zh-cn`。

## 兼容性（通用性）

启动器不写死 hook 地址。它优先使用内置 profile（TD 官方版 ts=`0x6afd74be`、img=`0x19a000`），也可由外部 profile 文件 `vc_hooks_*.txt` 指定；两者都不匹配时，用唯一 24 字节签名在内存中扫描定位 hook 点。

- 官方 Steam 版 `vanillatd.exe`：内置 profile 命中，全部真修生效。
- 换编译器重编译、或主程序版本升级：签名扫描尝试定位；找不到时**安全降级**——基础 hook 照常工作，依赖硬编码地址的地图字幕真修自动禁用，不会往猜测地址写入，避免崩溃。
- 外部 profile 文件放在游戏目录，文件名 `vc_hooks_<ts>_<img>.txt`，可覆盖自动定位结果。

## 目录结构

| 路径 | 说明 |
|---|---|
| `i18n_inject/` | 注入 DLL 源码：`dllmain.cpp`（hook、CJK 绘制、字幕/统计面板）、`hook.cpp`、`symbols.cpp`（profile/签名定位）、`td_signatures.h`、`engine/`（CKF 字体与文本引擎） |
| `launcher/` | `td_launcher.exe` 源码：图形界面、语言包扫描、RCDATA 内嵌 DLL、注入器；`vc_i18n_inject.dll` 为构建产物 |
| `assets/zh-cn/` | 字体 CKF（`fnt8..fnt20`）与译文表 `zh-cn.tsv` |
| `tools/` | 审计、对齐、清理、译法修正和部署校验脚本 |
| `build.bat` / `launcher/build_launcher.bat` | Windows 构建脚本 |
| `LICENSES.txt` / `GPLv3_EA_ADDITIONAL_TERMS.txt` | 许可与署名 |

## 构建

两个 bat 脚本是 Windows 构建脚本，使用 MSVC 与 CMake/Ninja。脚本顶部把 MSVC、Windows SDK、CMake/Ninja 的路径**硬编码为本机安装位置**（如 `D:\Tools\System\Microsoft Visual Studio\18\Community\...`、`C:\Program Files (x86)\Windows Kits\10`）；在其他机器上构建前，按本机实际路径修改这些变量。

```bat
build.bat                    :: 配置 CMake 并编译，生成 build\vc_i18n_inject.dll
launcher\build_launcher.bat  :: 把 DLL 作为 RCDATA 嵌入，生成 launcher\td_launcher.exe
```

第一个脚本产出 DLL，第二个脚本把 DLL 复制进 `launcher\` 并嵌入启动器。修改 DLL 源码后，两个脚本都要重跑，否则启动器内嵌的还是旧 DLL。

## 安装与使用

1. 准备一份 Vanilla-Conquer 的 `vanillatd.exe` 游戏目录（含 `SDL2.dll`、`OpenAL32.dll`，即 Steam 原版目录结构）。
2. 把本仓库的 `td_launcher.exe` 放到该目录，与 `vanillatd.exe` 同级。
3. 把 `assets/zh-cn/` 整个目录复制到 `<游戏目录>\i18n\zh-cn\`（目录内需有 `zh-cn.tsv` 和 `fnt*.ckf`）。已部署的环境可跳过。
4. 双击 `td_launcher.exe`：在图形界面里确认游戏目录与语言包，点启动。
   启动器会把 RCDATA 里的 DLL 释放到游戏目录（文件名 `vc_i18n_inject.dll`），然后以 `CREATE_SUSPENDED` 启动 `vanillatd.exe`，用远程线程调用 `LoadLibraryW` 完成注入。

译文表位于 `<游戏目录>\i18n\zh-cn\zh-cn.tsv`。修改它后直接重启游戏即可生效，不需要重编译 DLL 或重新注入。语言包切换与上次选择会记在游戏目录的 `td_launcher.ini` 中。

## 部署校验

```bat
python tools\verify_deploy.py
```

该脚本从 `tools/verify_deploy.py` 顶部的 `GAME` 常量读取游戏目录（当前写死为本机 Steam 路径 `D:\SteamLibrary\steamapps\common\Command & Conquer`，换机器需修改），然后检查：

- `SHA256SUMS.txt` 中每个文件的实际 SHA-256 是否匹配；
- 游戏目录的 `td_launcher.exe` 是否内嵌了与当前 `launcher\vc_i18n_inject.dll` 完全一致的字节序列；
- `zh-cn.tsv` 的关键条目（NOD 译法、金额单位、若干选项文本）是否存在，是否残留 RA 词条；
- 旧表 `td.tsv` / `ui.tsv` / `vc.tsv` / `local.json` 与 TS 字幕目录是否已清理。

全部通过时最后一行输出 `VERIFY_OK`。

## 许可与署名

本项目为**非官方社区作品**，与 Electronic Arts 无关联，不包含任何游戏原始 exe 或资源文件；仅支持用户自行提供的 Tiberian Dawn 数据。

- 上游 Vanilla-Conquer 采用 **GPL v3 + EA 附加条款**，完整条款见 `GPLv3_EA_ADDITIONAL_TERMS.txt`；其中禁止使用 EA 商标宣传，修改版须标明非官方来源。
- 架构参考了 [SUN_I18N](https://github.com/ChenKe404/SUN_I18N)（ChenKe404）的 INI 语言目录、CKF 字体与资源重定向思路；CKF 格式参考了 ckfont / cktext。
- **字体再分发提醒**：仓库内 `fnt8..fnt20.ckf` 由 SimHei / SimSun 字形生成。微软字体的再分发受其最终用户许可协议约束；若要公开发布，请改用具备可再分发授权的字体重新生成 CKF（如 SIL OFL 字体），或自行取得授权。

详见 `LICENSES.txt`。
