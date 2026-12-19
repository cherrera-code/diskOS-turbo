
import os

import pytest

from harness.util import until


pytestmark = pytest.mark.ui

MAC = "00:11:22:33:44:55"
HEADSET = "Fake headset"
BT_ON = pytest.mark.stack(settings={"bt.enabled": "1"})


def enabled_outputs(mpd):
    out, name = [], None
    for k, v in mpd.cmd("outputs"):
        if k == "outputname":
            name = v
        elif k == "outputenabled" and v == "1":
            out.append(name)
    return out


def wait_output(mpd, name):
    until(lambda: enabled_outputs(mpd) == [name], what=f"MPD output {name} alone")


def tap_title(ui, text):
    t = next(t for t in ui.targets() if t.text == text and t.y < 70)
    ui.tap(t.x, t.y)
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", text)


def header(ui):
    r = ui.rows()[0]
    assert r.header
    return r.text, r.sub


def row(ui, text):
    return next((r for r in ui.rows().items if r.text == text), None)


def open_device_menu(ui):
    ui.goto("bluetooth")
    ui.tap_row(HEADSET)
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", HEADSET)


def test_bluetooth_lists_connected_headset(ui):
    ui.goto("bluetooth")
    rows = ui.rows()
    assert rows.texts() == ["Bluetooth is off", "Bluetooth receiver", HEADSET]
    assert rows[0].sub == "Tap to turn on"
    assert rows[1].sub == "Stream audio from phone"
    assert rows[2].sub == "Connected · aptX HD · battery 60%"
    assert rows[2].active and rows.hold


def test_bluetooth_receiver_row_restarts_into_btrx(stack, ui):
    ui.goto("bluetooth")
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    ui.tap_row("Bluetooth receiver")
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == "1"
    ui.wait(lambda s: s["shutdown"] == 1, what="shutdown overlay")
    assert stack.procs["discsys"].p.wait(10) == 0
    with open(os.path.join(stack.data, "mode.next")) as f:
        assert f.read() == "btrx\n"


@BT_ON
def test_header_when_bluetooth_on(ui):
    ui.goto("bluetooth")
    assert header(ui) == ("Bluetooth on", "Tap to search for devices")


def test_header_tap_turns_bluetooth_on(stack, ui, dsys):
    ui.goto("bluetooth")
    mark = stack.watch.mark()
    ui.row(0)
    stack.watch.wait("set", lambda kv: kv["key"] == "bt.enabled" and kv["val"] == "1", since=mark)
    assert dsys.get("bt.enabled") == "1"
    until(lambda: header(ui) == ("Bluetooth on", "Tap to search for devices"), what="header on")


@BT_ON
def test_header_tap_searches_when_on(ui):
    ui.goto("bluetooth")
    n = ui.state()["toastn"]
    ui.row(0)
    assert ui.wait_toast(n)["toast"] == "Searching for 20 s…"


def test_title_menu_toggles_bluetooth(stack, ui, dsys):
    ui.goto("bluetooth")
    tap_title(ui, "Bluetooth")
    assert ui.rows().texts() == ["Search for devices", "Turn Bluetooth on", "LDAC quality"]
    mark = stack.watch.mark()
    ui.tapt("Turn Bluetooth on")
    stack.watch.wait("set", lambda kv: kv["key"] == "bt.enabled" and kv["val"] == "1", since=mark)
    until(lambda: header(ui)[0] == "Bluetooth on", what="header on")
    tap_title(ui, "Bluetooth")
    assert ui.rows().texts() == ["Search for devices", "Turn Bluetooth off", "LDAC quality"]
    mark = stack.watch.mark()
    ui.tapt("Turn Bluetooth off")
    stack.watch.wait("set", lambda kv: kv["key"] == "bt.enabled" and kv["val"] == "0", since=mark)
    assert dsys.get("bt.enabled") == "0"
    until(lambda: header(ui)[0] == "Bluetooth is off", what="header off")


def test_title_menu_ldac_quality(stack, ui, dsys):
    ui.goto("bluetooth")
    for label, val in [("High (990 kbps)", "high"), ("Standard (660 kbps)", "standard"),
                       ("Adaptive (330–990 kbps)", "abr")]:
        tap_title(ui, "Bluetooth")
        ui.tapt("LDAC quality")
        st = ui.state()
        assert (st["modalk"], st["modalt"]) == ("pick", "LDAC quality")
        mark = stack.watch.mark()
        ui.tapt(label)
        stack.watch.wait("set", lambda kv: kv["key"] == "bt.ldac_quality" and kv["val"] == val, since=mark)
        assert dsys.get("bt.ldac_quality") == val


