import os
import re
import time

import pytest

from harness.ui import PAUSE, PLAY
from harness.util import until

pytestmark = pytest.mark.ui


DAWN = "Alpha Band/First Light/01 Dawn.flac"
LONG = "Long/Long Song.flac"
MENU = ["Play order", "Queue", "Start radio", "Add to playlist…", "Go to folder", "Lyrics", "Song info", "Cover style", "Sleep timer",
        "EQ bypass", "Bit-perfect direct", "Equalizer"]
ORDERS = {"Sequential": ("1", "0", "0"), "Shuffle": ("1", "1", "0"), "Sequential, no loop": ("0", "0", "0"),
          "Repeat one": ("1", "0", "1"), "Single track": ("0", "0", "1")}


def now_playing(ui, mpd, *uris, play=True):
    for u in uris:
        mpd.cmd(f'add "{u}"')
    if play:
        mpd.cmd("play 0")
    ui.goto("nowplaying")
    if play:
        title = mpd.current()["Title"]
        return ui.wait(lambda s: s["title"] == title and s["state"] == PLAY, what="song in UI")
    return ui.state()


def buttons(ui):
    return sorted((t for t in ui.targets() if t.kind == "button"), key=lambda t: (t.y, t.x))


def show_hud(ui):
    if not buttons(ui):
        ui.tap(180, 180)
        until(lambda: len(buttons(ui)) == 7, "HUD to open")
    return buttons(ui)


def queue_button(ui):
    return next(t for t in show_hud(ui) if t.y < 145 and t.x < 160)


def fav_button(ui):
    return next(t for t in show_hud(ui) if t.text in ("♡", "♥"))


def menu_button(ui):
    return next(t for t in show_hud(ui) if t.y < 145 and t.x > 200)


def transport(ui):
    return sorted((b for b in show_hud(ui) if 150 <= b.y <= 210), key=lambda b: b.x)


def cover_button(ui):
    return next(t for t in show_hud(ui) if t.y > 220 and abs(t.x - 180) < 20)


def tap(ui, t):
    ui.tap(t.x, t.y)


def cover(ui):
    return next(t for t in ui.targets() if t.kind == "obj" and abs(t.x - 180) < 10 and abs(t.y - 180) < 10 and t.w > 80)


def open_menu(ui):
    tap(ui, menu_button(ui))
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", "Now playing")
    return ui.rows().texts()


def menu(ui, item):
    open_menu(ui)
    ui.tap_row(item)
    return ui.state()


def flags(st):
    return st["repeat"], st["random"], st["single"]


def active(ui):
    return [r.text for r in ui.rows().items if r.active]


def lyric_line(ui, text):
    for line in ui.dump("top"):
        m = re.search(r"label (-?\d+),(-?\d+) (\d+)x(\d+).* text=(.*)$", line)
        if m and m.group(5) == text:
            x, y, w, h = map(int, m.groups()[:4])
            return x + w // 2, y + h // 2
    raise AssertionError(f"no lyric line {text!r}")


def test_buttons_layout(ui, mpd):
    now_playing(ui, mpd, LONG)
    assert buttons(ui) == []
    c = cover(ui)
    assert abs(c.x - 180) <= 2 and abs(c.y - 180) <= 2
    assert (c.w, c.h) == (196, 196)
    show_hud(ui)
    queue, fav, menu_btn = queue_button(ui), fav_button(ui), menu_button(ui)
    assert queue.x < fav.x < menu_btn.x
    assert abs(fav.x - 180) <= 2
    prev, play, nxt = transport(ui)
    assert prev.x < play.x < nxt.x
    assert abs(play.x - 180) <= 2
    assert play.w > prev.w == nxt.w
    cov_btn = cover_button(ui)
    assert abs(cov_btn.x - 180) <= 2
    ui.tap(115, 245)
    until(lambda: buttons(ui) == [], "HUD to close on backdrop tap")


def test_hud_auto_hides_after_4s(ui, mpd):
    now_playing(ui, mpd, LONG)
    assert buttons(ui) == []
    t0 = time.monotonic()
    assert len(show_hud(ui)) == 7
    until(lambda: buttons(ui) == [], "HUD to auto-hide after 4s", timeout=8.0)
    elapsed = time.monotonic() - t0
    assert 3.2 <= elapsed <= 7.5
    c = cover(ui)
    assert abs(c.x - 180) <= 2 and abs(c.y - 180) <= 2


