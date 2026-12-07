#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""语义错译扫描：对短 UI 词条建立『英文关键概念 -> 期望中文字符集合』，
译文若不含任一期望字符则标为可疑。仅作候选筛查，需人工复核。"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "zh-cn")
OUT = os.path.join(ROOT, "extracted_text", "audit", "semantic_candidates.txt")

# (正则匹配英文 key, 期望译文出现的中文字符之一)
# 聚焦常见 UI 菜单/按钮/选项/单位术语，避免抽象词误报。
RULES = [
    (r"^video$", "视频影片影像录像"),
    (r"^restate", "重述重放重播重说"),
    (r"^display$", "显示展现"),
    (r"^sound$", "声音音效音频"),
    (r"^music$", "音乐"),
    (r"^graphics$", "图形图像画面显示"),
    (r"^controls?$", "控制操作操控设置"),
    (r"^options?$", "选项设置"),
    (r"^network$", "网络联机"),
    (r"^modem$", "调制解调器"),
    (r"^serial$", "串口串行"),
    (r"^internet$", "互联网网络"),
    (r"^difficulty$", "难度"),
    (r"^resolution$", "分辨率解析"),
    (r"^brightness$", "亮度"),
    (r"^contrast$", "对比度"),
    (r"^tint$", "色调"),
    (r"^color:?$", "颜色色彩色调"),
    (r"^volume$", "音量音量"),
    (r"^scroll", "滚动滚屏"),
    (r"^speed$", "速度"),
    (r"^save$", "保存储存存档"),
    (r"^load$", "加载载入读取"),
    (r"^delete$", "删除"),
    (r"^resume$", "继续恢复返回"),
    (r"^restart$", "重开重新开始重启"),
    (r"^quit$", "退出离开"),
    (r"^abort$", "放弃中止终止"),
    (r"^cancel$", "取消"),
    (r"^accept$", "接受确定同意"),
    (r"^reject$", "拒绝"),
    (r"^yes$", "是确定好"),
    (r"^no$", "否不取消"),
    (r"^ok$", "好确定确定"),
    (r"^settings$", "设置设定"),
    (r"^players?$", "玩家选手"),
    (r"^opponent$", "对手敌人"),
    (r"^computer$", "电脑计算机"),
    (r"^scenario", "场景任务关卡"),
    (r"^mission", "任务"),
    (r"^credits$", "资金点数信用"),
    (r"^score$", "得分分数"),
    (r"^power$", "电力能量电源"),
    (r"^repair$", "修理维修修复"),
    (r"^sell$", "出售卖出"),
    (r"^upgrade$", "升级"),
    (r"^demolish$", "拆除拆毁"),
    (r"^engineer$", "工程师"),
    (r"^harvester$", "采矿车收割采集"),
    (r"^tank$", "坦克"),
    (r"^helicopter$", "直升机"),
    (r"^barracks$", "兵营军营"),
    (r"^refinery$", "精炼厂冶炼厂"),
    (r"^power plant$", "发电厂电站"),
    (r"^fence$", "栅栏围栏墙"),
    (r"^wall$", "墙围墙"),
    (r"^bridge$", "桥梁"),
    (r"^crate$", "箱子补给箱板条箱"),
    (r"^tree$", "树树木"),
    (r"^water$", "水水体水域"),
    (r"^road$", "道路公路"),
    (r"^field$", "田地田野"),
    (r"^house$", "房屋住宅家"),
    (r"^church$", "教堂"),
    (r"^village$", "村庄村镇"),
    (r"^capital$", "首都首府"),
    (r"^population$", "人口"),
    (r"^area$", "面积区域地区"),
    (r"^government$", "政府政体"),
    (r"^leader$", "领导领袖指挥"),
    (r"^name$", "名称名字"),
    (r"^phone$", "电话"),
    (r"^dial$", "拨号"),
    (r"^answer$", "应答接听回答"),
    (r"^connect", "连接连结"),
    (r"^register$", "注册登记"),
    (r"^waiting$", "等待等候"),
    (r"^error$", "错误"),
    (r"^warning$", "警告"),
    (r"^unknown$", "未知未知"),
    (r"^on$", "开启"),
    (r"^off$", "关闭"),
    (r"^map$", "地图"),
    (r"^screenshot$", "截图屏幕截图"),
    (r"^sidebar$", "侧边栏侧栏"),
    (r"^database$", "数据库资料库"),
    (r"^resign$", "认输辞职退出"),
    (r"^surrender$", "投降"),
]
COMPILED = [(re.compile(p, re.I), set(exp)) for p, exp in RULES]


def load(path):
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#") or "\t" not in line:
                continue
            k, v = line.split("\t", 1)
            rows.append((k, v))
    return rows


def main():
    seen = set()
    out = []
    for fn in ("ui.tsv", "vc.tsv", "td.tsv"):
        path = os.path.join(SRC, fn)
        rows = load(path)
        for k, v in rows:
            # 对数字 id 表，用译文本身无法匹配英文，跳过（已单独核对）
            if k.isdigit():
                continue
            key = k.strip().strip('"')
            for pat, exp in COMPILED:
                if pat.match(key):
                    if any(ch in v for ch in exp):
                        break
                    sig = (key.lower(), fn)
                    if sig in seen:
                        break
                    seen.add(sig)
                    out.append((fn, k, v, pat.pattern))
                    break
    with open(OUT, "w", encoding="utf-8") as f:
        for fn, k, v, p in out:
            f.write(f"{fn}\t{k}\t{v}\t[{p}]\n")
    print(f"可疑候选 {len(out)} 条 -> {OUT}")
    for fn, k, v, p in out[:120]:
        print(f"{fn:8s} {k!r:35s} -> {v!r:30s} [{p}]")


if __name__ == "__main__":
    main()
