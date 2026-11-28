"""演习退出链路实测：准备页 → 返回键 → 演习页 → 返回键 → 活动菜单 → 主界面。"""

import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def step(server, label, fn):
    t0 = time.time()
    r = fn()
    print("%-22s %.2fs -> page=%s hit=%s" % (label, time.time() - t0,
                                             r.get("page") if isinstance(r, dict) else r,
                                             r.get("hit") if isinstance(r, dict) else ""))
    return r


def main():
    server = g.Server()
    try:
        if g.page(server).get("page") != g.HOME_PAGE:
            g.go_home(server)
        r = server.tool("maa_task", {"id": "TASK_EXERCISE_PREPARE", "intent": "退出链路实测"})
        print("task ok=%s steps=%s" % (r.get("ok"), r.get("steps")))
        print("now:", server.tool("maa_page", {}).get("page"))

        for i in range(3):
            probe = server.tool("maa_click_node", {"node": "ALAS_UI_BACK_ARROW",
                                                   "intent": "退出", "timeout_ms": 3000})
            print("  back#%d hit=%s score=%.2f clicked=%s page_after=%s"
                  % (i, probe.get("hit"), probe.get("score") or 0,
                     probe.get("clicked"), probe.get("page_after")))
            if not probe.get("hit"):
                probe2 = server.tool("maa_click_node", {"node": "ALAS_UI_WHITE_BACK_ARROW_WHITE",
                                                        "intent": "退出", "timeout_ms": 3000})
                print("  white-back hit=%s clicked=%s page_after=%s"
                      % (probe2.get("hit"), probe2.get("clicked"), probe2.get("page_after")))
            if g.page(server).get("page") == g.HOME_PAGE:
                print("  reached home")
                break
            time.sleep(0.5)
        print("final:", g.page(server).get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
