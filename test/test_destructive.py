import os

import pytest

from harness.util import until


pytestmark = pytest.mark.ui

MODES = [("USB storage…", "storage"), ("USB DAC…", "usbdac"), ("Bluetooth receiver…", "btrx"),
         ("AirPlay receiver…", "airplay")]
EXTRA_SETTINGS = {"audio.vol_step": "7", "play.order": "random", "ui.index": "0", "net.airplay_name": "Den",
                  "time.zone": "Europe/Berlin", "keys.play.short.on": "next"}


def wait_exit(stack, name, timeout=10.0):
    p = stack.procs[name].p
    p.wait(timeout)
    return p.returncode


def read(path):
    with open(path) as f:
        return f.read()


def open_confirm(ui, page, label, kind="confirm"):
    ui.page(page)
    ui.tap_row(label)
    st = ui.state()
    assert st["modalk"] == kind, st
    return st


def wait_toast(ui, text, since):
    return ui.wait(lambda s: s["toastn"] > since and s["toast"] == text, what=f"toast {text!r}")


@pytest.mark.parametrize("label, reboot, overlay", [("Power off", "0", "Powering off…"), ("Reboot", "1", "Restarting…")])
def test_power_action_shuts_down(stack, ui, label, reboot, overlay):
    st = open_confirm(ui, "system", label)
    assert st["modalt"] == f"{label} now?"
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    ui.tapt(label)
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == reboot
    ui.wait(lambda s: s["shutdown"] == 1, what="shutdown overlay")
    assert overlay in ui.texts("top")
    assert wait_exit(stack, "discsys") == 0


@pytest.mark.parametrize("label", ["Power off", "Reboot"])
def test_power_action_cancel_does_nothing(stack, ui, label):
    open_confirm(ui, "system", label)
    mark = stack.watch.mark()
    ui.tapt("Cancel")
    assert ui.state()["modal"] == 0
    stack.ui_barrier()
    assert stack.watch.since(mark, "shutdown") == []
    assert stack.procs["discsys"].alive()
    assert ui.state()["shutdown"] == 0


@pytest.mark.parametrize("when, file", [("Once", "mode.next"), ("Always", "mode.default")])
@pytest.mark.parametrize("label, mode", MODES, ids=[m for _, m in MODES])
def test_mode_row_restarts_into_mode(make_stack, label, mode, when, file):
    stack = make_stack(wifi=mode == "airplay")
    ui = stack.ui
    st = open_confirm(ui, "system", label, "choice")
    assert st["modalt"].startswith("Restart as")
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    ui.tapt(when)
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == "1"
    ui.wait(lambda s: s["shutdown"] == 1, what="shutdown overlay")
    assert wait_exit(stack, "discsys") == 0
    assert read(os.path.join(stack.data, file)) == mode + "\n"
    other = "mode.default" if file == "mode.next" else "mode.next"
    assert not os.path.exists(os.path.join(stack.data, other))


def test_airplay_mode_refused_without_wifi(stack, ui):
    open_confirm(ui, "system", "AirPlay receiver…", "choice")
    toasts = ui.state()["toastn"]
    ui.tapt("Once")
    wait_toast(ui, "Set up Wi-Fi first", toasts)
    st = ui.state()
    assert (st["modal"], st["shutdown"]) == (0, 0)
    assert stack.procs["discsys"].alive()
    assert not os.path.exists(os.path.join(stack.data, "mode.next"))
    assert not os.path.exists(os.path.join(stack.data, "mode.default"))


def test_mode_choice_back_does_nothing(stack, ui):
    open_confirm(ui, "system", "USB storage…", "choice")
    mark = stack.watch.mark()
    ui.back()
    assert ui.state()["modal"] == 0
    stack.ui_barrier()
    assert stack.watch.since(mark, "shutdown") == []
    assert not os.path.exists(os.path.join(stack.data, "mode.next"))


