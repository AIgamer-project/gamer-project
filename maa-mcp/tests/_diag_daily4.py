"""在 page_campaign_menu 上直接点该节点，看模板到底有没有过期。"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_UI_CAMPAIGN_MENU_GOTO_DAILY"


def main():
    server = g.Server()
    try:
        print("page =", server.tool("maa_page", {}).get("page"))
        r = server.tool("maa_click_node", {"node": NODE, "intent": "验证模板", "timeout_ms": 3000})
        print("hit=%s score=%.3f box=%s clicked=%s"
              % (r.get("hit"), r.get("score") or 0, r.get("box"), r.get("clicked")))
        time.sleep(3)
        print("page_after =", server.tool("maa_page", {}).get("page"))
    except SystemExit as exc:
        print("err:", exc)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
