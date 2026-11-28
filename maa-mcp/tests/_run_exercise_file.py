"""跑一次数据文件驱动的演习（直接读 drafts，绕过晋升闸门/索引）。"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

DRAFT_DIR = "maa-alas/tasks/drafts"


def main():
    server = g.Server()
    try:
        if g.page(server).get("page") != g.HOME_PAGE:
            g.go_home(server)
        server.tool("maa_trace", {"action": "begin", "intent": "演习·数据文件"})
        t0 = time.time()
        r = server.tool("maa_task", {"id": "TASK_EXERCISE_RUN", "dir": DRAFT_DIR,
                                     "intent": "演习·数据文件", "settle_ms": 350})
        dt = time.time() - t0
        server.tool("maa_trace", {"action": "end"})
        print("elapsed = %.1fs" % dt)
        print(json.dumps(r, ensure_ascii=False)[:1200])
        print("page_after =", g.page(server).get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