@pytest.mark.stack(settings=EXTRA_SETTINGS)
def test_reset_all_settings_restores_defaults(stack, ui, dsys):
    changed = [k for k, v in dsys.list().items() if v["val"] != v["def"]]
    assert set(EXTRA_SETTINGS) <= set(changed)
    st = open_confirm(ui, "system", "Reset all settings…")
    assert st["modalt"] == "Reset every setting to its default?"
    mark = stack.watch.mark()
    ui.tapt("Reset")
    until(lambda: all(v["val"] == v["def"] for v in dsys.list().values()), "every setting to be default")
    for k in changed:
        stack.watch.wait("set", lambda kv: kv["key"] == k, since=mark)
    assert stack.procs["discui"].alive() and stack.procs["discui"].exits == []


@pytest.mark.stack(settings=EXTRA_SETTINGS)
def test_reset_all_settings_cancel_keeps_values(stack, ui, dsys):
    open_confirm(ui, "system", "Reset all settings…")
    mark = stack.watch.mark()
    ui.tapt("Cancel")
    stack.ui_barrier()
    assert stack.watch.since(mark, "set") == []
    for k, v in EXTRA_SETTINGS.items():
        assert dsys.get(k) == v


def test_forget_folder_positions(stack, ui):
    ui.goto("folders")
    ui.tap_row("Alpha Band")
    ui.wait(lambda s: s["list"] == 2, what="Alpha Band's folders")
    assert ui.rows().texts() == ["First Light", "Second Wind"]
    ui.home()
    ui.goto("folders")
    assert ui.rows().texts() == ["First Light", "Second Wind"]
    ui.home()
    st = open_confirm(ui, "system", "Forget folder positions…")
    assert st["modalt"] == "Forget remembered folder positions and playlist order?"
    toasts = ui.state()["toastn"]
    ui.tapt("Forget")
    wait_toast(ui, "Folder positions forgotten", toasts)
    saved = read(os.path.join(stack.data, "ui.state"))
    assert "folder.path=" not in saved and "dir." not in saved
    ui.home()
    ui.goto("folders")
    assert "Alpha Band" in ui.rows().texts()


def test_library_reset_confirm(stack, ui):
    ui.page("library")
    toasts = ui.state()["toastn"]
    ui.tap_row("Reset library database…")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("confirm", "Delete the library database and scan again?")
    mark = stack.watch.mark()
    ui.tapt("Reset")
    stack.watch.wait("toast", lambda kv: kv["text"] == "Library reset, scanning…", since=mark)
    wait_toast(ui, "Library reset, scanning…", toasts)


def test_library_reset_cancel(stack, ui):
    ui.page("library")
    ui.tap_row("Reset library database…")
    mark = stack.watch.mark()
    ui.tapt("Cancel")
    stack.ui_barrier()
    assert stack.watch.since(mark, "toast") == []


@pytest.mark.parametrize("key, label, value, shown", [("ui.font", "Font size", "large", "Large"),
                                                      ("ui.accent", "Accent color", "purple", "Purple"),
                                                      ("ui.accent", "Accent color", "auto", "Auto")])
def test_restart_setting_respawns_ui_on_display_page(stack, ui, dsys, key, label, value, shown):
    ui.page("display")
    ui.tap_row(label)
    rows = ui.rows()
    assert ui.state()["modalt"] == label
    starts = stack.procs["discui"].starts
    stack.expect_ui_restart()
    ui.cmd("row", rows.index(shown), "tap")
    ui = stack.wait_respawn(starts)
    assert stack.procs["discui"].exits[-1][1] == 0
    st = ui.state()
    assert (st["nav"], st["page"], st["modal"]) == ("home>settings>settings_page", "display", 0)
    assert dsys.get(key) == value
    assert f"{key}={value}" in read(os.path.join(stack.data, "settings")).splitlines()
    assert next(r for r in ui.rows().items if r.text == label).sub == shown