def test_favorite_heart_toggles_and_persists(stack, ui, mpd):
    now_playing(ui, mpd, DAWN)
    fav_path = os.path.join(stack.data, "favorites.txt")
    assert fav_button(ui).text == "♡"
    tap(ui, fav_button(ui))
    until(lambda: fav_button(ui).text == "♥", "heart to fill")
    assert os.path.exists(fav_path)
    assert open(fav_path).read().splitlines() == [DAWN]
    tap(ui, fav_button(ui))
    until(lambda: fav_button(ui).text == "♡", "heart to clear")
    assert open(fav_path).read().splitlines() == []


def test_transport_buttons_drive_mpd(ui, mpd):
    now_playing(ui, mpd, LONG, LONG, LONG, play=False)
    tap(ui, transport(ui)[1])
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "0", what="playing song 0")
    tap(ui, transport(ui)[2])
    mpd.wait(lambda s: s["song"] == "1", what="next song")
    tap(ui, transport(ui)[2])
    mpd.wait(lambda s: s["song"] == "2", what="next song")
    tap(ui, transport(ui)[0])
    mpd.wait(lambda s: s["song"] == "1", what="previous song")
    tap(ui, transport(ui)[1])
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    assert ui.wait(lambda s: s["state"] == PAUSE)["pos"] == 1
    tap(ui, transport(ui)[1])
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "1", what="resumed")


def test_queue_button_opens_queue(ui, mpd):
    now_playing(ui, mpd, LONG)
    tap(ui, queue_button(ui))
    assert ui.state()["nav"] == "home>nowplaying>queue"
    assert [r.text for r in ui.rows().items if not r.header] == ["Long Song"]


def test_menu_items(ui, mpd):
    now_playing(ui, mpd, LONG)
    assert open_menu(ui) == MENU
    ui.back()
    assert ui.state()["modal"] == 0


def test_play_order_pick_sets_mpd_flags(ui, mpd):
    now_playing(ui, mpd, LONG)
    current = "Sequential, no loop"
    assert flags(mpd.status()) == ORDERS[current]
    for label in ["Shuffle", "Repeat one", "Single track", "Sequential", "Sequential, no loop"]:
        st = menu(ui, "Play order")
        assert (st["modalk"], st["modalt"]) == ("pick", "Play order")
        assert ui.rows().texts() == list(ORDERS)
        assert active(ui) == [current]
        ui.tap_row(label)
        mpd.wait(lambda s: flags(s) == ORDERS[label], what=f"order {label}")
        assert ui.state()["modal"] == 0
        current = label


def test_menu_queue_opens_queue(ui, mpd):
    now_playing(ui, mpd, LONG)
    menu(ui, "Queue")
    assert ui.state()["nav"] == "home>nowplaying>queue"


def test_menu_start_radio_appends_tracks(ui, mpd):
    now_playing(ui, mpd, DAWN)
    assert len(mpd.queue()) == 1
    menu(ui, "Start radio")
    mpd.wait(lambda s: int(s.get("playlistlength", 0)) > 1, what="radio tracks appended")
    files = [r["file"] for r in mpd.queue()]
    assert files[0] == DAWN
    assert len(files) == len(set(files))


def test_menu_add_to_playlist(ui, mpd):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Add to playlist…")
    assert (st["modalk"], st["modalt"]) == ("menu", "Add to playlist")
    ui.row(0)
    assert ui.state()["modalk"] == "text"
    ui.type("Faves")
    assert ui.wait_toast(st["toastn"])["toast"] == 'Added 1 to "Faves"'
    assert mpd.playlist("Faves") == [LONG]
    st = menu(ui, "Add to playlist…")
    ui.tap_row("Faves")
    assert ui.wait_toast(st["toastn"])["toast"] == 'Added 1 to "Faves"'
    assert mpd.playlist("Faves") == [LONG, LONG]


def test_menu_go_to_folder(stack, ui, mpd):
    now_playing(ui, mpd, LONG)
    menu(ui, "Go to folder")
    st = ui.state()
    assert (st["nav"], st["view"]) == ("home>folders", f"{stack.music}/Long")
    assert active(ui) == ["Long Song.flac"]


