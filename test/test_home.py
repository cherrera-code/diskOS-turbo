import pytest

from harness.ui import PLAY

pytestmark = pytest.mark.ui

TILES = {"Jump Back In": "jump", "Playing": "nowplaying", "Folders": "folders", "Playlists": "playlists",
         "Library": "library", "Queue": "queue", "Settings": "settings"}


def shade_open(ui):
    ui.swipe(180, 6, 180, 200)
    assert ui.state()["shade"] == 1


def shade_buttons(ui):
    return [t for t in ui.targets() if t.kind == "button"]


def test_home_shows_six_tiles(ui):
    assert ui.state()["nav"] == "home"
    assert sorted(t.text for t in ui.targets()) == sorted(TILES)


@pytest.mark.parametrize("tile", TILES)
def test_tile_opens_screen_and_back_returns(ui, tile):
    ui.tapt(tile)
    assert ui.state()["nav"] == "home>" + TILES[tile]
    ui.back()
    assert ui.state()["nav"] == "home"


def test_back_swipe_from_left_edge(ui):
    ui.tapt("Library")
    ui.swipe(4, 180, 140, 182, 220)
    assert ui.state()["nav"] == "home"


def test_home_command_pops_everything(ui):
    ui.tapt("Settings")
    ui.tapt("Display")
    assert ui.state()["nav"] == "home>settings>settings_page"
    ui.home()
    st = ui.state()
    assert (st["nav"], st["modal"], st["shade"]) == ("home", 0, 0)


@pytest.mark.parametrize("name", ["home", "jump", "folders", "nowplaying", "queue", "playlists", "library", "settings",
                                  "wifi", "bluetooth", "eq"])
def test_goto_every_named_screen(ui, name):
    ui.goto(name)
    assert ui.state()["nav"].split(">")[-1] == name


def test_goto_unknown_screen_is_an_error(ui):
    assert ui.raw("goto", "nowhere").error == "unknown screen"


def test_shade_opens_and_closes(ui):
    shade_open(ui)
    ui.swipe(180, 300, 180, 100)
    assert ui.state()["shade"] == 0
    shade_open(ui)
    ui.back()
    assert ui.state()["shade"] == 0


def test_shade_transport_controls_drive_mpd(stack, ui, mpd):
    mpd.cmd('add "Alpha Band/First Light"')
    shade_open(ui)
    prev, play, nxt = shade_buttons(ui)[:3]
    ui.tap(play.x, play.y)
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    first = mpd.current()["file"]
    ui.tap(nxt.x, nxt.y)
    mpd.wait(lambda s: s.get("song") == "1", what="next song")
    assert mpd.current()["file"] != first
    ui.tap(prev.x, prev.y)
    mpd.wait(lambda s: s.get("song") == "0", what="previous song")
    ui.tap(play.x, play.y)
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    assert ui.wait(lambda s: s["state"] != PLAY)["shade"] == 1


def test_shade_song_card_opens_now_playing(ui, mpd):
    mpd.cmd('add "Alpha Band/First Light/01 Dawn.flac"')
    mpd.cmd("play 0")
    ui.wait(lambda s: s["title"] == "Dawn", what="song in UI")
    shade_open(ui)
    ui.tapt("Dawn")
    st = ui.state()
    assert (st["shade"], st["nav"]) == (0, "home>nowplaying")


@pytest.mark.parametrize("key, idx", [("wifi.enabled", 3), ("bt.enabled", 4)])
def test_shade_radio_toggles_flip_setting(stack, ui, dsys, key, idx):
    before = dsys.get(key)
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    mark = stack.watch.mark()
    ui.tap(b.x, b.y)
    stack.watch.wait("set", lambda kv: kv["key"] == key, since=mark)
    assert dsys.get(key) != before


@pytest.mark.parametrize("idx, screen", [(3, "wifi"), (4, "bluetooth")])
def test_shade_radio_long_press_opens_screen(ui, idx, screen):
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    ui.hold(b.x, b.y, 700)
    st = ui.state()
    assert (st["shade"], st["nav"]) == (0, "home>" + screen)


@pytest.mark.parametrize("idx, nav", [(-2, "home"), (-1, "home>settings")])
def test_shade_home_and_settings_buttons(ui, idx, nav):
    ui.tapt("Library")
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    ui.tap(b.x, b.y)
    assert ui.state()["nav"] == nav


def test_shade_volume_slider_sets_volume(stack, ui, dsys):
    shade_open(ui)
    vol = [t for t in ui.targets() if t.kind == "slider"][0]
    mark = stack.watch.mark()
    ui.tap(vol.x - vol.w // 2 + vol.w // 5, vol.y)
    stack.watch.wait("vol", since=mark)
    v = int(dsys.state()["vol"])
    assert 10 <= v <= 30
