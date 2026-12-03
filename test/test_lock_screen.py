import pytest

pytestmark = pytest.mark.ui

HINT = "swipe up"


def lock_shown(ui):
    return any(HINT in t for t in ui.texts("top"))


def screen_timers(dsys, dim, off):
    dsys.set("power.performance.off_s", str(off))
    dsys.set("power.performance.dim_s", str(dim))


def sleep_screen(stack, ui, dsys):
    mark = stack.watch.mark()
    screen_timers(dsys, 1, 2)
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    assert ui.state()["screen"] == 1
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark, timeout=8)
    ui.wait(lambda s: s["screen"] == 0, what="screen off in the UI")
    screen_timers(dsys, 0, 0)
    return kv


def wake(ui):
    ui.wake()
    return ui.wait(lambda s: s["screen"] == 1, what="screen on")


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_screen_off_then_wake_shows_lock(stack, ui, dsys):
    assert sleep_screen(stack, ui, dsys)["locked"] == "1"
    assert ui.raw("idle", 500).error == "screen off"
    st = wake(ui)
    assert st["locked"] == 1
    assert lock_shown(ui)
    assert dsys.state()["locked"] == "1"


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_swipe_up_unlocks(stack, ui, dsys):
    sleep_screen(stack, ui, dsys)
    wake(ui)
    mark = stack.watch.mark()
    ui.swipe(180, 300, 180, 150, 200)
    assert ui.state()["locked"] == 0
    assert not lock_shown(ui)
    kv = stack.watch.wait("screen", lambda kv: kv["locked"] == "0", since=mark)
    assert kv["state"] == "on"
    assert dsys.state()["locked"] == "0"
    ui.tapt("Settings")
    assert ui.state()["nav"] == "home>settings"


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_short_swipe_keeps_lock(stack, ui, dsys):
    sleep_screen(stack, ui, dsys)
    wake(ui)
    ui.swipe(180, 300, 180, 270, 200)
    assert ui.state()["locked"] == 1
    assert lock_shown(ui)
    assert dsys.state()["locked"] == "1"


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_taps_while_locked_do_not_reach_the_screen(stack, ui, dsys):
    tile = ui.find("Settings")
    assert tile
    sleep_screen(stack, ui, dsys)
    wake(ui)
    assert ui.find("Settings") is None
    ui.tap(tile["x"], tile["y"])
    ui.swipe(180, 6, 180, 200)
    st = ui.state()
    assert (st["nav"], st["shade"], st["locked"]) == ("home", 0, 1)
    assert lock_shown(ui)


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_lock_closes_open_modal(stack, ui, dsys):
    ui.page("system")
    ui.tap_row("Reboot")
    assert ui.state()["modalk"] == "confirm"
    sleep_screen(stack, ui, dsys)
    wake(ui)
    st = ui.state()
    assert (st["modal"], st["locked"]) == (0, 1)
    assert stack.watch.since(0, "shutdown") == []


def test_no_lock_when_disabled(stack, ui, dsys):
    assert sleep_screen(stack, ui, dsys)["locked"] == "0"
    st = wake(ui)
    assert st["locked"] == 0
    assert not lock_shown(ui)
    ui.tapt("Settings")
    assert ui.state()["nav"] == "home>settings"


def test_lock_action_locks_even_when_disabled(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.cmd("action", "lock")
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)
    assert kv["locked"] == "1"
    ui.wait(lambda s: s["screen"] == 0, what="screen off in the UI")
    st = wake(ui)
    assert st["locked"] == 1
    assert lock_shown(ui)


def test_touch_wakes_dimmed_screen(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.set("power.performance.dim_s", "1")
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    dsys.set("power.performance.dim_s", "0")
    mark = stack.watch.mark()
    ui.tapt("Library")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert dsys.state()["screen"] == "on"
