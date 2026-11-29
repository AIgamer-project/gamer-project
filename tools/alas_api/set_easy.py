# -*- coding: utf-8 -*-
"""通过 API 把活动任务设为：简单难度 + 单队 + 立即运行。"""
import json
import urllib.request

BASE = "http://127.0.0.1:22267"
items = {
    "Coalition.Coalition.Mode": "easy",
    "Coalition.Coalition.Fleet": "single",
    "Coalition.Campaign.Event": "coalition_20261124",
    "Coalition.Campaign.UseClearMode": True,
    "Coalition.StopCondition.MapAchievement": "100_percent_clear",
    "Coalition.StopCondition.StageIncrease": True,
    "Coalition.Scheduler.Enable": True,
    "Coalition.Scheduler.NextRun": "2020-01-01 00:00:00",
}
data = json.dumps({"items": items}).encode("utf-8")
req = urllib.request.Request(BASE + "/api/alas/alas/config", data=data,
                             headers={"Content-Type": "application/json"}, method="POST")
with urllib.request.urlopen(req, timeout=25) as r:
    print(r.read().decode("utf-8"))
