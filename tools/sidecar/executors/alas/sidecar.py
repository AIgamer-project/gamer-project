# -*- coding: utf-8 -*-
"""ALAS 侧车：把 ALAS 本体当扩展跑，设备动作全部走宿主 RPC。

侧车不 import adb、不 subprocess、不碰台账——那都是宿主的职责（见 docs/plugin-contract.md）。
"""
import os
import queue
import sys
import threading
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(HERE, "..", ".."))          # tools/sidecar
sys.path.insert(0, os.path.join(REPO, "tools", "bridge"))   # bridge_conf / registry / alas_stub

import protocol as P                  # noqa: E402
import bridge_conf                    # noqa: E402

if os.environ.get("SIDECAR_STACK_DUMP"):
    import faulthandler
    faulthandler.dump_traceback_later(float(os.environ["SIDECAR_STACK_DUMP"]), repeat=True)

PROTO_OUT = sys.stdout
sys.stdout = sys.stderr               # ALAS 的 print 不许污染协议通道

# 在起 stdin 读线程之前把重库装好：Windows 上"另一线程阻塞读 + 后到 DLL 装载"
# 会触发装载锁死锁（实测 numpy import 卡 20s+），预热就没有这个窗口。
import base64                           # noqa: E402
import io                               # noqa: E402
import numpy as np                      # noqa: E402
from PIL import Image                   # noqa: E402


class Rpc(object):
    def __init__(self):
        self.inbox = queue.Queue()
        self.pending = {}
        self.lock = threading.Lock()
        self.ids = P.Ids("p")
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        for raw in sys.stdin.buffer:
            msg = P.decode(raw.decode("utf-8", "replace").strip())
            if msg is None:
                continue
            if msg.get("t") == "res":
                with self.lock:
                    slot = self.pending.pop(msg.get("id"), None)
                if slot is not None:
                    slot["msg"] = msg
                    slot["event"].set()
            elif msg.get("t") == "req":
                self.inbox.put(msg)

    def call(self, op, timeout=60, **params):
        rid = self.ids.next()
        slot = {"event": threading.Event(), "msg": None}
        with self.lock:
            self.pending[rid] = slot
        trace = bool(os.environ.get("SIDECAR_RPC_TRACE"))
        if trace:
            print("[rpc] -> %s %s" % (op, rid), file=sys.stderr, flush=True)
        PROTO_OUT.write(P.encode({"t": "req", "id": rid, "op": op, "params": params}).decode())
        PROTO_OUT.flush()
        if not slot["event"].wait(timeout):
            raise RuntimeError("rpc timeout: %s" % op)
        if trace:
            print("[rpc] <- %s" % rid, file=sys.stderr, flush=True)
        msg = slot["msg"]
        if not msg.get("ok"):
            raise RuntimeError(msg.get("error") or ("rpc failed: %s" % op))
        return msg.get("result") or {}


