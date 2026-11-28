"""查血条 ROI 是否取到、截图是否成功（watcher 里 min_hp 一直是 -1）。"""

import sys

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_EXERCISE_ATTACKER_HP_AREA_New"


def main():
    server = g.Server()
    try:
        r = server.tool("maa_run_task", {"entry": "PAGE_CLASSIFY", "pipeline_override": {}})
        print("page:", server.tool("maa_page", {}).get("page"))
        print("recognize HP node:", end=" ")
        rec = server.tool("maa_recognize", {
            "type": "TemplateMatch",
            "param": {"template": ["alas/exercise/ATTACKER_HP_AREA_New.png"], "threshold": 0.5},
        })
        print(rec.get("hit"), rec.get("box"))
    except SystemExit as exc:
        print("err:", exc)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
