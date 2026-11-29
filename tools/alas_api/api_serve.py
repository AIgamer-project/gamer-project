# -*- coding: utf-8 -*-
"""ALAS 启动器（加装版）：和 gui.py 等价，但 app 里多挂了 /api/*。

    toolkit\\python.exe api_serve.py --port 22267 --electron
    toolkit\\python.exe api_serve.py --port 22267            (浏览器版)

与 gui.py 的差别只有一处：把 "module.webui.app:app" 换成 "api_addon:app"。
不修改 ALAS 任何原有文件，因此 git pull 不会冲突。
"""
import argparse
import asyncio
import sys

ALAS_ROOT = __file__.rsplit("\\", 1)[0]
if ALAS_ROOT not in sys.path:
    sys.path.insert(0, ALAS_ROOT)

import uvicorn  # noqa: E402

from module.logger import logger  # noqa: E402
from module.webui.setting import State  # noqa: E402


def main():
    if sys.platform.startswith("win"):
        asyncio.set_event_loop_policy(asyncio.WindowsProactorEventLoopPolicy())

    parser = argparse.ArgumentParser(description="Alas web service (with api)")
    parser.add_argument("--host", type=str)
    parser.add_argument("-p", "--port", type=int)
    parser.add_argument("--electron", action="store_true")
    parser.add_argument("--run", nargs="+", type=str)
    args, _ = parser.parse_known_args()

    host = args.host or State.deploy_config.WebuiHost or "0.0.0.0"
    port = args.port or int(State.deploy_config.WebuiPort) or 22267
    State.electron = args.electron

    logger.hr("Launcher config (api addon)")
    logger.attr("Host", host)
    logger.attr("Port", port)
    logger.attr("Electron", args.electron)

    if State.electron:
        from module.logger import console_hdlr
        logger.removeHandler(console_hdlr)

    uvicorn.run("api_addon:app", host=host, port=port, factory=True)


if __name__ == "__main__":
    main()