def test_title_menu_search(ui):
    ui.goto("bluetooth")
    tap_title(ui, "Bluetooth")
    n = ui.state()["toastn"]
    ui.tapt("Search for devices")
    st = ui.wait_toast(n)
    assert (st["modal"], st["toast"]) == (0, "Searching for 20 s…")


def test_device_menu_items(ui):
    ui.goto("bluetooth")
    ui.hold_row(HEADSET)
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", HEADSET)
    assert ui.rows().texts() == ["Disconnect", "Codec: Best available", "Forget", "Details"]
    ui.back()
    ui.tap_row(HEADSET)
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", HEADSET)


def test_long_hold_across_list_refresh_opens_menu(ui):
    ui.goto("bluetooth")
    ui.hold_row(HEADSET, ms=2600)
    assert ui.state()["modalk"] == "menu"


def test_disconnect_moves_output_to_dac(stack, ui, dsys, mpd):
    wait_output(mpd, "BT")
    ui.wait(lambda s: s["out"] == 1, what="UI output BT")
    open_device_menu(ui)
    mark = stack.watch.mark()
    ui.tapt("Disconnect")
    stack.watch.wait("bt", lambda kv: kv["dev"] == "", since=mark)
    wait_output(mpd, "DAC")
    until(lambda: dsys.state()["out"] == "dac", what="discsys output dac")
    ui.wait(lambda s: s["out"] == 0, what="UI output DAC")
    dsys.cmd("bt", "connect", MAC)
    wait_output(mpd, "BT")
    ui.wait(lambda s: s["out"] == 1, what="UI output BT")


def test_tap_disconnected_headset_reconnects(stack, ui, mpd):
    open_device_menu(ui)
    ui.tapt("Disconnect")
    wait_output(mpd, "DAC")
    r = row(ui, HEADSET)
    assert (r.text, r.active) == (HEADSET, False)
    ui.tap_row(HEADSET)
    assert ui.state()["modal"] == 0
    wait_output(mpd, "BT")


@pytest.mark.parametrize("codec", ["SBC", "LDAC", "aptX"])
def test_codec_pick_switches_codec(stack, ui, dsys, codec):
    open_device_menu(ui)
    ui.tapt("Codec: Best available")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("pick", "Codec")
    rows = ui.rows()
    assert rows.texts() == ["Best available", "LDAC", "aptX HD", "aptX", "SBC"]
    assert [r.text for r in rows.items if r.active] == ["Best available"]
    mark = stack.watch.mark()
    ui.tapt(codec)
    stack.watch.wait("bt", lambda kv: kv["codec"] == codec, since=mark)
    assert dsys.state()["btcodec"] == codec
    until(lambda: row(ui, HEADSET).sub == f"Connected · {codec} · battery 60%", what="codec in the row")
    ui.tap_row(HEADSET)
    assert ui.rows().texts()[1] == f"Codec: {codec}"


