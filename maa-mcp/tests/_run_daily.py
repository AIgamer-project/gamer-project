"""清日常：经 MCP -> C++ plan_runner 跑 plans/daily_nav.json（真实执行路径）。

用法：python maa-mcp/tests/_run_daily.py [plan 路径]
"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

PLAN = sys.argv[1] if len(sys.argv) > 1 else "plans/daily_nav.json"


def main():
    server = g.Server()
    try:
        info = g.page(server)
        print("起始页 = %s" % info.get("page"), flush=True)
        if info.get("page") != g.HOME_PAGE:
            g.go_home(server)
            print("回主界面后 = %s" % g.page(server).get("page"), flush=True)

        server.tool("maa_trace", {"action": "begin", "intent": "清日常"})
        t0 = time.time()
        result = server.tool("maa_plan", {"plan": PLAN, "session_note": "清日常"})
        elapsed = time.time() - t0
        server.tool("maa_trace", {"action": "end"})

        print("elapsed = %.1fs" % elapsed)
        print("ok=%s passed=%s/%s" % (result.get("ok"), result.get("passed"),
                                      result.get("required_total")))
        for step in result.get("steps") or []:
            print("  %-8s %-28s outcome=%-9s ok=%s reason=%s"
                  % (step.get("kind"), step.get("ref"), step.get("outcome"),
                     step.get("ok"), step.get("reason", "")))
        if result.get("ledger_skipped"):
            print("ledger_skipped =", result["ledger_skipped"])
        print("page_after = %s" % result.get("page"))
        print("RAW = %s" % json.dumps(result, ensure_ascii=False)[:1200])
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
