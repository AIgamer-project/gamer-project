# -*- coding: utf-8 -*-
"""把中文节点图合并成一份总表 + 人看的 Markdown。

前置：python tools/alas2maa/check_cfg_zh.py --all 必须全 OK。
产物：
  tools/alas2maa/out/cfg_zh/index.json
  docs/节点图中文.md
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CFG = ROOT / "tools" / "alas2maa" / "out" / "cfg"
ZH = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh"
DOC = ROOT / "docs" / "节点图中文.md"


def main():
    items = []
    missing = []
    for f in sorted(CFG.glob("*.json")):
        zh_path = ZH / f.name
        if not zh_path.is_file():
            missing.append(f.stem)
            continue
        src = json.loads(f.read_text(encoding="utf-8"))
        zh = json.loads(zh_path.read_text(encoding="utf-8"))
        items.append({"task": src["task"], "entry": src.get("entry"),
                      "summary": zh.get("summary", ""),
                      "blocks": [
                          {"id": bid,
                           "kind": sb.get("kind"),
                           "zh": (zh.get("blocks", {}).get(bid, {}) or {}).get("zh", ""),
                           "next": sb.get("next"),
                           "on_fail": sb.get("on_fail"),
                           "nodes": [{"name": n,
                                      "zh": ((zh.get("blocks", {}).get(bid, {}) or {})
                                             .get("nodes", {}) or {}).get(n, "")}
                                     for n in (sb.get("do") or [])]}
                          for bid, sb in (src.get("blocks") or {}).items()]})
    if missing:
        print("缺 %d 个任务的中文版：%s" % (len(missing), ", ".join(missing[:8])))
        return 2

    (ZH / "index.json").write_text(json.dumps({"tasks": items}, ensure_ascii=False, indent=2) + "\n",
                                   encoding="utf-8")

    lines = ["# ALAS 节点图（中文）", "",
             "> 由 `tools/alas2maa/out/cfg/*.json` 逐块翻译；节点 id 保留原样。", ""]
    for it in items:
        lines.append("## %s — %s" % (it["task"], it["summary"]))
        lines.append("")
        lines.append("入口页：`%s` ｜ 块数：%d" % (it["entry"], len(it["blocks"])))
        lines.append("")
        lines.append("| 块 | 类型 | 这一步 | 节点 |")
        lines.append("|---|---|---|---|")
        for b in it["blocks"]:
            nodes = "；".join("%s（%s）" % (n["zh"], n["name"]) if n["zh"] else n["name"]
                             for n in b["nodes"])
            lines.append("| %s | %s | %s | %s |" % (b["id"], b["kind"] or "", b["zh"], nodes))
        lines.append("")
    DOC.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("merged: %d tasks -> %s (%d KB)" % (len(items), DOC, DOC.stat().st_size // 1024))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
