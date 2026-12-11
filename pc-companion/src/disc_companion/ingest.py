"""Audio ingest pipeline: ReplayGain 2.0 (rsgain), circular cover prep, SFTP/USB upload, MPD update."""

from __future__ import annotations

import re
import shlex
import shutil
import subprocess
import tempfile
from collections.abc import Callable
from pathlib import Path
from typing import Literal

from PIL import Image, ImageDraw

from .models import DeviceTarget, IngestResult
from .mpd_client import DiscMpdClient

AUDIO_EXTS = {
    ".flac",
    ".mp3",
    ".ogg",
    ".opus",
    ".m4a",
    ".aac",
    ".wav",
    ".aiff",
    ".wv",
    ".ape",
    ".dsf",
    ".dff",
}
COVER_NAMES = (
    "cover.jpg",
    "cover.jpeg",
    "cover.png",
    "folder.jpg",
    "folder.jpeg",
    "folder.png",
    "front.jpg",
    "front.png",
)


def find_audio_files(source_dir: Path) -> list[Path]:
    return sorted(
        p for p in source_dir.rglob("*") if p.is_file() and p.suffix.lower() in AUDIO_EXTS
    )


def find_cover_images(source_dir: Path) -> list[Path]:
    found: list[Path] = []
    seen_dirs: set[Path] = set()
    for p in sorted(source_dir.rglob("*")):
        if not p.is_file():
            continue
        if p.parent in seen_dirs:
            continue
        if p.name.lower() in COVER_NAMES:
            found.append(p)
            seen_dirs.add(p.parent)
    return found


_EXFAT_ILLEGAL_RE = re.compile(r'[<>:"/\\|?*\x00-\x1f]')


def sanitize_exfat_name(name: str) -> str:
    """Replace exFAT-illegal filename characters while preserving Unicode text."""
    cleaned = _EXFAT_ILLEGAL_RE.sub("_", name).rstrip(" .")
    return cleaned or "_"


def sanitize_exfat_tree(source_dir: Path, dry_run: bool = False) -> list[str]:
    """Rename files and directories under source_dir to be exFAT-safe (bottom-up)."""
    renamed: list[str] = []
    paths = sorted(source_dir.rglob("*"), key=lambda p: len(p.parts), reverse=True)
    for p in paths:
        safe = sanitize_exfat_name(p.name)
        if safe == p.name:
            continue
        target = p.with_name(safe)
        if target.exists() and target != p:
            stem = Path(safe).stem if p.is_file() else safe
            suffix = Path(safe).suffix if p.is_file() else ""
            idx = 1
            while target.exists():
                target = p.with_name(f"{stem}_{idx}{suffix}")
                idx += 1
        old_rel = str(p.relative_to(source_dir))
        new_rel = str(target.relative_to(source_dir))
        if not dry_run:
            p.rename(target)
        renamed.append(f"{old_rel} -> {new_rel}")
    return renamed


_GENRE_CANONICAL: dict[str, str] = {
    "jpop": "J-Pop",
    "j-pop": "J-Pop",
    "j pop": "J-Pop",
    "jrock": "J-Rock",
    "j-rock": "J-Rock",
    "j rock": "J-Rock",
    "hiphop/rap": "Hip-Hop/Rap",
    "hip-hop/rap": "Hip-Hop/Rap",
    "vtuber": "VTuber",
}
_DATE_DOT_RE = re.compile(r"^(\d{4})[./-](\d{2})[./-](\d{2})$")


def normalize_genre_value(genre: str) -> str:
    cleaned = genre.strip()
    return _GENRE_CANONICAL.get(cleaned.lower(), cleaned)


def normalize_date_value(date_str: str) -> str:
    cleaned = date_str.strip()
    m = _DATE_DOT_RE.match(cleaned)
    if m:
        return f"{m.group(1)}-{m.group(2)}-{m.group(3)}"
    if len(cleaned) >= 4 and cleaned[:4].isdigit() and (len(cleaned) == 4 or cleaned[4] in "-./"):
        if len(cleaned) >= 10 and cleaned[4] in "-./" and cleaned[7] in "-./":
            return f"{cleaned[:4]}-{cleaned[5:7]}-{cleaned[8:10]}"
        return cleaned[:4]
    return cleaned


