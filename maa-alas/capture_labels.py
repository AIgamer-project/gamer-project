#!/usr/bin/env python3
"""把真机可达页面批量截图，生成分类回归语料。

标签来源：机械导航到达的目标页（`maa_goto` 成功且落点等于目标）。
同一页多轮截图用于测稳定性；截图压成 JPEG q80 控制体积。

用法：
    python capture_labels.py --rounds 3
    python capture_labels.py --rounds 1 --out eval/images --labels eval/labels_captured.jsonl
"""

import argparse
import json
import sys
import time
from pathlib import Path

import cv2

ROOT = Path(__file__).resolve().parent
PROJECT = ROOT.parent
sys.path.insert(0, str(PROJECT / "maa-mcp" / "tests"))

import goto_check  # noqa: E402

SKIP = {
    "page_unknown", "page_main", "page_channel", "page_rpg_city",
    "page_commission",
    # 活动入口：当期活动未开，落点不可预测
    "page_coalition", "page_event", "page_hospital", "page_raid",
    "page_rpg_stage", "page_rpg_story", "page_sp",
    # 岛屿子页：当前 UI 里没有对应入口
    "page_island_manage", "page_island_map", "page_island_order",
    "page_island_season", "page_island_shop", "page_island_storage",
    "page_island_technology", "page_island_transport",
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--out", default=str(ROOT / "eval" / "images"))
    parser.add_argument("--labels", default=str(ROOT / "eval" / "labels_captured.jsonl"))
    parser.add_argument("--wait-ms", type=int, default=600)
    args = parser.parse_args()

    payload = json.loads((ROOT / "graph" / "pages.json").read_text(encoding="utf-8"))
    aliases = {name: info["alias_of"] for name, info in payload["pages"].items() if info.get("alias_of")}
    targets = [name for name in sorted(payload["pages"]) if name not in SKIP]
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    server = goto_check.Server()
    rows = []
    try:
        for round_index in range(1, args.rounds + 1):
            goto_check.go_home(server)
            for target in targets:
                result = server.tool("maa_goto", {"target": target, "intent": "capture " + target})
                page = result.get("page") or ""
                expected = aliases.get(target, target)
                if not result.get("ok") or aliases.get(page, page) != expected:
                    goto_check.go_home(server)
                    result = server.tool("maa_goto", {"target": target, "intent": "capture " + target})
                    page = result.get("page") or ""
                if not result.get("ok") or aliases.get(page, page) != expected:
                    print("  skip %-24s landed=%s" % (target, page), flush=True)
                    goto_check.go_home(server)
                    continue
                shot = server.tool("maa_screenshot", {})
                src = Path(shot.get("path", ""))
                if not src.is_file():
                    print("  skip %-24s screenshot missing" % target, flush=True)
                    continue
                # 等页面稳定：截图后再分类一次，连续一致才收进语料
                stable = False
                for _ in range(5):
                    info = server.tool("maa_page", {})
                    if aliases.get(info.get("page"), info.get("page")) == expected:
                        stable = True
                        break
                    time.sleep(0.4)
                    shot = server.tool("maa_screenshot", {})
                    src = Path(shot.get("path", ""))
                if not stable:
                    print("  skip %-24s unstable frame" % target, flush=True)
                    continue
                image = cv2.imread(str(src), cv2.IMREAD_COLOR)
                if image is None:
                    print("  skip %-24s cannot read" % target, flush=True)
                    continue
                dst = out_dir / ("r%d_%s.png" % (round_index, expected))
                cv2.imwrite(str(dst), image)
                rows.append({"image": str(dst.relative_to(ROOT)), "page": expected})
                print("  ok   %-24s -> %s" % (target, dst.name), flush=True)
    finally:
        server.close()

    labels = Path(args.labels)
    labels.write_text("".join(json.dumps(row, ensure_ascii=False) + "\n" for row in rows), encoding="utf-8")
    print("captured %d samples -> %s" % (len(rows), labels))
    return 0


if __name__ == "__main__":
    sys.exit(main())
