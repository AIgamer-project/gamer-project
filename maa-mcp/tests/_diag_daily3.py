"""点「每日挑战」并用 maa_screenshot 立刻取证（框架负责坐标换算）。"""

import sys

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        before = server.tool("maa_page", {})
        print("before page =", before.get("page"))
        r = server.tool("maa_click", {"x": 861, "y": 662})
        print("click ->", r)
        shot = server.tool("maa_screenshot", {"save": True})
        print("shot =", shot.get("path"))
        after = server.tool("maa_page", {})
        print("after page =", after.get("page"), "score=%.3f" % (after.get("score") or 0))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