class RpcDevice(object):
    """鸭子类型 device：只做 RPC，不做设备。"""

    THROTTLE = 0.35
    SETTLE = 1.0

    def __init__(self, rpc, dry=False):
        self.rpc = rpc
        self.dry = dry
        self.actions = []
        self.screenshot_count = 0
        self.last_grab = 0.0
        self.needs_fresh = True
        self.click_record = {}
        self.stuck_record = []
        self.sleep_cap = 0.35
        self.image = None
        # ALAS 的 ModuleBase 直接读这些属性（StubDevice 里有，这里必须对齐）
        self.has_cached_image = True
        self.screenshot_interval = 0
        self.shot_provider = None

    # ---- 截图 ----
    def _grab(self):
        """用 PIL 解码而不是 cv2：侧车进程里 cv2 的延迟 import 会卡死在 importlib，
        而 ALAS 只需要一个 RGB numpy 数组。"""
        payload = self.rpc.call("device.screenshot")
        raw = base64.b64decode(payload["png_b64"])
        img = Image.open(io.BytesIO(raw)).convert("RGB")
        return np.array(img)

    def screenshot(self, *args, **kwargs):
        self.screenshot_count += 1
        now = time.time()
        if self.image is None or self.needs_fresh or (now - self.last_grab) >= self.THROTTLE:
            self.image = self._grab()
            self.last_grab = now
            self.needs_fresh = False
        return self.image

    # ---- 动作 ----
    def _center(self, button):
        bt = getattr(button, "button", None)
        if bt is None:
            return None
        x1, y1, x2, y2 = bt
        return (int((x1 + x2) / 2), int((y1 + y2) / 2))

    def click(self, button, *args, **kwargs):
        xy = self._center(button)
        name = getattr(button, "name", None)
        if xy is None:
            raise RuntimeError("button 没有坐标: %r" % (name,))
        res = self.rpc.call("device.click", xy=list(xy))
        self.actions.append({"type": "click", "name": name, "xy": list(xy)})
        print("[sidecar] %.1fs CLICK %-28s %s" % (time.time() % 1000, name, xy), file=sys.stderr)
        time.sleep(self.SETTLE)
        self.needs_fresh = True
        return res

    def multi_click(self, button, times, *args, **kwargs):
        return [self.click(button) for _ in range(int(times or 1))]

    def long_click(self, button, duration=1.0, *args, **kwargs):
        return self.click(button)

    def drag(self, p1, p2, speed=1.0, *args, **kwargs):
        self.rpc.call("device.swipe", **{"from": list(p1), "to": list(p2), "ms": 400})
        self.actions.append({"type": "drag", "from": list(p1), "to": list(p2)})
        time.sleep(self.SETTLE)
        self.needs_fresh = True
        return True

    def swipe_vector(self, *args, **kwargs):
        v = kwargs.get("vector") or [0, -300]
        origin = [640, 400]
        target = [origin[0] + int(v[0]), origin[1] + int(v[1])]
        return self.drag(origin, target)

    def swipe(self, *args, **kwargs):
        return True

    # ---- 记录（ALAS 防卡死用）----
    def click_record_add(self, button):
        self.click_record[getattr(button, "name", str(button))] = time.time()

    def click_record_clear(self):
        self.click_record.clear()

    def click_record_remove(self, button):
        self.click_record.pop(getattr(button, "name", str(button)), None)

    def click_record_check(self):
        return False

    def stuck_record_add(self, button):
        self.stuck_record.append(getattr(button, "name", None))

    def stuck_record_clear(self):
        self.stuck_record.clear()

    def stuck_record_check(self):
        return False

    # ---- 生命周期：交给宿主 ----
    def app_stop(self, *a, **k):
        self.rpc.call("device.app", action="stop")
        return True

    def app_start(self, *a, **k):
        self.rpc.call("device.app", action="start")
        return True

    def app_is_running(self, *a, **k):
        return bool(self.rpc.call("device.app", action="running").get("running"))

    def get_orientation(self):
        return 1

    def screenshot_interval_set(self, interval=None):
        return None

    def save_screenshot(self, *a, **k):
        return None

    def sleep(self, seconds=0):
        try:
            time.sleep(min(max(float(seconds), 0), self.sleep_cap))
        except Exception:
            pass

    @property
    def hierarchy(self):
        raise NotImplementedError("侧车只支持图像识别")

    def dump_hierarchy(self):
        raise NotImplementedError("侧车只支持图像识别")


def instantiate(cls, cfg, dev):
    for kwargs in ({"config": cfg, "device": dev}, {"config": cfg, "device": dev, "task": None},
                   {"config": cfg}):
        try:
            obj = cls(**kwargs)
            obj.device = dev
            return obj
        except TypeError:
            continue
    obj = cls.__new__(cls)
    obj.config, obj.device, obj.interval_timer = cfg, dev, {}
    return obj


# ---- 启动期预热：必须在创建读线程之前把 ALAS 的 import 链走完 ----
# Windows 上"阻塞读线程 + 后到 DLL/import 装载"会触发装载锁死锁（实测 numpy 卡 20s+，
# ALAS 的任务模块同理）。预热后，运行期只剩实例化和跑任务。
_PRE = {}
try:
    bridge_conf.install_shims()
    _CONF = bridge_conf.defaults()
    sys.path.insert(0, _CONF["alas_root"])
    os.chdir(_CONF["alas_root"])
    bridge_conf.ensure_bridge_config(_CONF)
    import registry as _REG                       # noqa: E402
    from module.config.config import AzurLaneConfig  # noqa: E402
    from module.exception import GamePageUnknownError  # noqa: E402
    from module.handler.login import LoginHandler   # noqa: E402
    from module.ui.ui import UI                     # noqa: E402
    _PRE.update({"conf": _CONF, "registry": _REG, "cfg_cls": AzurLaneConfig,
                 "LoginHandler": LoginHandler, "UI": UI,
                 "GamePageUnknownError": GamePageUnknownError})
    _TASKS = _REG.load(_CONF["alas_root"])
    _task_env = os.environ.get("SIDECAR_TASK") or os.environ.get("PLUGIN_TASK") or ""
    if _task_env in _TASKS:                      # 任务模块也预热（导入链最重的一步）
        _mod_path, _cls_name = _TASKS[_task_env]
        _PRE["mod"] = __import__(_mod_path, fromlist=[_cls_name])
        _PRE["task_env"] = _task_env
    print("[sidecar] preload ok (ui/login/config/task=%s)" % _task_env, file=sys.stderr, flush=True)
