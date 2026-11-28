"""trust_prev_page 的真实 A/B（设备在线时跑到，离线自动跳过）。"""

import json
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

TASK = "TASK_EXERCISE_PREPARE"


def run(server, trust):
    info = g.page(server)
    if info.get("page") != g.HOME_PAGE:
        g.go_home(server)
    server.tool("maa_trace", {"action": "begin", "intent": "ab trust=%s" % trust})
    result = server.tool("maa_task", {"id": TASK, "trust_prev_page": trust, "intent": "ab"})
    server.tool("maa_trace", {"action": "end"})
    return result


def main():
    server = g.Server()
    try:
        for trust in (False, True):
            result = run(server, trust)
            print("trust=%-5s ok=%s page=%s steps=%s outcome=%s" % (
                trust, result.get("ok"), result.get("page"), result.get("steps"),
                result.get("outcome")))
            time.sleep(1)
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
