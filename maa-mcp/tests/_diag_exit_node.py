"""单独量「退出演习准备页」这个本地节点：命中/耗时/落页。"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        print("before =", server.tool("maa_page", {}).get("page"))
        t0 = time.time()
        r = server.tool("maa_click_node", {"node": "ALAS_EXERCISE_BACK_TO_LIST",
                                           "intent": "退出演习", "timeout_ms": 3000})
        print("click_node %.2fs -> %s" % (time.time() - t0, json.dumps(r, ensure_ascii=False)[:300]))
        time.sleep(1)
        print("after  =", server.tool("maa_page", {}).get("page"))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