def test_menu_lyrics_opens_synced_lyrics(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    st = menu(ui, "Lyrics")
    assert (st["modalk"], st["cvpage"], st["synced"], st["lyrsrc"]) == ("custom", 1, 1, "LRC file")
    assert st["lyrline"] >= 0
    lines = ui.cmd("lyrics").lines
    assert [tuple(l.split("\t")) for l in lines[1:]] == [("0", "First light on the hill"), ("1000", "Second line of dawn"),
                                                         ("2000", "Third line, the end")]
    ui.back()
    st = ui.state()
    assert (st["modal"], st["cvpage"]) == (0, -1)


def test_lyrics_follow_playback(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    menu(ui, "Lyrics")
    assert ui.wait(lambda s: s["lyrline"] >= 1, what="next lyric line")["elapsed"] >= 800
    mpd.cmd("pause 1")
    for sec, line in [(2.5, 2), (1.2, 1), (0, 0)]:
        mpd.cmd(f"seek 0 {sec}")
        ui.wait(lambda s: s["lyrline"] == line, what=f"lyric line {line}")


def test_hold_lyric_line_seeks(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    mpd.cmd("pause 1")
    ui.wait(lambda s: s["state"] == PAUSE, what="paused")
    menu(ui, "Lyrics")
    ui.hold(*lyric_line(ui, "Third line, the end"))
    st = mpd.wait(lambda s: float(s["elapsed"]) >= 1.9, what="seek to the third line")
    assert st["state"] == "pause"
    assert abs(float(st["elapsed"]) - 2.0) < 0.05
    assert ui.state()["lyrline"] == 2


def test_empty_queue_shows_nothing_playing(ui):
    ui.goto("nowplaying")
    st = ui.state()
    assert (st["title"], st["qlen"]) == ("", 0)
    assert "Nothing playing" in ui.texts()
    menu(ui, "Add to playlist…")
    assert ui.wait_toast(st["toastn"])["toast"] == "Song not in library yet"
    assert ui.state()["modal"] == 0


def test_menu_lyrics_without_lyrics_toasts(ui, mpd):
    now_playing(ui, mpd, LONG)
    n = ui.wait(lambda s: s["lyrics"] == -1, what="lyrics lookup done")["toastn"]
    menu(ui, "Lyrics")
    assert ui.wait_toast(n)["toast"] == "No lyrics for this song"
    assert ui.state()["modal"] == 0


def test_menu_song_info(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    st = menu(ui, "Song info")
    assert (st["modalk"], st["modalt"]) == ("info", "Song info")
    info = next(t for t in ui.texts("top") if t.startswith("Title:"))
    for line in ["Title: Dawn", "Artist: Alpha Band", "Album: First Light", "Date: 2001", "Genre: Rock",
                 "Format: 44100 Hz, 16 bit, 1 ch", "Lyrics: synced, LRC file, UTF-8, 3 lines", DAWN]:
        assert line in info.split("\n")


def test_menu_cover_style_sets_setting(stack, ui, mpd, dsys):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Cover style")
    assert (st["modalk"], st["modalt"]) == ("pick", "Cover")
    assert ui.rows().texts() == ["None", "Static", "Rotating", "Vinyl", "CD"]
    assert active(ui) == ["Static"]
    for label, val in [("Vinyl", "vinyl"), ("CD", "cd")]:
        mark = stack.watch.mark()
        ui.tap_row(label)
        stack.watch.wait("set", lambda kv: kv["key"] == "ui.cover_mode", since=mark)
        assert dsys.get("ui.cover_mode") == val
        menu(ui, "Cover style")
        assert active(ui) == [label]
    ui.back()


def test_menu_sleep_timer(stack, ui, mpd, dsys):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Sleep timer")
    assert (st["modalk"], st["modalt"]) == ("pick", "Sleep timer")
    assert ui.rows().texts() == ["Off", "15 min", "30 min", "45 min", "1 hour", "1.5 hours", "2 hours"]
    mark = stack.watch.mark()
    ui.tap_row("30 min")
    stack.watch.wait("sleep", lambda kv: kv["left"] == "1800", since=mark)
    assert 1790 <= int(dsys.state()["sleep"]) <= 1800
    menu(ui, "Sleep timer")
    mark = stack.watch.mark()
    ui.tap_row("Off")
    stack.watch.wait("sleep", lambda kv: kv["left"] == "0", since=mark)
    assert dsys.state()["sleep"] == "0"


def test_cover_tap_opens_overlay_and_tap_closes(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    tap(ui, cover_button(ui))
    st = ui.state()
    assert (st["modalk"], st["cvpage"]) == ("custom", 0)
    ui.tap(180, 180)
    st = ui.state()
    assert (st["modal"], st["cvpage"], st["nav"]) == (0, -1, "home>nowplaying")


def test_overlay_swipe_switches_cover_and_lyrics(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    tap(ui, cover_button(ui))
    assert ui.state()["cvpage"] == 0
    ui.swipe(300, 180, 60, 180)
    assert ui.state()["cvpage"] == 1
    ui.swipe(60, 180, 300, 180)
    st = ui.state()
    assert (st["modalk"], st["cvpage"]) == ("custom", 0)
    ui.back()
    assert ui.state()["modal"] == 0


def test_cover_tap_without_cover_or_lyrics_does_nothing(ui, mpd):
    now_playing(ui, mpd, LONG)
    st = ui.wait(lambda s: s["lyrics"] == -1, what="lyrics lookup done")
    assert st["cover"] == 0
    tap(ui, cover_button(ui))
    assert ui.state()["modal"] == 0
    assert buttons(ui) == []


def test_rotate_on_cover_seeks(ui, mpd):
    now_playing(ui, mpd, LONG)
    mpd.wait(lambda s: float(s.get("elapsed", 0)) > 0.2, what="playback started")
    ui.rotate(180, 180, 60, -90, 90)
    ahead = float(mpd.wait(lambda s: float(s["elapsed"]) > 20, what="seek forward")["elapsed"])
    assert 25 <= ahead <= 39.5
    assert ui.wait(lambda s: s["elapsed"] >= 25000)["elapsed"] <= 40000
    ui.rotate(180, 180, 60, 90, -90)
    back = float(mpd.wait(lambda s: float(s["elapsed"]) < ahead - 15, what="seek back")["elapsed"])
    assert back <= 12
    assert ui.state()["title"] == "Long Song"


def test_themes_and_spin_modes(ui, mpd, dsys):
    now_playing(ui, mpd, DAWN)
    assert (cover(ui).w, cover(ui).h) == (196, 196)
    dsys.set("ui.theme", "vinyl")
    until(lambda: cover(ui).w == 94, "vinyl platter label size")
    dsys.set("ui.vinyl_tonearm", "0")
    dsys.set("ui.vinyl_tonearm", "1")
    dsys.set("ui.theme", "braun")
    until(lambda: cover(ui).w == 196, "braun cover size")
    dsys.set("ui.theme", "holo")
    dsys.set("ui.cover_mode", "cd")
    for mode in ("glint", "static", "smooth"):
        dsys.set("ui.spin_mode", mode)
        assert cover(ui).w == 196
    assert len(show_hud(ui)) == 7
    ui.tap(115, 245)
    until(lambda: buttons(ui) == [], "HUD closes after theme/spin test")


def test_nowplaying_swipe_gestures(ui, mpd):
    now_playing(ui, mpd, DAWN, LONG, DAWN)
    assert buttons(ui) == []
    ui.swipe(270, 180, 90, 180, 120)
    mpd.wait(lambda s: s["song"] == "1", what="swipe left next")
    assert buttons(ui) == []
    ui.swipe(90, 180, 270, 180, 120)
    mpd.wait(lambda s: s["song"] == "0", what="swipe right prev")
    assert buttons(ui) == []
    ui.swipe(180, 250, 180, 90, 120)
    ui.wait(lambda s: s["nav"] == "home>nowplaying>queue", what="swipe up opens queue")
    ui.back()
    ui.wait(lambda s: s["nav"] == "home>nowplaying", what="back to nowplaying")
    ui.swipe(180, 90, 180, 250, 120)
    ui.wait(lambda s: s["shade"] == 1, what="swipe down opens shade")
    ui.swipe(180, 300, 180, 120, 120)
    ui.wait(lambda s: s["shade"] == 0, what="shade closes")


def test_menu_eq_bypass_and_equalizer(stack, ui, mpd, dsys):
    now_playing(ui, mpd, LONG)
    st = ui.state()
    menu(ui, "EQ bypass")
    assert dsys.get("eq.bypass") == "1"
    assert ui.wait_toast(st["toastn"])["toast"] == "EQ bypassed"
    st = ui.state()
    menu(ui, "EQ bypass")
    assert dsys.get("eq.bypass") == "0"
    assert ui.wait_toast(st["toastn"])["toast"] == "EQ active"
    st = ui.state()
    menu(ui, "Bit-perfect direct")
    assert dsys.get("audio.direct") == "1"
    assert ui.wait_toast(st["toastn"])["toast"] == "Bit-perfect direct ON"
    st = ui.state()
    menu(ui, "Bit-perfect direct")
    assert dsys.get("audio.direct") == "0"
    assert ui.wait_toast(st["toastn"])["toast"] == "Bit-perfect direct OFF"
    menu(ui, "Equalizer")
    assert ui.state()["nav"] == "home>nowplaying>eq"
