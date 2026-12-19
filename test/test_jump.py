import os

import pytest

from harness.ui import PLAY
from harness.util import until

pytestmark = pytest.mark.ui

DAWN = "Alpha Band/First Light/01 Dawn.flac"
NOON = "Alpha Band/First Light/03 High Noon.flac"
LEFT = "Beta Duo/Twin Peaks/01 Left.ogg"


def write_file(path, lines):
    with open(path, "w") as f:
        for line in lines:
            f.write(line + "\n")


def headers(ui):
    return [r.text for r in ui.rows().items if r.header]


def test_jump_empty_history_surfaces_recently_added_and_plays(ui, mpd):
    ui.tapt("Jump Back In")
    assert ui.state()["nav"] == "home>jump"
    assert headers(ui) == ["Quick Mixes", "Recently Added"]
    assert "Recently Added Mix" in ui.rows().texts()
    ui.tap_row("Recently Added Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="mix playing")
    assert mpd.status()["random"] == "1"


def test_jump_renders_all_five_sections_and_plays_favorites_mix(stack, ui, mpd):
    write_file(
        os.path.join(stack.data, "history.tsv"),
        [
            f"1000\t{DAWN}\tAlpha Band\tFirst Light\tDawn\tRock\t2001\t120000",
            f"2000\t{LEFT}\tBeta Duo\tTwin Peaks\tLeft\tJazz\t2010\t90000",
            f"3000\t{DAWN}\tAlpha Band\tFirst Light\tDawn\tRock\t2001\t150000",
        ],
    )
    write_file(os.path.join(stack.data, "favorites.txt"), [NOON, DAWN])

    ui.goto("jump")
    assert headers(ui) == ["Quick Mixes", "Recently Played", "Heavy Rotation", "Favorites", "Recently Added"]
    rows = ui.rows().items
    heavy_hdr = next(r.i for r in rows if r.header and r.text == "Heavy Rotation")
    assert rows[heavy_hdr + 1].text == "Dawn"
    assert rows[heavy_hdr + 1].right == "2×"

    ui.tap_row("Favorites Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="favorites mix playing")
    assert set(r["file"] for r in mpd.queue()) == {DAWN, NOON}


def test_jump_hold_favorite_removes_it(stack, ui, mpd):
    fav_path = os.path.join(stack.data, "favorites.txt")
    write_file(fav_path, [DAWN, LEFT])

    ui.goto("jump")
    rows = ui.rows().items
    fav_hdr = next(r.i for r in rows if r.header and r.text == "Favorites")
    first_fav = rows[fav_hdr + 1]
    ui.row(first_fav.i, "hold")
    assert ui.state()["modalk"] == "menu"
    ui.tap_row("Remove favorite")
    until(lambda: open(fav_path).read().splitlines() == [DAWN], "favorite removed")
    until(lambda: [r.text for r in ui.rows().items if r.header and r.text == "Favorites"] == ["Favorites"]
          and ui.rows().items[next(r.i for r in ui.rows().items if r.header and r.text == "Favorites") + 1].text == "Dawn",
          "feed refreshed")


TOD_TITLES = {"Morning Mix", "Afternoon Mix", "Evening Mix", "Late Night Mix"}

FEATURES = [
    "Alpha Band/First Light/01 Dawn.flac\t148.0\t0.92",
    "Alpha Band/First Light/02 Morning Road.flac\t140.0\t0.88",
    "Alpha Band/First Light/03 High Noon.flac\t155.0\t0.95",
    "Alpha Band/First Light/04 Dusk.flac\t76.0\t0.18",
    "Alpha Band/Second Wind/01 Gust.mp3\t132.0\t0.81",
    "Alpha Band/Second Wind/02 Breeze.mp3\t82.0\t0.24",
    "Alpha Band/Second Wind/03 Gale.mp3\t162.0\t0.97",
    "Beta Duo/Twin Peaks/01 Left.ogg\t70.0\t0.15",
    "Beta Duo/Twin Peaks/02 Right.ogg\t78.0\t0.22",
    "Beta Duo/Twin Peaks/03 Center.ogg\t85.0\t0.28",
    "Gamma Solo/Opus Pocus/01 Spell.opus\t138.0\t0.86",
    "Gamma Solo/Opus Pocus/02 Wand.opus\t68.0\t0.12",
    "Gamma Solo/Opus Pocus/03 Hat.opus\t144.0\t0.90",
]


def test_jump_daily_mix_plays_ordered(ui, mpd):
    ui.goto("jump")
    rows = ui.rows()
    texts = rows.texts()
    assert "Daily Mix" in texts
    assert "Discovery Mix" in texts
    assert any(t in TOD_TITLES for t in texts)
    assert "High Energy" not in texts
    assert "Chill & Mellow" not in texts

    daily_row = next(r for r in rows.items if r.text == "Daily Mix")
    assert daily_row.sub
    assert "song" in daily_row.right

    ui.tap_row("Daily Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="daily mix playing")
    st = mpd.status()
    assert st["random"] == "0"
    assert st["repeat"] == "0"
    assert len(mpd.queue()) > 0


def test_jump_hold_daily_mix_remix_fresh_batch(ui, mpd):
    ui.goto("jump")
    ui.tap_row("Daily Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="initial daily mix playing")
    first_queue = [r["file"] for r in mpd.queue()]
    assert first_queue

    ui.back()
    ui.wait(lambda s: s["nav"] == "home>jump", what="back to jump")
    toast_before = ui.state()["toastn"]
    ui.hold_row("Daily Mix")
    assert ui.state()["modalk"] == "menu"
    ui.tap_row("Remix (fresh batch)")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="remixed daily mix playing")
    ui.wait_toast(toast_before)

    st = mpd.status()
    assert st["random"] == "0"
    assert st["repeat"] == "0"
    remixed_queue = [r["file"] for r in mpd.queue()]
    assert len(remixed_queue) > 0
    assert remixed_queue != first_queue


def test_jump_features_surfaces_mood_mixes_and_plays_ordered(stack, ui, mpd):
    write_file(os.path.join(stack.data, "features.tsv"), FEATURES)

    ui.goto("jump")
    texts = ui.rows().texts()
    assert "High Energy" in texts
    assert "Chill & Mellow" in texts

    ui.tap_row("High Energy")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="high energy playing")
    st = mpd.status()
    assert st["random"] == "0"
    assert st["repeat"] == "0"
    assert len(mpd.queue()) > 0

    ui.back()
    ui.wait(lambda s: s["nav"] == "home>jump", what="back to jump")
    ui.tap_row("Chill & Mellow")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="chill playing")
    st = mpd.status()
    assert st["random"] == "0"
    assert st["repeat"] == "0"
    assert len(mpd.queue()) > 0
