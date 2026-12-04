"""Unit tests for Google Takeout streaming HTML & JSON YouTube Music parser."""

from __future__ import annotations

import json
import zipfile
from datetime import datetime, timezone
from pathlib import Path

from disc_companion.models import TrackInfo
from disc_companion.takeout import (
    compute_affinity,
    iter_takeout_plays,
    match_catalog_affinity,
    normalize_key,
)

# Real Takeout HTML cell structure observed in takeout-20261127T132838Z-1-001.zip
SAMPLE_HTML = (
    '<html><body>'
    '<div class="outer-cell mdl-cell mdl-cell--12-col mdl-shadow--2dp"><div class="mdl-grid">'
    '<div class="header-cell mdl-cell mdl-cell--12-col"><p class="mdl-typography--title">YouTube Music<br></p></div>'
    '<div class="content-cell mdl-cell mdl-cell--6-col mdl-typography--body-1">'
    'Watched\xa0<a href="https://music.youtube.com/watch?v=gM0GRs3OwHU">Don\u2019t Chart</a><br>'
    '<a href="https://www.youtube.com/channel/UC1">Cardi B - Topic</a><br>'
    'Nov 26, 2026, 12:01:12\u202fPM PST<br></div></div></div>'
    '<div class="outer-cell mdl-cell mdl-cell--12-col mdl-shadow--2dp"><div class="mdl-grid">'
    '<div class="header-cell mdl-cell mdl-cell--12-col"><p class="mdl-typography--title">YouTube<br></p></div>'
    '<div class="content-cell mdl-cell mdl-cell--6-col mdl-typography--body-1">'
    'Watched\xa0<a href="https://www.youtube.com/watch?v=vid999">Some Vlog</a><br>'
    '<a href="https://www.youtube.com/channel/UC2">Vlogger</a><br>'
    'Nov 26, 2026, 11:00:00\u202fAM PST<br></div></div></div>'
    '<div class="outer-cell mdl-cell mdl-cell--12-col mdl-shadow--2dp"><div class="mdl-grid">'
    '<div class="header-cell mdl-cell mdl-cell--12-col"><p class="mdl-typography--title">YouTube Music<br></p></div>'
    '<div class="content-cell mdl-cell mdl-cell--6-col mdl-typography--body-1">'
    'Watched\xa0<a href="https://music.youtube.com/watch?v=bUBgTH7q4FY">RCKSTRL!VING (Official Audio)</a><br>'
    '<a href="https://www.youtube.com/channel/UC3">Release - Topic</a><br>'
    'Nov 25, 2026, 3:32:22\u202fPM PST<br></div></div></div>'
    '</body></html>'
)


def test_normalize_key_strips_topic_and_noise():
    assert normalize_key("Cardi B - Topic") == "cardi b"
    assert normalize_key("Don\u2019t Chart (Official Audio)") == "don t chart"
    assert normalize_key("Track [Remastered 2024]") == "track"


def test_stream_html_zip_filters_ytm_and_parses_dates(tmp_path: Path):
    zpath = tmp_path / "takeout.zip"
    with zipfile.ZipFile(zpath, "w") as zf:
        zf.writestr("Takeout/YouTube and YouTube Music/history/watch-history.html", SAMPLE_HTML)

    plays = list(iter_takeout_plays(zpath))
    assert len(plays) == 2
    assert plays[0].title == "Don\u2019t Chart"
    assert plays[0].artist == "Cardi B"
    assert plays[0].video_id == "gM0GRs3OwHU"
    assert plays[0].watched_at == datetime(2026, 11, 26, 12, 1, 12, tzinfo=timezone.utc)
    assert plays[1].artist == "Release"

    aff = compute_affinity(plays, now=datetime(2026, 11, 26, 12, 1, 12, tzinfo=timezone.utc))
    assert aff.total_plays == 2
    # Generic "Release - Topic" excluded from artist_weights, kept in title_weights
    assert "cardi b" in aff.artist_weights
    assert "release" not in aff.artist_weights
    assert "rckstrl ving" in aff.title_weights

    catalog = [
        TrackInfo(uri="Cardi B/Don't Chart.flac", artist="Cardi B", title="Don't Chart"),
        TrackInfo(uri="Other/Song.flac", artist="Unrelated", title="Nothing"),
    ]
    matches = match_catalog_affinity(catalog, aff)
    assert len(matches) == 1
    assert matches[0][0].uri == "Cardi B/Don't Chart.flac"


def test_json_fallback_parser(tmp_path: Path):
    jpath = tmp_path / "watch-history.json"
    jpath.write_text(
        json.dumps(
            [
                {
                    "header": "YouTube Music",
                    "title": "Watched Morning Road",
                    "titleUrl": "https://music.youtube.com/watch?v=abc123",
                    "subtitles": [{"name": "Alpha Band - Topic"}],
                    "time": "2026-11-20T10:00:00Z",
                },
                {
                    "header": "YouTube",
                    "title": "Watched Tech Review",
                    "titleUrl": "https://www.youtube.com/watch?v=xyz999",
                    "time": "2026-11-20T11:00:00Z",
                },
            ]
        ),
        encoding="utf-8",
    )
    plays = list(iter_takeout_plays(jpath))
    assert len(plays) == 1
    assert plays[0].artist == "Alpha Band"
    assert plays[0].title == "Morning Road"
    assert plays[0].video_id == "abc123"
