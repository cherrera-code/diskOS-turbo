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


def check_rsgain() -> str | None:
    return shutil.which("rsgain")


def run_replaygain(
    source_dir: Path,
    dry_run: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> tuple[bool, str | None]:
    """Tag audio files with ReplayGain 2.0 metadata via `rsgain easy <dir>` (never alters audio samples)."""
    exe = which_fn("rsgain")
    if not exe:
        return False, "rsgain not found in PATH; install with: paru -S rsgain"
    if dry_run:
        return False, "dry-run"
    proc = runner([exe, "easy", str(source_dir)], capture_output=True, text=True, check=False)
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
    files = find_audio_files(source_dir)
    rel_files = [str(p.relative_to(source_dir)) for p in files]
    if dry_run or not files:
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
    """Push audio files and cover.jpg over USB serial console using scripts/disc-sh --push."""
    audio = find_audio_files(source_dir)
    covers = [p for p in sorted(source_dir.rglob("cover.jpg")) if p.is_file()]
    files = sorted({*audio, *covers})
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
    remote_subdir: str = "",
    trigger_mpd_update: bool = True,
    disc_sh_path: Path | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
    mpd_factory: Callable[[DeviceTarget], DiscMpdClient] = DiscMpdClient,
) -> IngestResult:
    """Run the full ingest pipeline: exFAT sanitize -> ALBUMARTIST -> cover.jpg -> ReplayGain -> upload -> MPD update."""
    source_dir = Path(source_dir)
    if not source_dir.is_dir():
        raise FileNotFoundError(f"Source directory not found: {source_dir}")
    tgt = target or DeviceTarget()
    dry_run = transport == "dry-run"

    sanitized: list[str] = []
    if not skip_exfat_sanitize:
        sanitized = sanitize_exfat_tree(source_dir, dry_run=dry_run)

    aa_fixed: list[str] = []
    if not skip_albumartist:
        aa_fixed = normalize_albumartist(source_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)

    extracted: list[str] = []
    if not skip_cover_extract:
        extracted = extract_album_covers(source_dir, size=cover_size, dry_run=dry_run, runner=runner, which_fn=which_fn)

    audio_files = [str(p.relative_to(source_dir)) for p in find_audio_files(source_dir)]

    rg_applied = False
    rg_reason: str | None = None
    if skip_replaygain:
        rg_reason = "skipped by user"
    else:
        rg_applied, rg_reason = run_replaygain(source_dir, dry_run=dry_run, runner=runner, which_fn=which_fn)

    covers: list[str] = []
    if do_prepare_covers:
        covers = [str(p) for p in prepare_covers(source_dir, out_dir=cover_out_dir)]

    if transport == "sftp":
        uploaded = upload_sftp(source_dir, tgt, remote_subdir=remote_subdir, dry_run=False, runner=runner, which_fn=which_fn)
    elif transport == "usb":
        sh_path = disc_sh_path or default_disc_sh_path()
        uploaded = upload_usb(source_dir, tgt, disc_sh_path=sh_path, remote_subdir=remote_subdir, dry_run=False, runner=runner)
    else:
        uploaded = []

    update_job: str | None = None
    if trigger_mpd_update and not dry_run:
        sub = f"{remote_subdir.strip('/')}/{source_dir.name}".strip("/")
        with mpd_factory(tgt) as mpd:
            update_job = mpd.trigger_update(sub)

    return IngestResult(
        source_dir=str(source_dir),
        audio_files=audio_files,
        sanitized_paths=sanitized,
        albumartist_fixed=aa_fixed,
        covers_extracted=extracted,
        replaygain_applied=rg_applied,
        replaygain_skipped_reason=rg_reason,
        covers_prepared=covers,
        uploaded_files=uploaded,
        transport=transport,
        mpd_update_job=update_job,
    )
