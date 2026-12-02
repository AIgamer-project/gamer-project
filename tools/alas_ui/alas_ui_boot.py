# -*- coding: utf-8 -*-
"""启动钩子：让 ALAS 加载「我们重写的 UI」而不是它自己那份 module/webui。

模型（用户定的）：
  - 我们的重写 UI 是**独立目录**，不覆盖 ALAS 的 module/webui；
  - ALAS 更新照常 git pull，不产生冲突（我们从没改过它的文件）；
  - 运行时把 module.webui 包的 __path__ 指向我们的目录 → 上游那份等于不执行。

兼容自检：包目录或关键模块缺失时，什么都不做（回退原生 UI），并写日志，绝不白屏。
"""
import os
import sys
import types

FORK_DIR = r"D:\project\maaproject\tools\alas_ui\webui"
ALAS_ROOT = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
DEBUG = r"D:\project\_xfer\hook_debug.log"


def _dbg(msg):
    try:
        with open(DEBUG, "a", encoding="utf-8") as fp:
            fp.write(msg.rstrip() + "\n")
    except Exception:
        pass


def _install_fork():
    if ALAS_ROOT not in sys.path:
        sys.path.insert(0, ALAS_ROOT)
    if not os.path.isdir(FORK_DIR) or not os.path.exists(os.path.join(FORK_DIR, "app.py")):
        _dbg("fork_missing=%s" % FORK_DIR)
        return False

    import module  # ALAS 的父包

    pkg = types.ModuleType("module.webui")
    pkg.__path__ = [FORK_DIR]          # 关键：子模块全部从我们的目录加载
    pkg.__package__ = "module.webui"
    pkg.__file__ = os.path.join(FORK_DIR, "__init__.py")

    # 执行我们自己的 __init__.py（如果有），让包级初始化生效
    init = pkg.__file__
    if os.path.exists(init):
        try:
            with open(init, encoding="utf-8") as fp:
                exec(compile(fp.read(), init, "exec"), pkg.__dict__)
        except Exception:
            _dbg("fork_init_failed")

    sys.modules["module.webui"] = pkg
    setattr(module, "webui", pkg)

    # 预导入 app，确认可用（不可用就撤回，回到原生）
    try:
        from module.webui import app as _app  # noqa: F401
        _dbg("fork_loaded from=%s" % getattr(_app, "__file__", "?"))
        return True
    except Exception:
        import traceback
        _dbg("fork_import_failed\n" + traceback.format_exc())
        del sys.modules["module.webui"]
        return False


def _install_api():
    try:
        from module.webui import app as _mod
        original = getattr(_mod, "app", None)
        if original is None or getattr(original, "_alas_api_patched", False):
            return
        root = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
        if root not in sys.path:
            sys.path.insert(0, root)

        def patched():
            api = original()
            try:
                from api_addon import install
                install(api)
            except Exception:
                import traceback
                _dbg("api_install_failed\n" + traceback.format_exc())
            return api

        patched._alas_api_patched = True
        _mod.app = patched
        _dbg("api_wrapped")
    except Exception:
        import traceback
        _dbg("api_wrap_failed\n" + traceback.format_exc())


def _is_server_process():
    joined = " ".join(sys.argv).replace("\\", "/")
    return ("gui.py" in joined) or ("multiprocessing-fork" in joined)


_dbg("boot argv=%r server=%s" % (sys.argv, _is_server_process()))

if _is_server_process():
    try:
        _install_fork()
    except Exception:
        import traceback
        _dbg("fork_failed\n" + traceback.format_exc())
    _install_api()
