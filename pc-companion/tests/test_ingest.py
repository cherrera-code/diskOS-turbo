"""Unit tests for audio ingest pipeline (rsgain wrapper, circular covers, SFTP/USB upload)."""

from __future__ import annotations

import json
import shutil
import struct
import subprocess
from pathlib import Path

import pytest
from PIL import Image

from disc_companion.ingest import (
    extract_album_covers,
    ingest_directory,
    make_circular_cover,
    make_square_cover,
    normalize_albumartist,
    normalize_metadata,
    organize_canonical_tree,
    run_replaygain,
    sanitize_exfat_name,
    sanitize_exfat_tree,
)
from disc_companion.models import DeviceTarget


def _make_sample_album(root: Path) -> Path:
    album = root / "TestAlbum"
    album.mkdir(parents=True)
    (album / "01 Track.flac").write_bytes(b"fLaC-mock-audio-samples")
    (album / "02 Track.mp3").write_bytes(b"ID3-mock-audio-samples")
    (album / "notes.txt").write_text("ignore me", encoding="utf-8")
    img = Image.new("RGB", (500, 300), (40, 120, 200))
    img.save(album / "cover.jpg", format="JPEG")
    return album


def test_rsgain_missing_gives_clear_hint(tmp_path: Path):
    album = _make_sample_album(tmp_path)
    applied, reason = run_replaygain(album, dry_run=False, which_fn=lambda _n: None)
    assert applied is False
    assert reason is not None and "paru -S rsgain" in reason


def test_rsgain_invocation_does_not_modify_audio_samples(tmp_path: Path):
    album = _make_sample_album(tmp_path)
    before = (album / "01 Track.flac").read_bytes()
    seen_cmds: list[list[str]] = []
    seen_presets: list[str] = []

    def fake_run(cmd, **_kwargs):
        seen_cmds.append(list(cmd))
        preset_idx = cmd.index("-p") + 1
        seen_presets.append(Path(cmd[preset_idx]).read_text(encoding="utf-8"))
        return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")

    applied, reason = run_replaygain(
        album,
        dry_run=False,
        runner=fake_run,
        which_fn=lambda name: "/usr/bin/rsgain" if name == "rsgain" else None,
    )
    assert applied is True
    assert reason is None
    assert len(seen_cmds) == 1
    assert seen_cmds[0][:3] == ["/usr/bin/rsgain", "easy", "-p"]
    assert seen_cmds[0][4:] == [str(album)]
    assert seen_presets and "OpusMode=s" in seen_presets[0]
    assert "TargetLoudness=-18" in seen_presets[0]
    assert (album / "01 Track.flac").read_bytes() == before


