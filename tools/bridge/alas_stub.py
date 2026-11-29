# -*- coding: utf-8 -*-
"""StubDevice：让 ALAS 的任务逻辑跑在"别人给的截图"上。

ALAS 的任务类通过 ModuleBase.appear() 判定，appear() 只依赖：
    self.device.image / self.device.screenshot() / self.device.stuck_record_add()
真正会动的只有 click / drag / swipe / multi_click 这几个 —— 我们全部拦截成"记录"。

实测依据（module/ 下 1,345 次 device 调用、52 个方法）：
    click 454 / image 318 / screenshot 277 / sleep 75 / click_record_clear 47 /
    stuck_record_clear 23 / click_record 18 / screenshot_interval_set 17 /
    drag 17 / swipe_vector 13 / multi_click 8 / app_start|stop 11 / long_click 4
前 30 个方法覆盖 98.4% 的调用，所以这套 stub 足够驱动任务逻辑。
"""

import time


class StubDevice:
    """鸭子类型的 ALAS device：不碰真设备，只提供 image 并记录动作。"""

    def __init__(self, image, shot_provider=None, sleep_cap=0.02):
        self.image = image                    # numpy, RGB
        self.shot_provider = shot_provider    # 可选：回调返回新一帧
        self.sleep_cap = sleep_cap
        self.has_cached_image = True
        self.actions = []                     # [{"type","name","xy"}]
        self.screenshot_count = 0
        self.screenshot_interval = 0
        self.click_record = {}
        self.stuck_record = []

    # ---------- 截图 ----------
    def screenshot(self, *args, **kwargs):
        self.screenshot_count += 1
        if self.shot_provider is not None:
            try:
                new = self.shot_provider()
                if new is not None:
                    self.image = new
            except Exception:
                pass
        return self.image

    def save_screenshot(self, *args, **kwargs):
        return None

    def screenshot_interval_set(self, interval):
        self.screenshot_interval = interval

    @property
    def hierarchy(self):
        raise NotImplementedError("bridge 只支持图像识别，不支持 hierarchy")

    def dump_hierarchy(self):
        raise NotImplementedError("bridge 只支持图像识别，不支持 hierarchy")

    # ---------- 动作：全部拦截 ----------
    def _record(self, kind, button=None, xy=None, extra=None):
        name = None
        if button is not None:
            name = getattr(button, "name", None)
            bt = getattr(button, "button", None)
            if xy is None and bt is not None:
                x1, y1, x2, y2 = bt
                xy = (int((x1 + x2) / 2), int((y1 + y2) / 2))
        item = {"type": kind, "name": name, "xy": list(xy) if xy else None}
        if extra:
            item.update(extra)
        self.actions.append(item)
        return item

    def click(self, button, *args, **kwargs):
        return self._record("click", button)

    def multi_click(self, button, times, *args, **kwargs):
        return self._record("multi_click", button, extra={"times": times})

    def long_click(self, button, duration=1.0, *args, **kwargs):
        return self._record("long_click", button, extra={"duration": duration})

    def drag(self, p1, p2, speed=1.0, *args, **kwargs):
        p1 = p1 if isinstance(p1, (tuple, list)) else (0, 0)
        p2 = p2 if isinstance(p2, (tuple, list)) else (0, 0)
        return self._record("drag", xy=p1, extra={"to": list(p2), "speed": speed})

    def swipe_vector(self, *args, **kwargs):
        return self._record("swipe_vector", xy=kwargs.get("vector"))

    def swipe(self, *args, **kwargs):
        return self._record("swipe")

    # ---------- 记录用（ALAS 用来防卡死）----------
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

    # ---------- 应用生命周期：不做事 ----------
    def app_start(self, *args, **kwargs):
        return True

    def app_stop(self, *args, **kwargs):
        return True

    def app_is_running(self, *args, **kwargs):
        return True

    def get_orientation(self):
        return 1

    def sleep(self, seconds=0):
        # 桥里不能真等：ALAS 的 task_delay/循环等待靠这个，压到最小
        try:
            s = float(seconds)
        except Exception:
            s = 0
        time.sleep(min(max(s, 0), self.sleep_cap))

    def __repr__(self):
        return "<StubDevice %dx%d actions=%d>" % (
            self.image.shape[1] if self.image is not None else 0,
            self.image.shape[0] if self.image is not None else 0,
            len(self.actions),
        )
