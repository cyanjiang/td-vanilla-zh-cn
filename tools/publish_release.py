#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GitHub 发布辅助脚本（在用户建好空仓库后按需执行）。

用法：
  1) 网页新建公开空仓库 cyanjiang/td-vanilla-zh-cn（不要勾选 README/license）
  2) 配置 git 凭据（PAT 或 credential helper）后：
       python tools/publish_release.py push
     push 会推送 main、打 v0.1.0 tag；Release 页面需在网页创建。
  3) 若只需本地发布包（手动上传）：
       python tools/publish_release.py zip
"""
import os
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REMOTE = "https://github.com/cyanjiang/td-vanilla-zh-cn.git"
TAG = "v0.1.0"


def run(*args, **kw):
    print("+", " ".join(args))
    return subprocess.run(args, cwd=ROOT, check=True, **kw)


def do_push():
    # 若已存在则更新 URL，不重复添加
    out = subprocess.run(["git", "remote", "get-url", "origin"], cwd=ROOT,
                         capture_output=True, text=True)
    if out.returncode == 0:
        run("git", "remote", "set-url", "origin", REMOTE)
    else:
        run("git", "remote", "add", "origin", REMOTE)
    run("git", "push", "-u", "origin", "HEAD:main")
    # tag 指向本地首个提交（commit 已存在）
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    run("git", "tag", "-f", TAG, head)
    run("git", "push", "origin", TAG)
    print("PUSH_OK", REMOTE, TAG)


def do_zip():
    out = ROOT / "td-vanilla-zh-cn-v0.1.0-source.zip"
    files = subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).splitlines()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for rel in files:
            p = ROOT / rel
            if p.is_file():
                z.write(p, "td-vanilla-zh-cn/" + rel.replace(os.sep, "/"))
    print("ZIP_OK", out, out.stat().st_size)


if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "zip"
    if mode == "push":
        do_push()
    elif mode == "zip":
        do_zip()
    else:
        print("usage: publish_release.py [push|zip]")
        sys.exit(2)
