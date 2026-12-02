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
import time

ALAS_ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ALAS_ROOT)
os.chdir(ALAS_ROOT)

PREFIX = "/api"
ERR_LOG = r"D:\project\_xfer\api_errors.log"
STATE_FILE = r"D:\project\_xfer\scheduler_state.json"
CMD_FILE = r"D:\project\_xfer\scheduler_cmd.json"


def write_state(alive, action=""):
    """把调度器状态写到进程外的文件：UI 与 API 即使是不同进程也能看到同一份真相。"""
    import json as _json
    import time as _time
    try:
        with open(STATE_FILE, "w", encoding="utf-8") as fp:
            _json.dump({"alive": bool(alive), "action": action,
                        "ts": _time.time(), "pid": os.getpid()}, fp)
    except Exception:
        pass


def read_state_file(max_age=600):
    import json as _json
    import time as _time
    try:
        with open(STATE_FILE, encoding="utf-8") as fp:
            st = _json.load(fp)
        if _time.time() - float(st.get("ts") or 0) > max_age:
            return None
        return st
    except Exception:
        return None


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


AUTO_RELOAD_JS = (
    "<script>(function(){var last=null;setInterval(function(){"
    "fetch('/api/alas/alas/state',{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(j){var k=(j.alive?'1':'0')+'|'+(j.tasks||[]).map(function(t){return t.task+':'+(t.enable?1:0)+':'+t.next_run}).join(',');"
    "if(last===null){last=k}else if(last!==k){last=k;location.reload();}})"
    ".catch(function(){});},5000);})();</script>"
)


class BufferInjectMiddleware:
    """缓冲整段 HTML 响应后再注入脚本（pywebio 首页是流式响应，不能只改第一块）。

    页面每 5 秒拉一次 /api/alas/alas/state，发现状态变了就自己重载 =>
    API 改了配置/启停了调度器，窗口几秒内自动跟上。
    """

    def __init__(self, app):
        self.app = app

    async def __call__(self, scope, receive, send):
        if scope.get("type") != "http":
            return await self.app(scope, receive, send)

        buf = {"chunks": [], "ctype": b"", "started": False}

        async def send_wrapper(message):
            mtype = message.get("type")
            if mtype == "http.response.start":
                buf["started"] = True
                headers = message.get("headers") or []
                for k, v in headers:
                    if k.lower() == b"content-type":
                        buf["ctype"] = v.lower()
                return await send(message)
            if mtype == "http.response.body":
                buf["chunks"].append(message.get("body") or b"")
                if message.get("more_body"):
                    return
                body = b"".join(buf["chunks"])
                if b"text/html" in buf["ctype"] and b"</body>" in body:
                    body = body.replace(b"</body>", AUTO_RELOAD_JS.encode() + b"</body>", 1)
                return await send({"type": "http.response.body", "body": body, "more_body": False})
            return await send(message)

        await self.app(scope, receive, send_wrapper)