def _copy_if_hardlinked(path: Path) -> None:
    """Break hardlinks (st_nlink > 1) by replacing with an independent file copy before tag mutation."""
    try:
        if path.stat().st_nlink > 1:
            tmp = path.with_name(f".tmp_{path.name}")
            shutil.copy2(path, tmp)
            tmp.replace(path)
    except OSError:
        pass


def normalize_metadata(
    source_dir: Path,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[str]:
    """Normalize ALBUMARTIST, GENRE, and ISO DATE tags across FLAC files without mutating hardlinks."""
    exe = which_fn("metaflac")
    if not exe:
        return []
    updated: list[str] = []
    for p in find_audio_files(source_dir):
        if p.suffix.lower() != ".flac":
            continue
        probe = runner(
            [
                exe,
                "--show-tag=ALBUMARTIST",
                "--show-tag=ARTIST",
                "--show-tag=GENRE",
                "--show-tag=DATE",
                str(p),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if probe.returncode != 0:
            continue
        tags: dict[str, str] = {}
        for line in probe.stdout.splitlines():
            key, sep, val = line.partition("=")
            if not sep:
                continue
            k = key.strip().upper()
            v = val.strip()
            if v and k not in tags:
                tags[k] = v

        args: list[str] = []
        if not tags.get("ALBUMARTIST") and tags.get("ARTIST"):
            args.extend(["--remove-tag=ALBUMARTIST", f"--set-tag=ALBUMARTIST={tags['ARTIST']}"])
        if tags.get("GENRE"):
            norm_genre = normalize_genre_value(tags["GENRE"])
            if norm_genre != tags["GENRE"]:
                args.extend(["--remove-tag=GENRE", f"--set-tag=GENRE={norm_genre}"])
        if tags.get("DATE"):
            norm_date = normalize_date_value(tags["DATE"])
            if norm_date != tags["DATE"]:
                args.extend(["--remove-tag=DATE", f"--set-tag=DATE={norm_date}"])

        if not args:
            continue
        if not dry_run:
            _copy_if_hardlinked(p)
            upd = runner([exe, *args, str(p)], capture_output=True, text=True, check=False)
            if upd.returncode != 0:
                raise RuntimeError(f"metaflac metadata update failed for {p}: {upd.stderr.strip()}")
        updated.append(str(p.relative_to(source_dir)))
    return updated


def organize_canonical_tree(
    source_dir: Path,
    dest_dir: Path,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[str]:
    """Copy audio, cover.jpg, and .lrc sidecars into <dest_dir>/<AlbumArtist>/<Year> - <Album>/ safely."""
    root = Path(source_dir)
    dest_root = Path(dest_dir)
    exe = which_fn("metaflac")
    organized: list[str] = []
    copied_extras: set[Path] = set()

    for audio in find_audio_files(root):
        album_artist = ""
        album = ""
        year = ""
        if audio.suffix.lower() == ".flac" and exe:
            probe = runner(
                [exe, "--show-tag=ALBUMARTIST", "--show-tag=ARTIST", "--show-tag=ALBUM", "--show-tag=DATE", str(audio)],
                capture_output=True,
                text=True,
                check=False,
            )
            if probe.returncode == 0:
                tags: dict[str, str] = {}
                for ln in probe.stdout.splitlines():
                    k, sep, v = ln.partition("=")
                    if sep and v.strip() and k.strip().upper() not in tags:
                        tags[k.strip().upper()] = v.strip()
                album_artist = tags.get("ALBUMARTIST") or tags.get("ARTIST") or ""
                album = tags.get("ALBUM") or ""
                date_val = tags.get("DATE") or ""
                year = date_val[:4] if len(date_val) >= 4 and date_val[:4].isdigit() else ""

        album_artist = sanitize_exfat_name(album_artist or "Unknown Artist")
        album = sanitize_exfat_name(album or audio.parent.name or "Unknown Album")
        album_dir_name = f"{year} - {album}" if year else album
        target_dir = dest_root / album_artist / sanitize_exfat_name(album_dir_name)
        target_audio = target_dir / sanitize_exfat_name(audio.name)
        rel_out = str(target_audio.relative_to(dest_root))
        if not dry_run:
            target_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(audio, target_audio)
            lrc = audio.with_suffix(".lrc")
            if lrc.is_file():
                shutil.copy2(lrc, target_audio.with_suffix(".lrc"))
            cover = audio.parent / "cover.jpg"
            if cover.is_file() and target_dir / "cover.jpg" not in copied_extras:
                shutil.copy2(cover, target_dir / "cover.jpg")
                copied_extras.add(target_dir / "cover.jpg")
        organized.append(rel_out)
    return organized


def normalize_albumartist(
    source_dir: Path,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[str]:
    """Fill blank/missing ALBUMARTIST tags on FLAC tracks from ARTIST via metaflac."""
    exe = which_fn("metaflac")
    if not exe:
        return []
    fixed: list[str] = []
    for p in find_audio_files(source_dir):
        if p.suffix.lower() != ".flac":
            continue
        probe = runner(
            [exe, "--show-tag=ALBUMARTIST", "--show-tag=ARTIST", str(p)],
            capture_output=True,
            text=True,
            check=False,
        )
        if probe.returncode != 0:
            continue
        album_artist = ""
        artist = ""
        for line in probe.stdout.splitlines():
            key, sep, val = line.partition("=")
            if not sep:
                continue
            k = key.strip().upper()
            v = val.strip()
            if k == "ALBUMARTIST" and v:
                album_artist = v
            elif k == "ARTIST" and v and not artist:
                artist = v
        if album_artist or not artist:
            continue
        if not dry_run:
            upd = runner(
                [exe, "--remove-tag=ALBUMARTIST", f"--set-tag=ALBUMARTIST={artist}", str(p)],
                capture_output=True,
                text=True,
                check=False,
            )
            if upd.returncode != 0:
                raise RuntimeError(f"metaflac ALBUMARTIST update failed for {p}: {upd.stderr.strip()}")
        fixed.append(str(p.relative_to(source_dir)))
    return fixed


def _save_baseline_square_jpeg(src: Path, dest: Path, size: int = 500) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    with Image.open(src) as img:
        sq = _center_square(img.convert("RGB")).resize((size, size), Image.Resampling.LANCZOS)
        sq.save(dest, format="JPEG", quality=90, progressive=False, optimize=True)
    return dest


def _is_compliant_cover(path: Path, size: int) -> bool:
    try:
        with Image.open(path) as img:
            return (
                img.format == "JPEG"
                and img.mode == "RGB"
                and not img.info.get("progressive")
                and img.size[0] == img.size[1]
                and img.size[0] <= size
            )
    except OSError:
        return False


def extract_album_covers(
    source_dir: Path,
    size: int = 500,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[str]:
    """Ensure each album folder has a fast baseline 500x500 RGB cover.jpg (extracting embedded art if absent)."""
    extracted: list[str] = []
    metaflac_exe = which_fn("metaflac")
    ffmpeg_exe = which_fn("ffmpeg")
    album_dirs = sorted({p.parent for p in find_audio_files(source_dir)})

    for album_dir in album_dirs:
        dest = album_dir / "cover.jpg"
        existing = next(
            (album_dir / name for name in COVER_NAMES if (album_dir / name).is_file()),
            None,
        )
        if existing is None:
            for cand in sorted(album_dir.iterdir()):
                if cand.is_file() and cand.name.lower() in COVER_NAMES:
                    existing = cand
                    break

        if existing is not None:
            if existing == dest and _is_compliant_cover(dest, size):
                continue
            if not dry_run:
                _save_baseline_square_jpeg(existing, dest, size=size)
            extracted.append(str(dest.relative_to(source_dir)))
            continue

        tracks = [p for p in find_audio_files(album_dir) if p.parent == album_dir]
        if not tracks:
            continue
        first = tracks[0]
        if dry_run:
            extracted.append(str(dest.relative_to(source_dir)))
            continue

        with tempfile.TemporaryDirectory() as td:
            tmp_art = Path(td) / "embedded"
            got = False
            if first.suffix.lower() == ".flac" and metaflac_exe:
                proc = runner(
                    [metaflac_exe, f"--export-picture-to={tmp_art}", str(first)],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                got = proc.returncode == 0 and tmp_art.is_file() and tmp_art.stat().st_size > 0
            if not got and ffmpeg_exe:
                tmp_jpg = Path(td) / "embedded.jpg"
                proc = runner(
                    [ffmpeg_exe, "-y", "-i", str(first), "-an", "-vcodec", "mjpeg", "-frames:v", "1", str(tmp_jpg)],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if proc.returncode == 0 and tmp_jpg.is_file() and tmp_jpg.stat().st_size > 0:
                    tmp_art = tmp_jpg
                    got = True
            if got:
                _save_baseline_square_jpeg(tmp_art, dest, size=size)
                extracted.append(str(dest.relative_to(source_dir)))
    return extracted


RSGAIN_MPD_PRESET = """\
[Global]
TagMode=i
Album=true
TargetLoudness=-18
ClipMode=p
MaxPeakLevel=0.0
TruePeak=false
Lowercase=false
ID3v2Version=keep
OpusMode=s
PreserveMtimes=false
DualMono=false

[Opus]
OpusMode=s
"""


def check_rsgain() -> str | None:
    return shutil.which("rsgain")


def run_replaygain(
    source_dir: Path,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> tuple[bool, str | None]:
    """Tag audio files with ReplayGain 2.0 via `rsgain easy -p <preset> <dir>` (never alters audio samples).

    Uses ``OpusMode=s`` so Opus files get RFC 7845 ``R128_*_GAIN`` tags referenced to -23 LUFS
    (with ``OpusHead`` ``output_gain=0``), which MPD's Opus decoder shifts by +5 dB to match -18 LUFS
    across FLAC/MP3 tracks.
    """
    exe = which_fn("rsgain")
    if not exe:
        return False, "rsgain not found in PATH; install with: paru -S rsgain"
    if dry_run:
        return False, "dry-run"
    with tempfile.TemporaryDirectory() as td:
        preset_path = Path(td) / "mpd_opus_r128.ini"
        preset_path.write_text(RSGAIN_MPD_PRESET, encoding="utf-8")
        proc = runner([exe, "easy", "-p", str(preset_path), str(source_dir)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"rsgain easy failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")
    return True, None


def _center_square(img: Image.Image) -> Image.Image:
    w, h = img.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    return img.crop((left, top, left + side, top + side))


def make_square_cover(src: Path, dest: Path, size: int = 360) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    with Image.open(src) as img:
        sq = _center_square(img.convert("RGB")).resize((size, size), Image.Resampling.LANCZOS)
        sq.save(dest, format="JPEG", quality=90)
    return dest


def make_circular_cover(src: Path, dest: Path, size: int = 172) -> Path:
    """Create an anti-aliased circular-masked RGBA PNG matching DISC's 172x172 cover cache."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    with Image.open(src) as img:
        sq = _center_square(img.convert("RGBA")).resize((size, size), Image.Resampling.LANCZOS)
        # 2x supersampled circular mask for crisp anti-aliased edge
        hi = size * 2
        mask_hi = Image.new("L", (hi, hi), 0)
        draw = ImageDraw.Draw(mask_hi)
        draw.ellipse((0, 0, hi - 1, hi - 1), fill=255)
        mask = mask_hi.resize((size, size), Image.Resampling.LANCZOS)
        sq.putalpha(mask)
        sq.save(dest, format="PNG")
    return dest


def prepare_covers(source_dir: Path, out_dir: Path | None = None) -> list[Path]:
    """Generate 360x360 square and 172x172 circular covers for every album cover under source_dir."""
    prepared: list[Path] = []
    for src in find_cover_images(source_dir):
        rel = src.parent.relative_to(source_dir)
        target_dir = (out_dir / rel) if out_dir is not None else (src.parent / ".disc_thumbs")
        prepared.append(make_square_cover(src, target_dir / "cover_360.jpg", size=360))
        prepared.append(make_circular_cover(src, target_dir / "cover_172_circle.png", size=172))
    return prepared


def upload_sftp(
    source_dir: Path,
    target: DeviceTarget,
    remote_subdir: str = "",
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[str]:
    """Upload a music directory over SSH (rsync preferred, scp fallback) to /media/sd."""
    audio = find_audio_files(source_dir)
    lrcs = [p for p in sorted(source_dir.rglob("*.lrc")) if p.is_file()]
    files = sorted({*audio, *lrcs})
    rel_files = [str(p.relative_to(source_dir)) for p in files]
    if dry_run or not audio:
        return rel_files

    remote_base = target.remote_music_dir.rstrip("/")
    if remote_subdir:
        remote_base = f"{remote_base}/{remote_subdir.strip('/')}"
    dest = f"{target.ssh_user}@{target.host}:{remote_base}/{source_dir.name}"

    rsync_exe = which_fn("rsync")
    if rsync_exe:
        cmd = [rsync_exe, "-avz", "--mkpath", f"{source_dir}/", f"{dest}/"]
    else:
        cmd = ["scp", "-r", str(source_dir), dest]

    proc = runner(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"Upload failed ({proc.returncode}): {proc.stderr.strip()}")
    return rel_files


def upload_usb(
    source_dir: Path,
    target: DeviceTarget,
    disc_sh_path: Path,
    remote_subdir: str = "",
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[str]:
    """Push audio files, cover.jpg, and .lrc sidecars over USB serial console using scripts/disc-sh --push."""
    audio = find_audio_files(source_dir)
    covers = [p for p in sorted(source_dir.rglob("cover.jpg")) if p.is_file()]
    lrcs = [p for p in sorted(source_dir.rglob("*.lrc")) if p.is_file()]
    files = sorted({*audio, *covers, *lrcs})
    rel_files = [str(p.relative_to(source_dir)) for p in files]
    if dry_run or not files:
        return rel_files
    if not disc_sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {disc_sh_path}")

    remote_base = target.remote_music_dir.rstrip("/")
    if remote_subdir:
        remote_base = f"{remote_base}/{remote_subdir.strip('/')}"
    remote_root = f"{remote_base}/{source_dir.name}"

    dirs = sorted({str((Path(remote_root) / p.relative_to(source_dir)).parent) for p in files})
    mkdir_cmd = " && ".join(f"mkdir -p {shlex.quote(d)}" for d in dirs)
    proc = runner([str(disc_sh_path), mkdir_cmd], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"disc-sh mkdir failed ({proc.returncode}): {proc.stderr.strip()}")

    for p in files:
        rel = p.relative_to(source_dir)
        remote_path = f"{remote_root}/{rel.as_posix()}"
        proc = runner([str(disc_sh_path), "--push", str(p), remote_path], capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"disc-sh --push failed for {rel}: {proc.stderr.strip()}")
    return rel_files


def default_disc_sh_path() -> Path:
    return Path(__file__).resolve().parents[3] / "scripts" / "disc-sh"


def ingest_directory(
    source_dir: Path,
    target: DeviceTarget | None = None,
    transport: Literal["sftp", "usb", "dry-run"] = "dry-run",
    skip_replaygain: bool = False,
    skip_exfat_sanitize: bool = False,
    skip_albumartist: bool = False,
    skip_cover_extract: bool = False,
    cover_size: int = 500,
    do_prepare_covers: bool = False,
    cover_out_dir: Path | None = None,
    organize_to: Path | None = None,
    fetch_lyrics: bool = False,
    remote_subdir: str = "",
    trigger_mpd_update: bool = True,
    disc_sh_path: Path | None = None,
    watchlist_source: str | Path | None = None,
    playlist_out_dir: Path | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
    mpd_factory: Callable[[DeviceTarget], DiscMpdClient] = DiscMpdClient,
) -> IngestResult:
    """Run the full ingest pipeline: organize -> exFAT sanitize -> metadata -> cover.jpg -> lyrics -> ReplayGain -> upload -> MPD update -> watchlist playlists."""
    source_dir = Path(source_dir)
    if not source_dir.is_dir():
        raise FileNotFoundError(f"Source directory not found: {source_dir}")
    tgt = target or DeviceTarget()
    dry_run = transport == "dry-run"

    work_dir = source_dir
    organized: list[str] = []
    if organize_to is not None:
        organized = organize_canonical_tree(source_dir, organize_to, dry_run=dry_run, runner=runner, which_fn=which_fn)
        if not dry_run:
            work_dir = Path(organize_to)

    sanitized: list[str] = []
    if not skip_exfat_sanitize:
        sanitized = sanitize_exfat_tree(work_dir, dry_run=dry_run)

    aa_fixed: list[str] = []
    meta_norm: list[str] = []
    if not skip_albumartist:
        aa_fixed = normalize_albumartist(work_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)
        meta_norm = normalize_metadata(work_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)

    extracted: list[str] = []
    if not skip_cover_extract:
        extracted = extract_album_covers(work_dir, size=cover_size, dry_run=dry_run, runner=runner, which_fn=which_fn)

    lyrics_fetched: list[str] = []
    if fetch_lyrics:
        from .lyrics import fetch_lyrics_for_directory

        lyr_res = fetch_lyrics_for_directory(work_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)
        lyrics_fetched = lyr_res.fetched

    audio_files = [str(p.relative_to(work_dir)) for p in find_audio_files(work_dir)]

    rg_applied = False
    rg_reason: str | None = None
    if skip_replaygain:
        rg_reason = "skipped by user"
    else:
        rg_applied, rg_reason = run_replaygain(work_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)

    covers: list[str] = []
    if do_prepare_covers:
        covers = [str(p) for p in prepare_covers(work_dir, out_dir=cover_out_dir)]

    if transport == "sftp":
        uploaded = upload_sftp(work_dir, tgt, remote_subdir=remote_subdir, dry_run=False, runner=runner, which_fn=which_fn)
    elif transport == "usb":
        sh_path = disc_sh_path or default_disc_sh_path()
        uploaded = upload_usb(work_dir, tgt, disc_sh_path=sh_path, remote_subdir=remote_subdir, dry_run=False, runner=runner)
    else:
        uploaded = []

    update_job: str | None = None
    if trigger_mpd_update and not dry_run:
        sub = f"{remote_subdir.strip('/')}/{work_dir.name}".strip("/")
        with mpd_factory(tgt) as mpd:
            update_job = mpd.trigger_update(sub)

    playlists_generated: list[str] = []
    playlists_pushed: list[str] = []
    if watchlist_source is not None:
        from .watchlist_playlists import (
            list_echo_catalog_usb,
            merge_catalogs,
            scan_local_catalog,
            sync_watchlist_playlists,
        )

        ingested_uri_prefix = f"{remote_subdir.strip('/')}/{work_dir.name}".strip("/")
        local_tracks = scan_local_catalog(
            work_dir,
            uri_prefix=ingested_uri_prefix,
            runner=runner,
            which_fn=which_fn,
        )
        existing_catalog = []
        sh_for_pl = disc_sh_path or default_disc_sh_path()
        if transport == "usb" and sh_for_pl.exists():
            try:
                existing_catalog = list_echo_catalog_usb(sh_for_pl, runner=runner)
            except Exception:
                existing_catalog = []
        elif transport == "sftp":
            try:
                with mpd_factory(tgt) as mpd:
                    existing_catalog = mpd.list_catalog()
            except Exception:
                existing_catalog = []

        merged_catalog = merge_catalogs(existing_catalog, local_tracks)
        pl_res = sync_watchlist_playlists(
            watchlist_source=watchlist_source,
            target=tgt,
            transport=transport,
            catalog=merged_catalog,
            out_dir=playlist_out_dir,
            disc_sh_path=sh_for_pl,
            runner=runner,
            which_fn=which_fn,
            mpd_factory=mpd_factory,
        )
        playlists_generated = [f"{name}.m3u" for name, uris in pl_res.playlists_generated.items() if uris]
        playlists_pushed = list(pl_res.pushed_files)

    return IngestResult(
        source_dir=str(work_dir),
        audio_files=audio_files,
        sanitized_paths=sanitized,
        albumartist_fixed=aa_fixed,
        metadata_normalized=meta_norm,
        organized_paths=organized,
        covers_extracted=extracted,
        lyrics_fetched=lyrics_fetched,
        replaygain_applied=rg_applied,
        replaygain_skipped_reason=rg_reason,
        covers_prepared=covers,
        uploaded_files=uploaded,
        playlists_generated=playlists_generated,
        playlists_pushed=playlists_pushed,
        transport=transport,
        mpd_update_job=update_job,
    )
