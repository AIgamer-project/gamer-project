"""判定 maa_click 是否按截图坐标自动换算：点返回箭头（截图 48,48）后等 3s 再判页。"""

import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        print("before =", server.tool("maa_page", {}).get("page"))
        r = server.tool("maa_click", {"x": 48, "y": 48})
        print("clicked =", r.get("clicked"))
        time.sleep(3)
        print("after  =", server.tool("maa_page", {}).get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
