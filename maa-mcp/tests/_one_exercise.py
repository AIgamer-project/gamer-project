"""单跑一次演习任务（带 trace），打印原始返回并落 episode 供拆解。"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        if g.page(server).get("page") != g.HOME_PAGE:
            g.go_home(server)
        server.tool("maa_trace", {"action": "begin", "intent": "演习单跑"})
        t0 = time.time()
        r = server.tool("maa_task", {"id": "TASK_EXERCISE_PREPARE", "intent": "演习单跑"})
        dt = time.time() - t0
        server.tool("maa_trace", {"action": "end"})
        print("task = %.2fs" % dt)
        print(json.dumps(r, ensure_ascii=False)[:900])
        print("page_after =", g.page(server).get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
