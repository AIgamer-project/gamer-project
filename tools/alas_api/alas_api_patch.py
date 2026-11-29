# -*- coding: utf-8 -*-
"""启动钩子：只在本进程是 gui.py 时，把 api_addon 的路由挂进 ALAS 的 WebUI app。

安装方式（不改 ALAS 任何原有文件）：
  1) 本文件放到 ALAS 根目录；
  2) 在 toolkit\\Lib\\site-packages 下放一个 alas_api.pth，内容一行：import alas_api_patch

原理：Python 启动时会执行 .pth 里的 import，此时把 module.webui.app.app 包一层，
uvicorn 随后用 factory=True 调到的就是我们包装过的版本 => /api/* 与界面同进程、同状态。
不是 gui.py 的进程（比如我自己的脚本）直接跳过，不做任何事。
"""
import os
import sys


def _is_gui_process():
    joined = " ".join(sys.argv).replace("\\", "/")
    # gui.py 本体，以及 uvicorn 派出来的 fork 子进程（真正跑 webui 的是它）
    return ("gui.py" in joined) or ("multiprocessing-fork" in joined)


def _patch():
    root = os.path.dirname(os.path.abspath(__file__))
    if root not in sys.path:
        sys.path.insert(0, root)
    from module.webui import app as _mod  # noqa: WPS433

    original = getattr(_mod, "app", None)
    if original is None or getattr(original, "_alas_api_patched", False):
        return

    def patched():
        api = original()
        try:
            from api_addon import install
            install(api)
            _dbg("install_ok routes=%d" % len(getattr(api.router, "routes", [])))
        except Exception:
            import traceback
            _dbg("install_failed\n" + traceback.format_exc())
        return api

    patched._alas_api_patched = True
    _mod.app = patched

    # 总览页每 12 秒自动重载：pywebio 不会把 API 造成的状态变化推给已打开的页面
    try:
        from module.webui.app import AlasGUI
        orig_overview = AlasGUI.alas_overview
        if not getattr(orig_overview, "_auto_reload", False):
            def overview(self, *args, **kwargs):
                result = orig_overview(self, *args, **kwargs)
                try:
                    import asyncio
                    from pywebio.session import run_async, run_js

                    async def _later():
                        await asyncio.sleep(12)
                        run_js("location.reload()")

                    run_async(_later())
                except Exception:
                    pass
                return result

            overview._auto_reload = True
            AlasGUI.alas_overview = overview
    except Exception:
        pass


def _dbg(msg):
    try:
        with open(r"D:\project\_xfer\hook_debug.log", "a", encoding="utf-8") as fp:
            fp.write(msg + "\n")
    except Exception:
        pass


if _is_gui_process():
    try:
        _patch()
    except Exception:
        import traceback
        _dbg("patch_failed\n" + traceback.format_exc())
