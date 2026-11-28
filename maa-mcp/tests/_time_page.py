"""量设备当前 classify(maa_page) 的真实耗时——任务里入口/收尾各一次，不进四段统计。"""

import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402


def main():
    server = g.Server()
    try:
        for i in range(3):
            t0 = time.time()
            r = server.tool("maa_page", {})
            print("page#%d %.2fs -> %s (capture=%s classify=%s)"
                  % (i, time.time() - t0, r.get("page"), r.get("capture_ms"), r.get("classify_ms")))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
