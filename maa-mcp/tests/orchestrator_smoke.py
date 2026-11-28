"""最小编排冒烟：验证 mcp v1(FastMCP) + 客户端 stdio 往返真的可用。

用法：F:\\Project\\maaproject\\.venv-orchestrator\\Scripts\\python.exe maa-mcp\\tests\\orchestrator_smoke.py
退出码 0 成功 / 1 失败 / 2 缺依赖。

它不是业务代码，只回答一个问题：装好的包能不能跑起「一个 server + 一个 client」。
"""

import asyncio
import sys

try:
    from mcp.server.fastmcp import FastMCP
    import mcp
except Exception as exc:  # pragma: no cover
    print("orchestrator_smoke: SKIP - mcp v1 API unavailable: %s" % exc, file=sys.stderr)
    raise SystemExit(2)

failures = []


def check(cond, what):
    if cond:
        print("ok   %s" % what)
    else:
        print("FAIL %s" % what)
        failures.append(what)


def build_server() -> FastMCP:
    app = FastMCP("maa-orchestrator-smoke")

    @app.tool()
    def echo(text: str) -> str:
        """原样返回，用于验证 tools/call 往返。"""
        return "echo:" + text

    @app.tool()
    def add(a: int, b: int) -> int:
        """整数相加，验证类型 schema。"""
        return a + b

    return app


async def run_client(server_path: str) -> int:
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client

    params = StdioServerParameters(command=sys.executable, args=[server_path])
    async with stdio_client(params) as (read, write):
        async with ClientSession(read, write) as session:
            await session.initialize()
            tools = await session.list_tools()
            names = sorted(t.name for t in tools.tools)
            check(names == ["add", "echo"], "list_tools == %s" % names)

            res = await session.call_tool("echo", {"text": "hi"})
            text = "".join(getattr(c, "text", "") for c in res.content)
            check(text == "echo:hi", "call echo -> %r" % text)

            res = await session.call_tool("add", {"a": 2, "b": 3})
            text = "".join(getattr(c, "text", "") for c in res.content)
            check(text.strip() == "5", "call add(2,3) -> %r" % text)
    return 0


def main() -> int:
    print("mcp version:", getattr(mcp, "__version__", "unknown"))
    app = build_server()
    check(app.name == "maa-orchestrator-smoke", "FastMCP constructed")

    # 在进程内跑一个 stdio server，再让客户端连它——证明包与运行时都可用。
    # 注意：runner 必须写在本目录（而不是 %TEMP%），因为子进程的 sys.path[0]
    # 是脚本所在目录，而 %TEMP% 里可能有无关的同名 stdlib 影子（实测见过
    # %TEMP%\struct.py 覆盖内置 struct，导致 base64 import 崩溃）。
    import os

    runner = os.path.join(os.path.dirname(os.path.abspath(__file__)), "_orchestrator_smoke_server.py")
    with open(runner, "w", encoding="utf-8") as f:
        f.write(
            "import sys\n"
            "sys.path.insert(0, %r)\n" % os.path.dirname(os.path.abspath(__file__)) +
            "from orchestrator_smoke import build_server\n"
            "build_server().run(transport='stdio')\n"
        )

    try:
        asyncio.run(run_client(runner))
    except Exception as exc:
        check(False, "client round-trip raised %s: %s" % (type(exc).__name__, exc))
    finally:
        try:
            os.remove(runner)
        except OSError:
            pass

    if failures:
        print("\norchestrator_smoke: %d FAILURE(S)" % len(failures))
        return 1
    print("\norchestrator_smoke: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
