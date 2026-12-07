# TD 简体中文汉化（DLL 注入真修）

针对 **Command & Conquer: Tiberian Dawn / C&C95（Vanilla-Conquer `vanillatd.exe`）** 的简体中文汉化。
通过 `td_launcher.exe` 内嵌 DLL 注入实现**真修**（改写游戏自身绘制/字体/文本 hook），不是 overlay 贴字；不改游戏原始文件。

## 状态

- 仅支持 **TD**；已清理 RA/TS 残留。
- 单一译文表：`assets/zh-cn/zh-cn.tsv`（数字 TXT_ id + 英文原文两种 key）。
- NOD 术语统一为英文缩写：`NOD`、`NOD 兄弟会`、`NOD 战线推进`、`NOD：`、`NOD 越野车`。

## 目录

| 路径 | 说明 |
|---|---|
| `i18n_inject/` | 注入 DLL 源码（hook、CJK 字形绘制、字幕/统计面板真修） |
| `launcher/` | `td_launcher.exe` 源码（RCDATA 内嵌 DLL、SUSPENDED 注入） |
| `assets/zh-cn/` | 字体 CKF 与统一译文表 `zh-cn.tsv` |
| `tools/` | 审计、对齐、验证脚本 |
| `build.bat` / `launcher/build_launcher.bat` | Windows 构建脚本 |

## 构建

```bat
build.bat                    :: 生成 i18n_inject DLL（MinGW-w64）
launcher\build_launcher.bat  :: 生成内嵌 DLL 的 td_launcher.exe
```

## 使用

把 `td_launcher.exe` 放到游戏目录（与 `vanillatd.exe` 同级），从它启动游戏。
译文表位于游戏目录 `i18n/zh-cn/zh-cn.tsv`，可独立更新，无需重编译 DLL。

## 校验

```bat
python tools\verify_deploy.py
```

检查 `SHA256SUMS.txt`、内嵌 DLL 字节、译文表关键条目与 TD-only 清理状态。

## 许可

见 `LICENSES.txt` 与 `GPLv3_EA_ADDITIONAL_TERMS.txt`。本仓库仅含汉化代码与译文；游戏本体与资源归原权利人所有。
