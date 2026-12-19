"""Unit tests for Pydantic v2 models."""

import pytest
from pydantic import ValidationError

from disc_companion.models import (
    DeviceTarget,
    HistoryEntry,
    MixConfig,
    MixPlaylist,
    PlayerStatus,
    TrackInfo,
)


def test_device_target_defaults_and_port_validation():
    t = DeviceTarget()
    assert t.host == "snowsky-disk-fa08.local"
    assert t.mpd_port == 6600
    assert t.ssh_user == "root"

    with pytest.raises(ValidationError):
        DeviceTarget(mpd_port=0)
    with pytest.raises(ValidationError):
        DeviceTarget(mpd_port=70000)


def test_history_entry_and_track_info_validation():
    h = HistoryEntry(ts=1700000000, uri="Band/01.flac", artist="Band", ms_played=32000)
    assert h.uri == "Band/01.flac"

    with pytest.raises(ValidationError):
        HistoryEntry(ts=-1, uri="Band/01.flac")
    with pytest.raises(ValidationError):
        HistoryEntry(ts=10, uri="")

    tr = TrackInfo(uri="Band/01.flac", album_artist="Album Artist")
    assert tr.effective_artist == "Album Artist"


def test_mix_playlist_to_m3u_and_config_bounds():
    pl = MixPlaylist(name="Favorites", filename="Favorites.m3u", uris=["a.flac", "b.flac"])
    assert pl.to_m3u() == "#EXTM3U\na.flac\nb.flac\n"

    cfg = MixConfig(seed="daily", salt=2, discovery_ratio=0.30, adaptive_forgotten=True)
    assert cfg.seed == "daily"
    assert cfg.salt == 2
    assert cfg.discovery_ratio == 0.30
    assert cfg.adaptive_forgotten is True

    with pytest.raises(ValidationError):
        MixConfig(daily_mix_size=0)
    with pytest.raises(ValidationError):
        MixConfig(discovery_ratio=1.5)
    with pytest.raises(ValidationError):
        MixConfig(salt=-1)
    with pytest.raises(ValidationError):
        PlayerStatus(volume=150)
