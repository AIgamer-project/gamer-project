"""验证 maa_click 的坐标空间：文档说用截图坐标，实测是否按设备像素。"""

import sys

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        print("before =", server.tool("maa_page", {}).get("page"))
        # 返回箭头：截图坐标 (48,48)，设备坐标 (72,72)
        r = server.tool("maa_click", {"x": 72, "y": 72})
        print("maa_click(72,72) ->", r.get("clicked"))
        after = server.tool("maa_page", {})
        print("after  =", after.get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