def test_run_replaygain_opus_writes_rfc7845_r128_tags(tmp_path: Path):
    if not shutil.which("rsgain") or not shutil.which("ffmpeg") or not shutil.which("ffprobe"):
        pytest.skip("rsgain, ffmpeg, and ffprobe are required")

    album = tmp_path / "OpusAlbum"
    album.mkdir()
    opus_path = album / "01. Tone.opus"
    mk = subprocess.run(
        [
            "ffmpeg",
            "-y",
            "-f",
            "lavfi",
            "-i",
            "sine=frequency=440:duration=1",
            "-af",
            "volume=-3dB",
            "-c:a",
            "libopus",
            str(opus_path),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    assert mk.returncode == 0, mk.stderr

    applied, reason = run_replaygain(album, dry_run=False)
    assert applied is True
    assert reason is None

    probe = subprocess.run(
        ["ffprobe", "-v", "error", "-of", "json", "-show_entries", "format_tags:stream_tags", str(opus_path)],
        capture_output=True,
        text=True,
        check=True,
    )
    info = json.loads(probe.stdout)
    merged_tags: dict[str, str] = {}
    for src in [info.get("format", {}), *info.get("streams", [])]:
        for k, v in (src.get("tags") or {}).items():
            merged_tags[k.upper()] = str(v)

    assert "R128_TRACK_GAIN" in merged_tags
    assert "R128_ALBUM_GAIN" in merged_tags
    int(merged_tags["R128_TRACK_GAIN"])
    int(merged_tags["R128_ALBUM_GAIN"])
    assert "REPLAYGAIN_TRACK_GAIN" not in merged_tags
    assert "REPLAYGAIN_ALBUM_GAIN" not in merged_tags

    raw = opus_path.read_bytes()
    head_idx = raw.index(b"OpusHead")
    (output_gain,) = struct.unpack_from("<h", raw, head_idx + 16)
    assert output_gain == 0


def test_cover_square_and_circular_mask(tmp_path: Path):
    album = _make_sample_album(tmp_path)
    sq_out = make_square_cover(album / "cover.jpg", tmp_path / "out" / "sq.jpg", size=360)
    ci_out = make_circular_cover(album / "cover.jpg", tmp_path / "out" / "ci.png", size=172)

    with Image.open(sq_out) as sq:
        assert sq.size == (360, 360)
        assert sq.mode == "RGB"
    with Image.open(ci_out) as ci:
        assert ci.size == (172, 172)
        assert ci.mode == "RGBA"
        # Corner pixel outside circle must be transparent; center pixel opaque
        assert ci.getpixel((0, 0))[3] == 0
        assert ci.getpixel((86, 86))[3] == 255


def test_ingest_sftp_and_usb_mocked(tmp_path: Path):
    album = _make_sample_album(tmp_path)
    cmds: list[list[str]] = []
    updates: list[str | None] = []

    def fake_run(cmd, **_kwargs):
        cmds.append(list(cmd))
        return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")

    class FakeMpdCtx:
        def __init__(self, _t: DeviceTarget) -> None:
            pass

        def __enter__(self):
            return self

        def __exit__(self, *_a):
            return None

        def trigger_update(self, path: str | None = None) -> str:
            updates.append(path)
            return "42"

    res_sftp = ingest_directory(
        album,
        target=DeviceTarget(host="10.0.0.41"),
        transport="sftp",
        do_prepare_covers=True,
        cover_out_dir=tmp_path / "thumbs",
        remote_subdir="Albums",
        runner=fake_run,
        which_fn=lambda name: f"/usr/bin/{name}" if name in ("rsgain", "rsync") else None,
        mpd_factory=FakeMpdCtx,  # type: ignore[arg-type]
    )
    assert res_sftp.replaygain_applied is True
    assert "cover.jpg" in res_sftp.covers_extracted
    assert len(res_sftp.covers_prepared) == 2
    assert res_sftp.uploaded_files == ["01 Track.flac", "02 Track.mp3"]
    assert res_sftp.mpd_update_job == "42"
    assert updates == ["Albums/TestAlbum"]
    assert any(c[0] == "/usr/bin/rsync" for c in cmds)

    fake_disc_sh = tmp_path / "disc-sh"
    fake_disc_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    cmds.clear()
    res_usb = ingest_directory(
        album,
        transport="usb",
        skip_replaygain=True,
        disc_sh_path=fake_disc_sh,
        runner=fake_run,
        mpd_factory=FakeMpdCtx,  # type: ignore[arg-type]
    )
    assert res_usb.transport == "usb"
    assert res_usb.replaygain_applied is False
    assert res_usb.covers_extracted == []
    assert sum(1 for c in cmds if "--push" in c) == 3


def test_exfat_sanitize_and_albumartist(tmp_path: Path):
    assert sanitize_exfat_name('01: What? "Test" . ') == "01_ What_ _Test_"
    album = tmp_path / "Artist: Live?"
    album.mkdir()
    bad_track = album / '01: Track*?.flac'
    bad_track.write_bytes(b"fLaC")

    renamed = sanitize_exfat_tree(tmp_path)
    assert len(renamed) == 2
    assert (tmp_path / "Artist_ Live_" / "01_ Track__.flac").is_file()

    seen_set: list[list[str]] = []

    def fake_metaflac(cmd, **_kwargs):
        if "--show-tag=ALBUMARTIST" in cmd:
            return subprocess.CompletedProcess(cmd, 0, stdout="ARTIST=Kessoku Band\nALBUMARTIST=\n", stderr="")
        seen_set.append(list(cmd))
        return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

    fixed = normalize_albumartist(
        tmp_path,
        runner=fake_metaflac,
        which_fn=lambda n: "/usr/bin/metaflac" if n == "metaflac" else None,
    )
    assert fixed == ["Artist_ Live_/01_ Track__.flac"]
    assert seen_set and "--set-tag=ALBUMARTIST=Kessoku Band" in seen_set[0]


def test_extract_album_covers_embedded_and_resize(tmp_path: Path):
    # Case 1: embedded cover extracted via metaflac mock
    a1 = tmp_path / "EmbeddedAlbum"
    a1.mkdir()
    (a1 / "01.flac").write_bytes(b"fLaC")

    def fake_extract(cmd, **_kwargs):
        for arg in cmd:
            if arg.startswith("--export-picture-to="):
                out_p = Path(arg.split("=", 1)[1])
                Image.new("RGBA", (800, 600), (10, 120, 220, 255)).save(out_p, format="PNG")
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")
        return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="")

    # Case 2: non-compliant progressive / oversized folder cover normalized to 500x500 baseline cover.jpg
    a2 = tmp_path / "FolderAlbum"
    a2.mkdir()
    (a2 / "01.flac").write_bytes(b"fLaC")
    Image.new("RGB", (900, 700), (200, 50, 30)).save(a2 / "folder.png", format="PNG")

    out = extract_album_covers(
        tmp_path,
        size=500,
        runner=fake_extract,
        which_fn=lambda n: "/usr/bin/metaflac" if n == "metaflac" else None,
    )
    assert sorted(out) == ["EmbeddedAlbum/cover.jpg", "FolderAlbum/cover.jpg"]
    for sub in ("EmbeddedAlbum/cover.jpg", "FolderAlbum/cover.jpg"):
        with Image.open(tmp_path / sub) as im:
            assert im.size == (500, 500)
            assert im.mode == "RGB"
            assert not im.info.get("progressive")


def test_normalize_metadata_breaks_hardlinks_and_organizes_tree(tmp_path: Path):
    src = tmp_path / "src"
    seed = tmp_path / "seed"
    out = tmp_path / "clean"
    src.mkdir()
    seed.mkdir()

    seed_flac = seed / "01. Dawn.flac"
    seed_flac.write_bytes(b"fLaC-seed")
    src_flac = src / "01. Dawn.flac"
    src_flac.hardlink_to(seed_flac)
    assert src_flac.stat().st_nlink == 2

    Image.new("RGB", (400, 400), (80, 90, 100)).save(src / "cover.jpg", format="JPEG")
    (src / "01. Dawn.lrc").write_text("[00:01.00] Dawn\n", encoding="utf-8")

    cmds: list[list[str]] = []

    def fake_metaflac(cmd, **_kwargs):
        if any(a.startswith("--show-tag=") for a in cmd):
            return subprocess.CompletedProcess(
                cmd,
                0,
                stdout="ARTIST=LiSA\nALBUMARTIST=\nALBUM=LANDER\nGENRE=JPop\nDATE=2022.11.16\n",
                stderr="",
            )
        cmds.append(list(cmd))
        return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

    updated = normalize_metadata(
        src,
        runner=fake_metaflac,
        which_fn=lambda n: "/usr/bin/metaflac" if n == "metaflac" else None,
    )
    assert updated == ["01. Dawn.flac"]
    assert src_flac.stat().st_nlink == 1
    assert seed_flac.stat().st_nlink == 1
    assert any("--set-tag=GENRE=J-Pop" in c for c in cmds)
    assert any("--set-tag=DATE=2022-11-16" in c for c in cmds)

    org = organize_canonical_tree(
        src,
        out,
        runner=fake_metaflac,
        which_fn=lambda n: "/usr/bin/metaflac" if n == "metaflac" else None,
    )
    assert org == ["LiSA/2022 - LANDER/01. Dawn.flac"]
    assert (out / "LiSA" / "2022 - LANDER" / "01. Dawn.flac").is_file()
    assert (out / "LiSA" / "2022 - LANDER" / "01. Dawn.lrc").is_file()
    assert (out / "LiSA" / "2022 - LANDER" / "cover.jpg").is_file()
