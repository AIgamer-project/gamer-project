# -*- coding: utf-8 -*-
"""模块沙箱：把"模块可以碰 adb"这件事变成技术上做不到。

契约规定设备动作只能走宿主 device.* RPC。模块在开始执行任务前调用 forbid_shell()，
之后任何 subprocess / os.system 调用都会抛 RuntimeError。
需要放开（例如模块自己要拉起一个子服务）就设 MODULE_ALLOW_SUBPROCESS=1。
"""
import os


def forbid_shell():
    if os.environ.get("MODULE_ALLOW_SUBPROCESS"):
        return False
    import subprocess

    def deny(*args, **kwargs):
        raise RuntimeError("模块不得直接调外部进程（设备动作必须走宿主 device.* RPC）")

    for name in ("Popen", "run", "call", "check_call", "check_output"):
        setattr(subprocess, name, deny)
    os.system = deny
    os.popen = deny
    return True
