#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""全量核对后的译文修订：以 MIX 提取的权威原文(conquer.eng/mission.ini)为基准。
   td.tsv 按数字 id、vc.tsv 按英文原文 key 精确定位，逐条打印 before/after 供审查。
   原则：只补全截断、修正错译/漏译、按语义重排简报；不动已正确的标签宽度/标点。"""
import os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TD = os.path.join(ROOT, "assets", "zh-cn", "td.tsv")
VC = os.path.join(ROOT, "assets", "zh-cn", "vc.tsv")

# ---------------- td.tsv：按数字 id 修订 ----------------
# 值里的 \\r 是简报硬换行标记（文件中为字面反斜杠+r），仅在原英文含 \r 时保留
TD_FIX = {
    # ===== 截断补全（权威原文见 conquer.eng）=====
    246: "你必须输入描述！",                                     # You must enter a description!
    253: "无法初始化网络！",                                     # Unable to initialize network!
    271: "无法进行游戏：未找到任务场景。",                        # Unable to play; scenario not found.
    275: "你的游戏版本过旧。",                                   # Your game version is outdated.
    276: "目标游戏版本过旧。请用 -o 参数运行 C&C 以兼容旧版本。",  # Destination game version...
    281: "你不能拒绝自己！你会有严重的自尊问题。",                 # You can't reject yourself!...
    282: "你必须选择一名玩家来拒绝。",                            # You must select a player to reject.
    300: "连接错误！\\r请检查线缆。\\r正在尝试重新连接……",         # Connection error!\rCheck cables... (原文含\r)
    301: "连接错误！\\r正在重拨……",                              # Connection error!\rRedialing... (原文含\r)
    302: "连接错误！\\r正在等待来电……",                          # Connection error!\rWaiting for Call... (原文含\r)
    329: "找不到调制解调器。\\r请检查电源和线缆。",               # Unable to find modem.\rCheck power... (原文含\r)
    333: "对方系统无响应！",                                     # Other system not responding!
    335: "数据包接收过晚！",                                     # Packet received too late!
    336: "其他玩家已离开游戏。",                                 # Other player has left the game.
    611: "未连接零调制解调器线缆！\\r这是调制解调器或环回线缆。",  # Not a Null Modem Cable!\rIt is... (原文含\r)
    621: "你们人类从来不是对手！",                               # You humans are never a challenge!
    622: "中止、重试、忽略？（哈哈！）",                          # Abort, Retry, Ignore? (Ha ha!)
    623: "还要格式化一张？（开玩笑！）",                         # Format another? (Just kidding!)
    625: "你才是人工智能！",                                     # You're artificial intelligence!
    656: "是否重玩本任务？",                                     # Would you like to replay this mission?
    663: "游戏名称必须唯一。",                                   # Your game name must be unique.
    670: "来自电脑：现在只剩你和我了！",                         # From Computer: It's just you and me now!
    687: "请将《命令与征服》光盘放入光驱。",                     # Please insert a Command & Conquer CD...
    689: "《命令与征服》无法检测到光驱。",                       # C&C is unable to detect your CD ROM drive.
    693: "磁盘空间不足，无法运行《命令与征服》。",               # Insufficient Disk Space to run C&C.
    697: "请选择「设置」以配置默认选项。",                       # Please select 'Settings' to setup...
    700: "磁盘空间不足，无法保存游戏。请删除旧存档以释放空间后重试。",  # Insufficient disk space to save...
    701: "端口/地址无效。\\rCOM 1-4 或输入地址",                 # Invalid Port/Address.\rCOM 1-4... (原文含\r)
    706: "任务正在重启。\\r请稍候……",                           # Mission is restarting.\rPlease wait... (原文含\r)
    718: "请将《隐秘行动》资料片光盘放入光驱。",                 # Please insert the Covert Missions CD...
    721: "错误 - 调制解调器未响应初始化字符串。",                # Error - modem did not respond to init string.
    722: "错误 - 调制解调器未响应流控制命令。你的 Windows 配置可能有误。",   # flow control...
    723: "错误 - 调制解调器未响应压缩命令。你的 Windows 配置可能有误。",     # compression...
    724: "错误 - 调制解调器未响应纠错命令。你的 Windows 配置可能有误。",     # error correction...
    725: "错误 - 无法禁用调制解调器自动应答。",                  # unable to disable modem auto answer.
    726: "错误 - 初始化调制解调器时错误过多，正在中止。",        # Too many errors initializing modem...
    729: "要联网游玩《命令与征服》，你必须连接互联网服务提供商，并在 Planet Westwood 注册。",  # To play C&C via internet...
    731: "未安装 Wchat，请从任一张光盘安装。",                   # Wchat not installed...
    733: "错误 - 无法设置视频模式。",                           # Error - Unable to set the video mode.
    734: "错误 - 无法分配主显示缓冲区，正在中止。",             # Error - Unable to allocate primary video buffer
    735: "无拨号音，请检查电话线和线缆。",                       # No dial tone...
    # ===== 错译/漏译修正 =====
    306: "零调制解调器",                                        # Null Modem（原漏译 Null）
    317: "用户已注销！",                                        # User signed off!（原误译"已签名"）
}

# ---------------- vc.tsv：按英文原文 key 修订 ----------------
# 简报：按语义断行，每行约 18-20 字；术语 GDI/NOD/MCV/SAM 保留英文缩写；
#       修硬伤（物种/愚蠢/亲GDI/河我方/说服反讽/神殿核弹），保留引号反讽。
VC_FIX = {
    "The NOD base in this area is threatening to make your species extinct!\\rTake any action you deem necessary for your survival.":
        "这一地区的 NOD 基地正威胁着人类的存亡！\\r采取一切必要的行动以求生存。",
    "We've lost a lot of men in these woods.  You must clear the path for\\rthe safety of future troops passing through this area.  Our scientists\\rindicate that these dinosaurs aren't as dumb as previous theories believed.":
        "我们在这片树林里损失了很多弟兄。为后续部队安全，\\r你必须打通这条路。我们的科学家指出，\\r这些恐龙比旧理论设想的聪明得多。",
    "We need to remove all GDI forces from this area. Unfortunately, the\\rcivilians in this area are GDI friendly. You must remain undetected\\runtil your base is ready. If either GDI or the civilians discover you,\\rGDI will attack.":
        "我们要清除这一地区的全部 GDI 部队。\\r可惜当地平民偏向 GDI。\\r基地建成前你必须保持隐蔽，\\r一旦被 GDI 或平民发现，GDI 就会进攻。",
    "Your mission: Use your commando to establish control on our side of\\rthe river. We will send some help when all SAM sites are taken out.\\rThen send your forces across the river and attack Nod from the rear.\\rDestroy them all. They won't be surprised for long, so act quickly.":
        "你的任务：用突击队员控制河流我方一侧。\\r摧毁全部 SAM 阵地后，我们会派增援。\\r然后率部队渡河，从背后奇袭 Nod，全歼敌军。\\r他们很快就会察觉，务必速战速决。",
    "GDI influence in this area is running rampant. Establish a well\\rpositioned strike base, and clean the area out. A nearby town may\\rprovide a suitable location for your base, if the occupants were\\r\"persuaded\" to move....":
        "GDI 在这一地区的影响正急剧扩张。\\r建立一处位置有利的突击基地，肃清此地。\\r附近小镇也许适合作为基地——\\r前提是能把居民“说服”搬走……",
    "Nod is attempting to rebuild their Temple with its Nuclear missile.\\rEstablish a base and wait for contact with Agent Delphi.\\rHe will show you the best way to their base.\\rUse everything at your disposal to stop The Brotherhood.":
        "Nod 正试图重建配有核导弹的神殿。\\r建立基地，等待与德尔斐特工接头，\\r他会指引通往敌巢的最优路线。\\r动用一切手段阻止兄弟会。",
}


def rewrite(path, fix, by):
    lines = open(path, encoding="utf-8").read().split("\n")
    changed, seen = [], set()
    for idx, line in enumerate(lines):
        if "\t" not in line:
            continue
        key, val = line.split("\t", 1)
        if by == "id":
            if not key.strip().isdigit():
                continue
            k = int(key.strip())
        else:
            k = key
        if k in fix:
            new = fix[k]
            if new == val:
                continue
            lines[idx] = key + "\t" + new
            changed.append((k, val, new))
            seen.add(k)
    missing = [k for k in fix if k not in seen]
    return "\n".join(lines), changed, missing


def main():
    apply = "--apply" in sys.argv
    total = 0
    for path, fix, by, label in [(TD, TD_FIX, "id", "td.tsv"), (VC, VC_FIX, "key", "vc.tsv")]:
        content, changed, missing = rewrite(path, fix, by)
        total += len(changed)
        print(f"\n========== {label}: {len(changed)} 条改动 ==========")
        for k, old, new in changed:
            print(f"[{k}]")
            print(f"  - {old}")
            print(f"  + {new}")
        if missing:
            print(f"!! 未匹配到 {len(missing)} 个键: {missing}")
        if apply:
            open(path, "w", encoding="utf-8", newline="").write(content)
            print(f"-- 已写回 {path}")
    print(f"\n合计 {total} 条" + ("" if apply else "（预览模式，加 --apply 写回）"))


if __name__ == "__main__":
    main()
