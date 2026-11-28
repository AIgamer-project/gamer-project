"""诊断：TASK_DAILY_OPEN 第 2 步失败，是模板过期还是流程变了。

从当前页出发 → goto page_campaign_menu → 截图 → 手动点「每日挑战」→ 看落点页面。
"""

import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

DAILY_BTN = (861, 662)


def main():
    server = g.Server()
    try:
        nav = server.tool("maa_goto", {"target": "page_campaign_menu", "intent": "诊断"})
        print("goto ok=%s page=%s steps=%s" % (nav.get("ok"), nav.get("page"), nav.get("steps")))
        shot = server.tool("maa_screenshot", {"save": True})
        print("shot =", shot.get("path") or shot.get("file") or shot)
        if nav.get("page") != "page_campaign_menu":
            print("未落到 page_campaign_menu，停止诊断")
            return 1
        server.tool("maa_click", {"x": DAILY_BTN[0], "y": DAILY_BTN[1]})
        time.sleep(3)
        info = server.tool("maa_page", {})
        print("点「每日挑战」后 page = %s node=%s score=%.3f"
              % (info.get("page"), info.get("node"), info.get("score") or 0))
        shot2 = server.tool("maa_screenshot", {"save": True})
        print("shot2 =", shot2.get("path") or shot2.get("file") or shot2)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
