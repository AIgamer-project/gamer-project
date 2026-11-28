"""拆开 probe 的 432ms：MaaFramework pipeline 默认 pre_delay/post_delay 是不是主因？

同一个单节点 DoNothing，只改 pre_delay / post_delay：
  A. 默认（框架默认值）
  B. pre_delay=0, post_delay=0
再叠加 timeout 与其他字段，定位剩余部分。

需要设备在线。
"""

import statistics
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE"


def timed(server, override, n):
    times = []

    def call():
        return server.tool("maa_run_task", {
            "entry": NODE,
            "pipeline_override": {NODE: override},
            "timeout_ms": 5000,
        })

    call()
    for _ in range(n):
        t0 = time.perf_counter()
        call()
        times.append((time.perf_counter() - t0) * 1000.0)
    times.sort()
    return statistics.median(times), times[int(len(times) * 0.9)], times[0]


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    server = g.Server()
    try:
        if g.page(server).get("page") != g.HOME_PAGE:
            g.go_home(server)

        variants = [
            ("A 默认（DoNothing/timeout1500）", {"action": "DoNothing", "timeout": 1500}),
            ("B pre/post=0", {"action": "DoNothing", "timeout": 1500,
                              "pre_delay": 0, "post_delay": 0}),
            ("C pre/post=0 + timeout=200", {"action": "DoNothing", "timeout": 200,
                                            "pre_delay": 0, "post_delay": 0}),
            ("D pre=0 only", {"action": "DoNothing", "timeout": 1500,
                              "pre_delay": 0}),
            ("E post=0 only", {"action": "DoNothing", "timeout": 1500,
                               "post_delay": 0}),
        ]
        for label, override in variants:
            med, p90, mn = timed(server, override, n)
            print("%-32s p50=%-6.0f p90=%-6.0f min=%.0f" % (label, med, p90, mn))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