def install(api):
    from starlette.responses import JSONResponse
    from starlette.routing import Route

    async def ping(request):
        return JSONResponse({"ok": True, "alas_root": ALAS_ROOT})

    async def state(request):
        config = request.path_params["config"]
        from module.webui.process_manager import ProcessManager
        pm = ProcessManager.get_manager(config)   # 本进程缓存的实例
        alive = None
        # 事件模式：UI 进程每 10s 回写真实状态，优先采信它（API 所在进程可能不是 UI 进程）
        try:
            with open(STATE_FILE, encoding="utf-8") as fp:
                snap = json.load(fp)
            if (time.time() - float(snap.get("ts") or 0)) < 30:
                alive = bool(snap.get("alive"))
        except Exception:
            alive = None
        if alive is None:
            try:
                alive = bool(pm.alive)
            except Exception as exc:
                alive = "unknown: %s" % exc
        try:
            tasks = _task_list(config)
            err = None
        except Exception as exc:
            tasks, err = [], str(exc)
        return JSONResponse({"config": config, "alive": alive, "tasks": tasks,
                             "error": err, "pid": os.getpid()})

    async def scheduler(request):
        config = request.path_params["config"]
        payload = {}
        if request.method == "POST":
            try:
                payload = await request.json()
            except Exception:
                payload = {}
        action = str(payload.get("action", "")).lower()
        # [事件模式] 不在本进程起 worker（那样 UI 看不到、日志队列也拿不到），
        # 只写命令文件，由 UI 进程的定时任务消费并在它自己的进程里执行。
        try:
            with open(CMD_FILE, "w", encoding="utf-8") as fp:
                json.dump({"action": action, "ts": time.time()}, fp)
        except Exception as exc:
            _log_exc("scheduler/%s" % action)
            return JSONResponse({"ok": False, "error": "%s: %s" % (type(exc).__name__, exc)}, status_code=500)
        return JSONResponse({"ok": True, "action": action, "queued": True})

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

    async def config_get(request):
        """读配置：?group=Coalition 返回该组；不带参数返回全部 group 的键值。"""
        config = request.path_params["config"]
        try:
            data = _load_raw(config)
        except Exception as exc:
            return JSONResponse({"ok": False, "error": str(exc)}, status_code=500)
        group = request.query_params.get("group")
        if group:
            return JSONResponse({"ok": True, "group": group, "data": data.get(group, {})})
        return JSONResponse({"ok": True, "data": data})

    async def schema_get(request):
        """配置 schema：从 ALAS 的 args.json 派生 group/key/type/options，供自动生成表单。"""
        import json as _json
        path = os.path.join(ALAS_ROOT, "module", "config", "argument", "args.json")
        try:
            with open(path, encoding="utf-8-sig") as fp:
                args = _json.load(fp)
        except Exception as exc:
            return JSONResponse({"ok": False, "error": str(exc)}, status_code=500)
        task = request.query_params.get("task")
        out = {}
        keys = [task] if task and task in args else [k for k in args if isinstance(args[k], dict)]
        for t in keys:
            groups = {}
            for g, opts in (args.get(t) or {}).items():
                if g in ("Scheduler", "Storage") or not isinstance(opts, dict):
                    continue
                items = {}
                for k, v in opts.items():
                    if not isinstance(v, dict) or v.get("display") == "disabled":
                        continue
                    items[k] = {"type": v.get("type"), "default": v.get("value"),
                                "options": v.get("option"), "validate": v.get("validate")}
                groups[g] = items
            out[t] = groups
        return JSONResponse({"ok": True, "schema": out})

    async def screenshot_get(request):
        """设备当前画面（PNG 原样返回），和 UI 上看到的一致。"""
        import subprocess
        from starlette.responses import Response
        adb = request.query_params.get("adb") or r"D:\MuMu Player 12\nx_main\adb.exe"
        serial = request.query_params.get("serial") or "127.0.0.1:16384"
        try:
            p = subprocess.run([adb, "-s", serial, "exec-out", "screencap", "-p"],
                               capture_output=True, timeout=30)
            if not p.stdout.startswith(b"\x89PNG"):
                return JSONResponse({"ok": False, "error": "screencap 失败"}, status_code=502)
            return Response(p.stdout, media_type="image/png")
        except Exception as exc:
            return JSONResponse({"ok": False, "error": str(exc)}, status_code=500)

    async def restart_worker(request):
        """重启该实例的工作进程（卡死时用，等价界面上停止再启动）。"""
        config = request.path_params["config"]
        from module.webui.process_manager import ProcessManager
        from starlette.concurrency import run_in_threadpool
        pm = ProcessManager.get_manager(config)
        try:
            await run_in_threadpool(pm.stop)
            await run_in_threadpool(pm.start, None)
        except Exception as exc:
            _log_exc("restart")
            return JSONResponse({"ok": False, "error": "%s: %s" % (type(exc).__name__, exc)}, status_code=500)
        return JSONResponse({"ok": True, "alive": bool(pm.alive)})

    async def autoreload_js(request):
        """给页面用的自动重载脚本：状态一变就 reload，让窗口跟随 API。"""
        from starlette.responses import Response
        js = (
            "(function(){var last=null;setInterval(function(){"
            "fetch('/api/alas/alas/state',{cache:'no-store'}).then(function(r){return r.json()})"
            ".then(function(j){var k=(j.alive?'1':'0')+'|'+(j.tasks||[]).map(function(t){"
            "return t.task+':'+(t.enable?1:0)+':'+t.next_run}).join(',');"
            "if(last===null){last=k}else if(last!==k){last=k;location.reload();}})"
            ".catch(function(){});},4000);})();"
        )
        return Response(js, media_type="application/javascript")

    async def ui_page(request):
        """自建薄 UI（数据全部来自 /api/*），作为首页，让窗口跟 API 同步。"""
        from starlette.responses import HTMLResponse
        path = os.path.join(ALAS_ROOT, "ui.html")
        try:
            with open(path, encoding="utf-8") as fp:
                html = fp.read()
        except Exception as exc:
            html = "<h1>ui.html 缺失: %s</h1>" % exc
        return HTMLResponse(html)

    routes = [
        Route(PREFIX + "/ping", ping, methods=["GET"]),
        Route(PREFIX + "/autoreload.js", autoreload_js, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/state", state, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/scheduler", scheduler, methods=["POST", "GET"]),
        Route(PREFIX + "/alas/{config}/config", config_post, methods=["POST"]),
        Route(PREFIX + "/alas/{config}/task/{task}", task_post, methods=["POST"]),
        Route(PREFIX + "/alas/{config}/log", log_tail, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/values", config_get, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/schema", schema_get, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/screenshot", screenshot_get, methods=["GET"]),
        Route(PREFIX + "/alas/{config}/restart", restart_worker, methods=["POST"]),
    ]
    api.router.routes[0:0] = routes
    # 只提供 /ui 备选页；首页仍交给 ALAS 原生 UI（tools/alas_ui/webui 的重写版，带自动重载）
    from starlette.routing import Route as _Route
    api.router.routes[0:0] = [_Route("/ui", ui_page, methods=["GET"])]
    return api


def app():
    from module.webui.app import app as alas_app_factory
    api = alas_app_factory()
    return install(api)
