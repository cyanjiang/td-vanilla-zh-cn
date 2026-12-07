from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ui = ROOT / "assets" / "zh-cn" / "ui.tsv"
local = ROOT / "assets" / "zh-cn" / "local.json"

ui_fixes = {
    "Allow running from\t允许从…撤退": "Allow running from\t允许在迫近威胁时撤离",
    "Allow undeploy of\t允许收起": "Allow undeploy of\t允许收起建造厂",
    "Do you want to abort the\t是否中止此次": "Do you want to abort the\t确定要放弃当前任务吗？",
    "Do you want to abort the mission?\t你想放弃当前任务吗?": "Do you want to abort the mission?\t确定要放弃当前任务吗？",
    "Employ smarter self defense\t采用更智能的自卫": "Employ smarter self defense\t采用更智能的自卫逻辑",
    "Not a Null Modem Cable\t不是零调制解调器线缆": "Not a Null Modem Cable\t未连接零调制解调器线缆！",
    "Number:\t数量:": "Number:\t号码:",
    "Targeting flash visible to\t瞄准闪光对…可见": "Targeting flash visible to\t瞄准闪光对所有人可见",
    "Unable to play; scenario\t无法进行游戏；任务": "Unable to play; scenario\t无法进行游戏：未找到任务场景。",
    "Unable to play; scenario not found.\t无法继续; 未找到场景.": "Unable to play; scenario not found.\t无法进行游戏：未找到任务场景。",
    "User signed off!\t用户已签名:": "User signed off!\t用户已注销！",
    "Your name must be unique.\t你的名字必须是唯一的.": "Your name must be unique.\t你的名字必须是唯一的。",
}

local_fixes = {
    '"User signed off!": "用户已签名:"': '"User signed off!": "用户已注销！"',
    '"Your name must be unique.": "你的名字必须是唯一的."': '"Your name must be unique.": "你的名字必须是唯一的。"',
    '"Number:": "数量:"': '"Number:": "号码:"',
    '"Do you want to abort the mission?": "你想放弃当前任务吗?"': '"Do you want to abort the mission?": "确定要放弃当前任务吗？"',
    '"Not a Null Modem Cable": "不是零调制解调器线缆"': '"Not a Null Modem Cable": "未连接零调制解调器线缆！"',
}


def apply(path, fixes):
    text = path.read_text(encoding="utf-8")
    for old, new in fixes.items():
        n = text.count(old)
        if n != 1:
            print(f"SKIP {path.name}: {old!r} count={n}")
            continue
        text = text.replace(old, new)
        print(f"{path.name}: {old!r} -> {new!r}")
    path.write_text(text, encoding="utf-8", newline="")


if __name__ == "__main__":
    apply(ui, ui_fixes)
    apply(local, local_fixes)