def test_codec_best_available_reverts(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.cmd("bt", "codec", MAC, "SBC")
    stack.watch.wait("bt", lambda kv: kv["codec"] == "SBC", since=mark)
    open_device_menu(ui)
    ui.tapt("Codec: SBC")
    assert [r.text for r in ui.rows().items if r.active] == ["SBC"]
    mark = stack.watch.mark()
    ui.tapt("Best available")
    stack.watch.wait("bt", lambda kv: kv["codec"] == "aptX-HD", since=mark)
    assert dsys.state()["btcodec"] == "aptX-HD"


def test_device_details(ui):
    open_device_menu(ui)
    ui.tapt("Details")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("info", "Device")
    text = next(t for t in ui.texts("top") if t.startswith("Name:"))
    lines = text.split("\n")
    for line in ("Name: Fake headset", f"Address: {MAC}", "Connected: yes", "Codec: aptX HD",
                 "Codec setting: Best available", "Battery: 60 %"):
        assert line in lines


def test_forget_cancel_keeps_device(stack, ui, dsys):
    open_device_menu(ui)
    ui.tapt("Forget")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("confirm", "Forget this device?")
    n = st["toastn"]
    ui.tapt("Cancel")
    stack.ui_barrier()
    st = ui.state()
    assert (st["modal"], st["toastn"]) == (0, n)
    assert row(ui, HEADSET).active
    assert dsys.state()["btdev"] == MAC


def test_usb_dac_wins_over_bluetooth(stack, ui, dsys, mpd):
    wait_output(mpd, "BT")
    n = ui.state()["toastn"]
    dsys.cmd("usb", "attach")
    wait_output(mpd, "USB")
    assert dsys.state()["out"] == "usb"
    st = ui.wait(lambda s: s["out"] == 2, what="UI output USB")
    assert ui.wait_toast(n)["toast"] == "USB DAC: Fake USB DAC (software volume)"
    assert st["out"] == 2
    dsys.cmd("usb", "detach")
    wait_output(mpd, "BT")
    ui.wait(lambda s: s["out"] == 1, what="UI output BT")
    assert dsys.state()["out"] == "bt"


def test_usb_dac_wins_over_dac(stack, ui, dsys, mpd):
    dsys.cmd("bt", "disconnect", MAC)
    wait_output(mpd, "DAC")
    dsys.cmd("usb", "attach", "hw")
    wait_output(mpd, "USB")
    assert dsys.state()["usbhw"] == "1"
    dsys.cmd("usb", "detach")
    wait_output(mpd, "DAC")
    ui.wait(lambda s: s["out"] == 0, what="UI output DAC")


def test_wifi_off_state(ui):
    ui.goto("wifi")
    rows = ui.rows()
    assert rows.texts() == ["Wi-Fi is off"]
    assert rows[0].header and rows[0].sub == "Tap to turn on"


def test_wifi_header_tap_turns_on(stack, ui, dsys):
    ui.goto("wifi")
    mark = stack.watch.mark()
    ui.row(0)
    stack.watch.wait("set", lambda kv: kv["key"] == "wifi.enabled" and kv["val"] == "1", since=mark)
    assert dsys.get("wifi.enabled") == "1"
    assert header(ui) == ("Wi-Fi is off", "Tap to turn on")
    tap_title(ui, "Wi-Fi")
    assert ui.rows().texts()[1] == "Turn Wi-Fi off"


def test_wifi_title_menu_toggles(stack, ui, dsys):
    ui.goto("wifi")
    tap_title(ui, "Wi-Fi")
    assert ui.rows().texts() == ["Scan now", "Turn Wi-Fi on", "Add hidden network…", "Status details"]
    mark = stack.watch.mark()
    ui.tapt("Turn Wi-Fi on")
    stack.watch.wait("set", lambda kv: kv["key"] == "wifi.enabled" and kv["val"] == "1", since=mark)
    tap_title(ui, "Wi-Fi")
    mark = stack.watch.mark()
    ui.tapt("Turn Wi-Fi off")
    stack.watch.wait("set", lambda kv: kv["key"] == "wifi.enabled" and kv["val"] == "0", since=mark)
    assert dsys.get("wifi.enabled") == "0"
    assert ui.rows().texts() == ["Wi-Fi is off"]


def test_wifi_scan_now_while_off(ui):
    ui.goto("wifi")
    tap_title(ui, "Wi-Fi")
    n = ui.state()["toastn"]
    ui.tapt("Scan now")
    st = ui.wait(lambda s: s["toastn"] >= n + 2, what="two toasts")
    assert (st["modal"], st["toast"]) == (0, "Scanning…")


def test_wifi_status_details(ui):
    ui.goto("wifi")
    tap_title(ui, "Wi-Fi")
    ui.tapt("Status details")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("info", "Wi-Fi status")
    lines = next(t for t in ui.texts("top") if t.startswith("SSID:")).split("\n")
    assert lines[0] == "SSID: —"
    assert [l.split(":")[0] for l in lines if l] == ["SSID", "State", "BSSID", "Frequency (MHz)", "Signal (dBm)",
                                                    "Link (Mbit/s)", "Security", "IP", "Gateway", "DNS", "MAC",
                                                    "Hostname"]


def test_wifi_add_hidden_network_asks_name_then_password(ui):
    ui.goto("wifi")
    tap_title(ui, "Wi-Fi")
    ui.tap_row("Add hidden network…")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("text", "Network name")
    ui.type("Hidden Net")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("text", "Password (empty if open)")
    n = st["toastn"]
    ui.type("password1")
    st = ui.wait_toast(n)
    assert (st["modal"], st["toast"]) == (0, "Wi-Fi is off")
