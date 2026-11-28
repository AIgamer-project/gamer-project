#!/usr/bin/env python3
"""把 maa-alas/local/image 的“学到的模板”同步进资源包。

`local/` 是覆盖层：`nodes.json` 按节点名覆盖 template / roi / target / threshold，
MCP 运行时读它；图片要被 Maa 加载，必须复制到 `<resource>/image/local/`。
`convert.py --clean` 会清掉 out/，重转后跑一次本脚本即可恢复，不需要改 ALAS 源资产。
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEFAULT_LOCAL = ROOT / "local"
DEFAULT_OUT = ROOT.parent / "tools" / "alas2maa" / "out"


def main():
    parser = argparse.ArgumentParser(description="同步 local/ 覆盖层到资源包")
    parser.add_argument("--local", default=str(DEFAULT_LOCAL))
    parser.add_argument("--out", default=str(DEFAULT_OUT))
    args = parser.parse_args()

    local = Path(args.local)
    out = Path(args.out)
    src_dir = local / "image"
    dst_dir = out / "image" / "local"
    if not src_dir.is_dir():
        raise SystemExit("找不到 %s" % src_dir)
    dst_dir.mkdir(parents=True, exist_ok=True)

    copied = 0
    for path in sorted(src_dir.glob("*.png")):
        shutil.copy2(path, dst_dir / path.name)
        copied += 1
        print("  image/local/%-28s <- %s" % (path.name, path))

    nodes_path = local / "nodes.json"
    if nodes_path.is_file():
        nodes = json.loads(nodes_path.read_text(encoding="utf-8"))
        print("  nodes.json: %d 个节点覆盖" % len(nodes))
    else:
        nodes = {}
        print("  nodes.json 不存在，仅同步图片")

    missing = []
    for name, spec in nodes.items():
        for rel in spec.get("template") or []:
            if not (out / "image" / rel).is_file():
                missing.append((name, rel))
    if missing:
        for name, rel in missing:
            print("  MISSING %-46s %s" % (name, rel), file=sys.stderr)
        return 1

    print("synced %d images -> %s" % (copied, dst_dir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
