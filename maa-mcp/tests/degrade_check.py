#!/usr/bin/env python3
"""降级验收：在临时资源包副本里把一条边的模板换成不存在的图，确认 maa_goto 失败
并返回 degraded，恢复后能再走通。

共享 bundle（out/pipeline/alas_ui.json）全程只读：测试中断/强杀只会留下临时目录，
不会把坏模板留给并发的编译或真机测试。
"""

import json
import shutil
import sys
import tempfile
from pathlib import Path

import goto_check as gc

ROOT = Path(__file__).resolve().parents[2]
RESOURCE = ROOT / "tools" / "alas2maa" / "out"
NODE = "ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE"
BROKEN_TEMPLATE = "alas/ui/__broken_for_degrade_test__.png"
TARGET_PAGE = "page_exercise_prepare"


def patch_template(target_json, template):
    data = json.loads(target_json.read_text(encoding="utf-8"))
    if NODE not in data:
        raise SystemExit("alas_ui.json 里没有 %s" % NODE)
    data[NODE]["template"] = [template]
    target_json.write_text(json.dumps(data, ensure_ascii=False, indent=4), encoding="utf-8")


def run_rounds(label, rounds):
    server = gc.Server()
    results = []
    try:
        for index in range(rounds):
            print("[%s %d/%d]" % (label, index + 1, rounds))
            results.append(gc.one_goto(server, TARGET_PAGE))
    finally:
        server.close()
    return results


def main():
    with tempfile.TemporaryDirectory(prefix="degrade_check_") as tmp:
        bundle = Path(tmp) / "out"
        shutil.copytree(RESOURCE, bundle)
        # gc.Server 读模块级 RESOURCE；改指副本，共享 bundle 不被改写。
        gc.RESOURCE = str(bundle)
        target_json = bundle / "pipeline" / "alas_ui.json"
        backup = target_json.read_bytes()
        try:
            patch_template(target_json, BROKEN_TEMPLATE)
            print("已把副本里 %s 的模板换成不存在的图" % NODE)
            broken = run_rounds("broken", 2)
        finally:
            target_json.write_bytes(backup)
            print("副本模板已恢复")

        click_failed = all(not r.get("ok") for r in broken)
        degraded = bool(broken) and broken[-1].get("degraded") is True
        print("第一段识别失败: %s" % ("是" if click_failed else "否"))
        print("第二次返回 degraded: %s" % ("是" if degraded else "否"))

        healed = run_rounds("healed", 1)
        recovered = bool(healed) and healed[-1].get("ok") is True
        print("恢复后走通: %s" % ("是" if recovered else "否"))

        return 0 if (click_failed and degraded and recovered) else 1


if __name__ == "__main__":
    sys.exit(main())
