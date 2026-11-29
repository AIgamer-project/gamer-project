# -*- coding: utf-8 -*-
"""桥的路径与设备参数集中在这里，别再散落硬编码。

优先级：显式参数 > 环境变量 > 仓库内 alas/ > 旧版 cangku 路径。
ALAS 把配置硬编码在 python 模块里，桥不改它一行，只把 device 层换掉：
这也是"运行时路线"存在的原因——数据化不了的部分，就跑它本体。
"""
import json
import os

BRIDGE_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(BRIDGE_DIR, "..", ".."))

_LEGACY_ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"


def alas_root(explicit=None):
    candidates = [explicit,
                  os.environ.get("ALAS_ROOT"),
                  os.path.join(REPO_ROOT, "alas"),
                  _LEGACY_ALAS]
    for c in candidates:
        if c and os.path.isfile(os.path.join(c, "alas.py")):
            return os.path.abspath(c)
    return _LEGACY_ALAS  # 交给调用方报错


def defaults():
    return {
        "alas_root": alas_root(),
        # 默认取仓库 runtime/adb（有则用），否则常见 MuMu 安装路径
        "adb": os.environ.get("ALAS_ADB") or r"D:\MuMu Player 12\nx_main\adb.exe",
        "serial": os.environ.get("ALAS_SERIAL") or "127.0.0.1:16384",
        "package": os.environ.get("ALAS_PACKAGE") or "com.bilibili.azurlane",
        "activity": os.environ.get("ALAS_ACTIVITY") or "com.manjuu.azurlane.MainActivity",
        "config": os.environ.get("ALAS_CONFIG") or "bridge",
        "resolution": (1280, 720),
    }


def install_shims():
    """兜平 ALAS 0.4.8 与当代依赖库的 import 形状差异。

    桥从不实例化真实的 ALAS Device，这些模块只要"能 import"即可：
      - ALAS 期望 `uiautomator2.init` 子模块（现代版本已移除）；
      - 若还有别的形状差异，同样在这里补，而不是去 pin 一堆旧版本。
    """
    import sys
    import tempfile
    import types

    import logging

    try:
        import uiautomator2 as u2
    except Exception:
        return

    if not hasattr(u2, "logger"):
        u2.logger = logging.getLogger("uiautomator2")
    if not hasattr(u2, "version"):
        u2.version = types.SimpleNamespace(__atx_agent_version__="")
    if not hasattr(u2, "init"):
        mod = types.ModuleType("uiautomator2.init")
        mod.appdir = os.path.join(tempfile.gettempdir(), "uiautomator2cache")
        mod.GITHUB_BASEURL = ""
        mod.setup_logger = lambda *a, **k: u2.logger

        class Initer(object):
            """ALAS 只做 PatchedIniter(u2.init.Initer) 的基类，从不真的初始化设备。"""
            abis = []

            def __init__(self, *args, **kwargs):
                pass

        mod.Initer = Initer
        u2.init = mod
        sys.modules.setdefault("uiautomator2.init", mod)


def ensure_bridge_config(conf, template="template.json"):
    """生成/刷新 ALAS 侧配置 config/bridge.json。

    ALAS 的任务参数全从这份配置读，所以桥不用逐项 setattr（那样会回退默认值）。
    ScreenshotMethod 固定 ADB：nemu_ipc 在 MuMu 12 上常失效；控制方式保持 MaaTouch。
    """
    cfg_dir = os.path.join(conf["alas_root"], "config")
    tpl = os.path.join(cfg_dir, template)
    dst = os.path.join(cfg_dir, conf["config"] + ".json")
    if not os.path.isfile(tpl):
        return None, "缺少模板 %s" % tpl
    with open(tpl, encoding="utf-8") as fp:
        data = json.load(fp)
    emu = data.setdefault("Alas", {}).setdefault("Emulator", {})
    emu["Serial"] = conf["serial"]
    emu["PackageName"] = conf["package"]
    emu["ScreenshotMethod"] = "ADB"
    emu.setdefault("ControlMethod", "MaaTouch")
    with open(dst, "w", encoding="utf-8") as fp:
        json.dump(data, fp, ensure_ascii=False, indent=2)
    return dst, None
