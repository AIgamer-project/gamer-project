"""看「每日挑战」按钮为什么点不到：node 的模板/ROI 与真实识别分数。"""

import json
import sys

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_UI_CAMPAIGN_MENU_GOTO_DAILY"


def main():
    server = g.Server()
    try:
        print("page =", server.tool("maa_page", {}).get("page"))
        click = server.tool("maa_click_node", {"node": NODE, "intent": "诊断", "timeout_ms": 3000})
        print("click_node:", json.dumps(click, ensure_ascii=False)[:400])
    except SystemExit as exc:
        print("click_node 报错:", exc)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
