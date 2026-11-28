"""拆开 probe_node 的 437ms：是识别贵，还是 PipelineTask 通道贵？

三条路对同一节点做同一件事，各测 N 次：
  A. maa_run_task   单节点 DoNothing  → 走 PipelineTask（probe_node 用的就是这条）
  B. maa_recognize  TemplateMatch+图 → 截图 + PostRecognition 直连
  C. maa_page       53 页全量 classify → 对照

用法：python maa-mcp/tests/probe_cost_split.py [N]
需要设备在线（127.0.0.1:16384）。
"""

import statistics
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

NODE = "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE"


def median_ms(server, fn, n):
    times = []
    fn()  # 预热
    for _ in range(n):
        t0 = time.perf_counter()
        fn()
        times.append((time.perf_counter() - t0) * 1000.0)
    times.sort()
    return statistics.median(times), times[int(len(times) * 0.9)], times[0]


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 7
    server = g.Server()
    try:
        info = g.page(server)
        print("page = %s" % info.get("page"))
        if info.get("page") != g.HOME_PAGE:
            g.go_home(server)

        a_med, a_p90, a_min = median_ms(server, lambda: server.tool(
            "maa_run_task", {
                "entry": NODE,
                "pipeline_override": {NODE: {"action": "DoNothing", "timeout": 1500}},
                "timeout_ms": 5000,
            }), n)
        print("A maa_run_task 单节点  p50=%.0f p90=%.0f min=%.0f" % (a_med, a_p90, a_min))

        def recognize():
            return server.tool("maa_recognize", {
                "type": "TemplateMatch",
                "param": {"template": ["ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE.png"],
                          "threshold": 0.8},
            })
        try:
            b_med, b_p90, b_min = median_ms(server, recognize, n)
            print("B maa_recognize 单模板  p50=%.0f p90=%.0f min=%.0f" % (b_med, b_p90, b_min))
        except SystemExit as exc:
            print("B maa_recognize 失败: %s" % exc)
            b_med = None

        c_med, c_p90, c_min = median_ms(server, lambda: g.page(server), n)
        print("C maa_page 53 页     p50=%.0f p90=%.0f min=%.0f" % (c_med, c_p90, c_min))

        print()
        print("A - C = %.0f ms  ← 单节点 probe 比 53 页全量分类多花的部分(PipelineTask 通道开销)"
              % (a_med - c_med))
        if b_med:
            print("A - B = %.0f ms  ← 同一节点走 PipelineTask 比走 PostRecognition 多花的部分"
                  % (a_med - b_med))
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
