"""量一次导航的真实成本：从当前页 goto 主界面，并打印分段。"""

import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        print("start =", server.tool("maa_page", {}).get("page"))
        t0 = time.time()
        r = server.tool("maa_goto", {"target": g.HOME_PAGE, "intent": "计时"})
        print("goto home: %.2fs ok=%s steps=%s page=%s"
              % (time.time() - t0, r.get("ok"), r.get("steps"), r.get("page")))
        for row in r.get("trail") or []:
            print("   %-24s -%s-> %-24s ok=%s"
                  % (row.get("from"), row.get("button"), row.get("page_after"), row.get("ok")))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
