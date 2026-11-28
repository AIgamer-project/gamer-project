"""查血条节点为什么拿不到 ROI（watcher 里 min_hp=-1 的根因）。"""

import json
import sys

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_EXERCISE_ATTACKER_HP_AREA_New"


def main():
    server = g.Server()
    try:
        r = server.tool("maa_run_task", {
            "entry": NODE,
            "pipeline_override": {NODE: {"action": "DoNothing", "timeout": 250}},
        })
        print("run_task nodes:", len(r.get("nodes") or []))
        for n in (r.get("nodes") or [])[:1]:
            print("  node:", json.dumps(n, ensure_ascii=False)[:260])
        rec = server.tool("maa_recognize", {
            "type": "TemplateMatch",
            "param": {"template": ["alas/exercise/ATTACKER_HP_AREA_New.png"], "threshold": 0.8},
        })
        print("recognize self-test:", json.dumps(rec, ensure_ascii=False)[:200])
    except SystemExit as exc:
        print("err:", exc)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
