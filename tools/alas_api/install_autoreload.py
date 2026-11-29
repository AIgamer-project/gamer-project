# -*- coding: utf-8 -*-
"""在 pywebio 的首页模板里加一行 <script src="/api/autoreload.js">。

只改 site-packages 里的第三方模板（不在 ALAS 仓库内，git pull 不会覆盖），
不动 ALAS 任何文件。幂等：已加过就跳过。
"""
import glob
import os
import sys

TAG = '<script src="/api/autoreload.js"></script>'
SEARCH = [
    r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript\toolkit\lib\site-packages\pywebio\platform\tornado\tpl\index.html",
    r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript\toolkit\lib\site-packages\pywebio\platform\aiohttp\tpl\index.html",
    r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript\toolkit\lib\site-packages\pywebio\platform\flask\tpl\index.html",
]
SEARCH += glob.glob(r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript\toolkit\lib\site-packages\pywebio\**\index.html",
                    recursive=True)

done = []
for path in sorted(set(SEARCH)):
    if not os.path.exists(path):
        continue
    with open(path, encoding="utf-8", errors="ignore") as fp:
        html = fp.read()
    if "autoreload.js" in html:
        done.append((path, "already"))
        continue
    if "</body>" not in html:
        done.append((path, "no_body_tag"))
        continue
    html = html.replace("</body>", TAG + "</body>", 1)
    with open(path, "w", encoding="utf-8") as fp:
        fp.write(html)
    done.append((path, "patched"))

for p, st in done:
    print("%-9s %s" % (st, p))
if not done:
    print("NO_TEMPLATE_FOUND")