except Exception as exc:                          # 预热失败不致命：运行期再试
    print("[sidecar] preload failed: %s: %s" % (type(exc).__name__, exc), file=sys.stderr, flush=True)


from sandbox import forbid_shell  # noqa: E402  契约：设备动作只能走宿主 RPC


def main():
    insert_marker_unused = None
    rpc = Rpc()
    manifest_tasks = []
    try:
        manifest = __import__("json").load(open(os.path.join(HERE, "manifest.json"), encoding="utf-8"))
        manifest_tasks = manifest.get("tasks") or []
    except Exception:
        pass

    while True:
        msg = rpc.inbox.get()
        op = msg.get("op")
        rid = msg.get("id")
        if op == "cancel":
            PROTO_OUT.write(P.encode(P.res(rid, True, {"cancelled": True})).decode())
            PROTO_OUT.flush()
            continue
        if op != "run":
            PROTO_OUT.write(P.encode(P.res(rid, False, None, "unknown op %s" % op)).decode())
            PROTO_OUT.flush()
            continue

        task = msg.get("task") or ""
        t0 = time.time()
        out = {"task": task, "ok": False, "steps": 0, "error": None}
        def stage(name):
            print("[stage] %s %.1fs" % (name, time.time() - t0), file=sys.stderr, flush=True)

        try:
            stage("preloaded")
            conf = dict(_PRE.get("conf") or bridge_conf.defaults())
            # 多开：每个实例读自己的配置（Serial/参数互不串）
            if os.environ.get("INSTANCE_CONFIG"):
                conf["config"] = os.environ["INSTANCE_CONFIG"]
                bridge_conf.ensure_bridge_config(conf)
            sys.path.insert(0, conf["alas_root"])
            os.chdir(conf["alas_root"])
            _reg = _PRE.get("registry")
            if _reg is None:
                import registry as _reg     # 兜底：预热失败时再试一次
            AzurLaneConfig = _PRE.get("cfg_cls")
            if AzurLaneConfig is None:
                from module.config.config import AzurLaneConfig
            tasks = _reg.load(conf["alas_root"])
            if task not in tasks:
                raise RuntimeError("unknown task %s（侧车任务表 %d 个）" % (task, len(tasks)))
            mod_path, cls_name = tasks[task]

            dry = bool((msg.get("params") or {}).get("dry"))
            stage("before-device")
            dev = RpcDevice(rpc, dry=dry)
            dev.screenshot()
            stage("device-ok")
            cfg = AzurLaneConfig(conf["config"], task=_reg.config_task(task))
            stage("cfg-ok")
            mod = _PRE.get("mod") if _PRE.get("task_env") == task else None
            if mod is None:
                mod = __import__(mod_path, fromlist=[cls_name])
            obj = instantiate(getattr(mod, cls_name), cfg, dev)
            stage("task-instantiated")

            # 前置：与 ALAS 调度器一致，先确保在主界面
            GamePageUnknownError = _PRE.get("GamePageUnknownError")
            if GamePageUnknownError is None:
                from module.exception import GamePageUnknownError
            LoginHandler = _PRE.get("LoginHandler")
            if LoginHandler is None:
                from module.handler.login import LoginHandler
            UI = _PRE.get("UI")
            if UI is None:
                from module.ui.ui import UI
            try:
                ui = UI(cfg, device=dev)
                if dev.app_is_running():
                    ui.ui_goto_main()
                else:
                    LoginHandler(cfg, device=dev).app_start()
            except GamePageUnknownError:
                LoginHandler(cfg, device=dev).app_restart()
                UI(cfg, device=dev).ui_goto_main()
            except Exception as exc:
                print("[sidecar] prep failed: %s: %s" % (type(exc).__name__, exc), file=sys.stderr)

            stage("before-run")
            forbid_shell()          # 到这里之后，侧车再也调不到 adb/subprocess
            obj.run()
            stage("run-done")
            out["ok"] = True
        except Exception as exc:
            out["error"] = "%s: %s" % (type(exc).__name__, exc)
            out["trace"] = traceback.format_exc().splitlines()[-6:]
        out["steps"] = len(getattr(locals().get("dev", None), "actions", []) or [])
        out["elapsed_s"] = round(time.time() - t0, 1)
        PROTO_OUT.write(P.encode(P.res(rid, out["ok"], out, out["error"])).decode())
        PROTO_OUT.flush()


if __name__ == "__main__":
    sys.exit(main())
