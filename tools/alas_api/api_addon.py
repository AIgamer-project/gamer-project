# -*- coding: utf-8 -*-
"""ALAS WebUI 的加装 API（不改 ALAS 任何原有文件）。

ALAS 的 WebUI 是 pywebio 的 asgi_app -> Starlette（没装 fastapi），
根路径是 Mount("/", ...) 兜底挂载，所以路由必须插到 router.routes 最前面。

启动：toolkit\\python.exe api_serve.py --port 22267
同进程 => 与 GUI 的调度器/配置天然同步。
"""
import datetime
import json
import os
import sys

ALAS_ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ALAS_ROOT)
os.chdir(ALAS_ROOT)

PREFIX = "/api"
ERR_LOG = r"D:\project\_xfer\api_errors.log"


def _log_exc(where):
    import traceback
    try:
        with open(ERR_LOG, "a", encoding="utf-8") as fp:
            fp.write("\n=== %s %s ===\n" % (where, datetime.datetime.now().isoformat()))
            fp.write(traceback.format_exc())
    except Exception:
        pass


def _config_path(config_name):
    return os.path.join(ALAS_ROOT, "config", "%s.json" % config_name)


def _load_raw(config_name):
    with open(_config_path(config_name), encoding="utf-8-sig") as fp:
        return json.load(fp)


def _save_path(config_name, data):
    with open(_config_path(config_name), "w", encoding="utf-8") as fp:
        json.dump(data, fp, ensure_ascii=False, indent=2)


def _apply_items(config_name, items):
    data = _load_raw(config_name)
    applied, rejected = {}, {}
    for dotted, value in (items or {}).items():
        parts = str(dotted).split(".")
        if len(parts) < 2:
            rejected[dotted] = "need Group.Key at least"
            continue
        node = data
        ok = True
        for p in parts[:-1]:
            nxt = node.get(p)
            if nxt is None:
                nxt = {}
                node[p] = nxt
            if not isinstance(nxt, dict):
                ok = False
                break
            node = nxt
        if not ok:
            rejected[dotted] = "path hits non-dict"
            continue
        node[parts[-1]] = value
        applied[dotted] = value
    if applied:
        _save_path(config_name, data)
    return applied, rejected


def _task_list(config_name):
    data = _load_raw(config_name)
    out = []
    for task, body in data.items():
        if not isinstance(body, dict):
            continue
        sch = body.get("Scheduler")
        if isinstance(sch, dict) and "NextRun" in sch:
            out.append({"task": task, "enable": sch.get("Enable"), "next_run": sch.get("NextRun")})
    out.sort(key=lambda x: str(x.get("next_run")))
    return out


def install(api):
    from starlette.responses import JSONResponse
    from starlette.routing import Route

    async def ping(request):
        return JSONResponse({"ok": True, "alas_root": ALAS_ROOT})

    async def state(request):
        config = request.path_params["config"]
        from module.webui.process_manager import ProcessManager
        pm = ProcessManager.get_manager(config)   # 复用已缓存的实例，否则 alive 恒为 False
        try:
            alive = bool(pm.alive)
        except Exception as exc:
            alive = "unknown: %s" % exc
        try:
            tasks = _task_list(config)
            err = None
        except Exception as exc:
            tasks, err = [], str(exc)
        return JSONResponse({"config": config, "alive": alive, "tasks": tasks, "error": err})

    async def scheduler(request):
        config = request.path_params["config"]
        payload = {}
        if request.method == "POST":
            try:
                payload = await request.json()
            except Exception:
                payload = {}
        action = str(payload.get("action", "")).lower()
        from module.webui.process_manager import ProcessManager
        from starlette.concurrency import run_in_threadpool
        pm = ProcessManager.get_manager(config)
        try:
            # ALAS 的界面本来就在工作线程里调这两个方法
            if action == "start":
                await run_in_threadpool(pm.start, None)
            elif action == "stop":
                await run_in_threadpool(pm.stop)
            else:
                return JSONResponse({"ok": False, "error": "action must be start|stop"}, status_code=400)
        except Exception as exc:
            _log_exc("scheduler/%s" % action)
            return JSONResponse({"ok": False, "error": "%s: %s" % (type(exc).__name__, exc)}, status_code=500)
        return JSONResponse({"ok": True, "action": action, "alive": bool(pm.alive)})

    async def config_post(request):
        config = request.path_params["config"]
        try:
            payload = await request.json()
        except Exception:
            payload = {}
        items = payload.get("items") or payload
        applied, rejected = _apply_items(config, items)
        return JSONResponse({"ok": not rejected, "applied": applied, "rejected": rejected})

    async def task_post(request):
        config = request.path_params["config"]
        task = request.path_params["task"]
        try:
            payload = await request.json()
        except Exception:
            payload = {}
        items = {}
        if "enable" in payload:
            items["%s.Scheduler.Enable" % task] = bool(payload["enable"])
        if "next_run" in payload:
            items["%s.Scheduler.NextRun" % task] = payload["next_run"] or "2020-01-01 00:00:00"
        for k, v in (payload.get("items") or {}).items():
            items["%s.%s" % (task, k)] = v
        applied, rejected = _apply_items(config, items)
        return JSONResponse({"ok": not rejected, "task": task, "applied": applied, "rejected": rejected})

    async def log_tail(request):
        config = request.path_params["config"]
        try:
            lines = int(request.query_params.get("lines", 40))
        except Exception:
            lines = 40
        path = os.path.join(ALAS_ROOT, "log",
                            "%s_%s.txt" % (datetime.date.today().isoformat(), config))
        if not os.path.exists(path):
            return JSONResponse({"ok": False, "error": "no log: %s" % path})
        with open(path, encoding="utf-8", errors="ignore") as fp:
            tail = fp.readlines()[-lines:]
        return JSONResponse({"ok": True, "log": "".join(tail)})

    routes = [
        Route(PREFIX + "/ping", ping, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/state", state, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/scheduler", scheduler, methods=["POST", "GET"]),
        Route(PREFIX + "/alas/{config}/config", config_post, methods=["POST"]),
        Route(PREFIX + "/alas/{config}/task/{task}", task_post, methods=["POST"]),
        Route(PREFIX + "/alas/{config}/log", log_tail, methods=["GET"]),
    ]
    api.router.routes[0:0] = routes
    return api


def app():
    from module.webui.app import app as alas_app_factory
    api = alas_app_factory()
    return install(api)
