"""Command-line interface for diskOS-turbo PC Companion."""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
from collections.abc import Sequence
from pathlib import Path

from .audio_features import FeatureStore
from .autoeq import deploy_autoeq
from .ingest import ingest_directory
from .lyrics import fetch_lyrics_for_directory
from .mixes import (
    generate_mixes,
    load_favorites_txt,
    load_history_tsv,
    pull_catalog_usb,
    pull_device_data,
    pull_device_data_usb,
    push_playlists,
    push_playlists_usb,
    resolve_seed,
    write_playlists,
)
from .models import AffinityWeights, DeviceTarget, MixConfig
from .mpd_client import DiscMpdClient
from .takeout import compute_affinity, iter_takeout_plays, match_catalog_affinity
from .watchlist_playlists import sync_watchlist_playlists
from .web import create_server


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="disc-companion", description="diskOS-turbo PC Companion CLI")
    p.add_argument("--host", default="snowsky-disk-fa08.local", help="DISC hostname or IP")
    p.add_argument("--port", type=int, default=6600, help="MPD port (default 6600)")
    p.add_argument("--password", default=None, help="Optional MPD password")
    p.add_argument("--ssh-user", default="root", help="SSH user (default root)")

    sub = p.add_subparsers(dest="command", required=True)

    sp_status = sub.add_parser("status", help="Show live MPD playback status")
    sp_status.add_argument("--json", action="store_true", dest="as_json", help="Emit JSON output")

    sp_ctrl = sub.add_parser("control", help="Control MPD playback/queue")
    sp_ctrl.add_argument(
        "action",
        choices=["play", "pause", "toggle", "stop", "next", "prev", "volume", "seek", "repeat", "random", "single", "crossfade", "clear", "update"],
    )
    sp_ctrl.add_argument("value", nargs="?", default=None, help="Optional value for action")
    sp_ctrl.add_argument("--json", action="store_true", dest="as_json", help="Emit JSON output")

    sp_ing = sub.add_parser("ingest", help="Normalize tags, extract cover.jpg, ReplayGain 2.0, upload, and update MPD")
    sp_ing.add_argument("source_dir", type=Path, help="Local directory of audio files")
    sp_ing.add_argument("--transport", choices=["sftp", "usb", "dry-run"], default="dry-run")
    sp_ing.add_argument("--skip-replaygain", action="store_true", help="Skip rsgain tagging")
    sp_ing.add_argument("--skip-exfat-sanitize", action="store_true", help="Skip exFAT filename sanitization")
    sp_ing.add_argument("--skip-albumartist", action="store_true", help="Skip ALBUMARTIST normalization")
    sp_ing.add_argument("--skip-cover-extract", action="store_true", help="Skip 500x500 baseline cover.jpg extraction")
    sp_ing.add_argument("--cover-size", type=int, default=500, help="Target cover.jpg square size (default 500)")
    sp_ing.add_argument("--prepare-covers", action="store_true", help="Generate 360x360 and 172x172 circular covers")
    sp_ing.add_argument("--cover-out-dir", type=Path, default=None, help="Output directory for prepared covers")
    sp_ing.add_argument("--organize-to", type=Path, default=None, help="Copy into canonical <AlbumArtist>/<Year> - <Album>/ dir")
    sp_ing.add_argument("--fetch-lyrics", action="store_true", help="Fetch UTF-8 .lrc sidecars from LRCLIB")
    sp_ing.add_argument("--remote-subdir", default="", help="Optional subdirectory under /media/sd")
    sp_ing.add_argument("--no-update", action="store_true", help="Skip triggering MPD database update")
    sp_ing.add_argument(
        "--watchlist",
        default=None,
        help="AEGIS watchlist source ('bastion', 'host:/path', or local YAML/CSV) to auto-create/push .m3u playlists on ingest",
    )
    sp_ing.add_argument(
        "--playlist-out-dir",
        type=Path,
        default=None,
        help="Optional local directory to also write generated watchlist .m3u playlists",
    )

    sp_pl = sub.add_parser("sync-playlists", help="Create and push MPD .m3u playlists from AEGIS watchlist playlist tags")
    sp_pl.add_argument("--watchlist", default="bastion", help="Watchlist source ('bastion', 'host:/path', or local YAML/CSV)")
    sp_pl.add_argument("--transport", choices=["usb", "sftp", "dry-run"], default="dry-run")
    sp_pl.add_argument("--out-dir", type=Path, default=None, help="Local directory to write .m3u playlists")
    sp_pl.add_argument("--local-dir", type=Path, default=None, help="Optional local music root to scan in addition to Echo catalog")
    sp_pl.add_argument("--uri-prefix", default="Music", help="MPD URI prefix for --local-dir (default Music)")
    sp_pl.add_argument("--push-empty", action="store_true", help="Also emit/push playlists with 0 matched tracks")

    sp_mix = sub.add_parser("mixes", help="Synthesize deterministic .m3u mixes from DISC history & favorites")
    sp_mix.add_argument("--transport", choices=["ssh", "usb"], default="ssh", help="Device transport for pull/push/catalog (default ssh)")
    sp_mix.add_argument("--disc-sh", type=Path, default=None, help="Optional path to scripts/disc-sh for --transport usb")
    sp_mix.add_argument("--history", type=Path, default=None, help="Local path to history.tsv")
    sp_mix.add_argument("--favorites", type=Path, default=None, help="Local path to favorites.txt")
    sp_mix.add_argument("--pull", action="store_true", help="Pull history.tsv & favorites.txt from DISC via SSH or USB")
    sp_mix.add_argument("--push", action="store_true", help="Push generated .m3u playlists to DISC via SSH or USB")
    sp_mix.add_argument("--out-dir", type=Path, default=None, help="Write .m3u files to this local directory")
    sp_mix.add_argument("--takeout", type=Path, default=None, help="Optional Takeout zip/html/json for cold-start affinity")
    sp_mix.add_argument("--no-mpd", action="store_true", help="Skip fetching live MPD catalog")
    sp_mix.add_argument("--features-db", type=Path, default=None, help="Optional SQLite BPM/energy DB for smooth ordering and mood mixes")
    sp_mix.add_argument("--seed", default="42", help="Deterministic RNG seed (integer or 'daily' for local YYYYMMDD)")
    sp_mix.add_argument("--salt", type=int, default=0, help="Remix salt mixed into RNG seed (default 0)")
    sp_mix.add_argument("--discovery-ratio", type=float, default=0.30, help="Unplayed discovery ratio in Daily Mix (default 0.30)")
    sp_mix.add_argument("--adaptive-forgotten", action="store_true", help="Fall back to older played tracks in Forgotten Gems when none exceed min age")
    sp_mix.add_argument("--dry-run", action="store_true", help="Print mix summary without writing/pushing")

    sp_to = sub.add_parser("seed-takeout", help="Parse Google Takeout YouTube Music history for cold-start affinity")
    sp_to.add_argument("takeout_path", type=Path, help="Path to Takeout .zip, watch-history.html, or .json")
    sp_to.add_argument("--top", type=int, default=15, help="Show top N artists (default 15)")
    sp_to.add_argument("--out-json", type=Path, default=None, help="Write AffinityWeights JSON to file")
    sp_to.add_argument("--mpd-catalog", action="store_true", help="Also match affinity against live DISC MPD catalog")
    sp_to.add_argument("--out-dir", type=Path, default=None, help="Write cold-start .m3u mixes when --mpd-catalog is set")
    sp_to.add_argument("--dry-run", action="store_true", help="Preview summary without writing files")

    sp_srv = sub.add_parser("serve", help="Run lightweight local web dashboard")
    sp_srv.add_argument("--bind", default="127.0.0.1", help="Bind address (default 127.0.0.1)")
    sp_srv.add_argument("--http-port", type=int, default=8765, help="HTTP port (default 8765)")

    sp_eq = sub.add_parser("autoeq", help="Deploy Kefine Klean SV 4.4mm AutoEQ presets & audio baseline")
    sp_eq.add_argument("--transport", choices=["usb", "sftp", "dry-run"], default="dry-run")
    sp_eq.add_argument("--output", choices=["jack44", "jack35", "bt", "usb"], default="jack44")
    sp_eq.add_argument("--activate", default=None, help="Preset name to activate for --output")
    sp_eq.add_argument("--custom", type=Path, default=None, help="Optional custom EqualizerAPO .txt preset file")
    sp_eq.add_argument("--apply-baseline", action="store_true", help="Set audio.dre=0 and play.replaygain=auto")
    sp_eq.add_argument("--gain", choices=["iem", "low", "high"], default=None, help="Set audio.gain on DISC")

    sp_lyr = sub.add_parser("lyrics", help="Fetch synced/plain .lrc lyrics sidecars from LRCLIB")
    sp_lyr.add_argument("source_dir", type=Path, help="Local directory of audio files")
    sp_lyr.add_argument("--dry-run", action="store_true", help="Preview matches without writing .lrc files")
    sp_lyr.add_argument("--overwrite", action="store_true", help="Overwrite existing .lrc files")
    sp_lyr.add_argument("--synced-only", action="store_true", help="Skip plainLyrics-only results")
    sp_lyr.add_argument("--delay", type=float, default=0.35, help="Sequential request throttle in seconds (default 0.35)")

    sp_feat = sub.add_parser("analyze-features", help="Compute BPM and energy into SQLite and optionally export features.tsv")
    sp_feat.add_argument("music_dir", type=Path, help="Local directory of music files")
    sp_feat.add_argument("--db", type=Path, required=True, help="SQLite database path")
    sp_feat.add_argument("--prefix", default="Music", help="MPD URI prefix (default Music)")
    sp_feat.add_argument("--export-tsv", type=Path, default=None, help="Optional destination path for features.tsv")
    sp_feat.add_argument("--workers", type=int, default=4, help="Parallel ffmpeg workers (default 4)")

    return p


def _target_from_args(args: argparse.Namespace) -> DeviceTarget:
    return DeviceTarget(
        host=args.host,
        mpd_port=args.port,
        mpd_password=args.password,
        ssh_user=args.ssh_user,
    )


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    target = _target_from_args(args)

    if args.command == "status":
        with DiscMpdClient(target) as mpd:
            st = mpd.get_status()
        if args.as_json:
            print(st.model_dump_json(indent=2))
        else:
            track = f"{st.song_artist} — {st.song_title}".strip(" —") or st.song_uri or "(none)"
            print(f"Host:   {target.host}:{target.mpd_port}")
            print(f"State:  {st.state} | Volume: {st.volume}% | Crossfade: {st.crossfade}s | Queue: {st.queue_length}")
            print(f"Track:  {track}")
        return 0

    if args.command == "control":
        with DiscMpdClient(target) as mpd:
            st = mpd.control(args.action, args.value)
        if args.as_json:
            print(st.model_dump_json(indent=2))
        else:
            print(f"OK: state={st.state} volume={st.volume}% crossfade={st.crossfade}s")
        return 0

    if args.command == "ingest":
        res = ingest_directory(
            args.source_dir,
            target=target,
            transport=args.transport,
            skip_replaygain=args.skip_replaygain,
            skip_exfat_sanitize=args.skip_exfat_sanitize,
            skip_albumartist=args.skip_albumartist,
            skip_cover_extract=args.skip_cover_extract,
            cover_size=args.cover_size,
            do_prepare_covers=args.prepare_covers,
            cover_out_dir=args.cover_out_dir,
            organize_to=args.organize_to,
            fetch_lyrics=args.fetch_lyrics,
            remote_subdir=args.remote_subdir,
            trigger_mpd_update=not args.no_update,
            watchlist_source=args.watchlist,
            playlist_out_dir=args.playlist_out_dir,
        )
        print(res.model_dump_json(indent=2))
        return 0

    if args.command == "sync-playlists":
        res = sync_watchlist_playlists(
            watchlist_source=args.watchlist,
            target=target,
            transport=args.transport,
            local_dir=args.local_dir,
            uri_prefix=args.uri_prefix,
            out_dir=args.out_dir,
            push_empty=args.push_empty,
        )
        print(res.model_dump_json(indent=2))
        return 0

    if args.command == "mixes":
        hist_path: Path | None = args.history
        fav_path: Path | None = args.favorites
        tmp_dir_ctx = tempfile.TemporaryDirectory() if args.pull or (args.push and args.out_dir is None) else None
        try:
            tmp_path = Path(tmp_dir_ctx.name) if tmp_dir_ctx else None
            if args.pull and tmp_path is not None:
                if args.transport == "usb":
                    pulled_h, pulled_f = pull_device_data_usb(target, tmp_path / "pulled", disc_sh_path=args.disc_sh)
                else:
                    pulled_h, pulled_f = pull_device_data(target, tmp_path / "pulled")
                hist_path = hist_path or pulled_h
                fav_path = fav_path or pulled_f

            history = load_history_tsv(hist_path) if hist_path else []
            favorites = load_favorites_txt(fav_path) if fav_path else []
            catalog = []
            if not args.no_mpd:
                if args.transport == "usb":
                    catalog = pull_catalog_usb(disc_sh_path=args.disc_sh)
                else:
                    with DiscMpdClient(target) as mpd:
                        catalog = mpd.list_catalog()
            affinity: AffinityWeights | None = None
            if args.takeout:
                affinity = compute_affinity(iter_takeout_plays(args.takeout))
            features = FeatureStore(args.features_db).load_all() if args.features_db else None

            resolved_seed = resolve_seed(args.seed)
            playlists = generate_mixes(
                catalog=catalog,
                history=history,
                favorites=favorites,
                config=MixConfig(
                    seed=resolved_seed,
                    salt=args.salt,
                    discovery_ratio=args.discovery_ratio,
                    adaptive_forgotten=args.adaptive_forgotten,
                ),
                affinity=affinity,
                features=features,
            )
            summary = {pl.name: {"filename": pl.filename, "tracks": len(pl.uris)} for pl in playlists}
            if not args.dry_run:
                if args.out_dir is not None:
                    write_playlists(playlists, args.out_dir)
                if args.push:
                    push_dir = args.out_dir or (tmp_path / "out" if tmp_path else Path.cwd())
                    if args.transport == "usb":
                        push_playlists_usb(playlists, target, push_dir, disc_sh_path=args.disc_sh)
                    else:
                        push_playlists(playlists, target, push_dir)
            print(
                json.dumps(
                    {
                        "dry_run": args.dry_run,
                        "transport": args.transport,
                        "seed": resolved_seed,
                        "salt": args.salt,
                        "playlists": summary,
                    },
                    indent=2,
                )
            )
        finally:
            if tmp_dir_ctx is not None:
                tmp_dir_ctx.cleanup()
        return 0

    if args.command == "seed-takeout":
        affinity = compute_affinity(iter_takeout_plays(args.takeout_path))
        top_artists = list(affinity.artist_weights.items())[: args.top]
        payload: dict[str, object] = {
            "total_plays": affinity.total_plays,
            "unique_artists": affinity.unique_artists,
            "unique_tracks": affinity.unique_tracks,
            "top_artists": [{"artist": a, "weight": w} for a, w in top_artists],
        }
        if args.mpd_catalog:
            with DiscMpdClient(target) as mpd:
                catalog = mpd.list_catalog()
            matches = match_catalog_affinity(catalog, affinity)
            payload["catalog_matches"] = len(matches)
            payload["top_matches"] = [{"uri": t.uri, "score": s} for t, s in matches[: args.top]]
            if args.out_dir and not args.dry_run:
                pls = generate_mixes(catalog=catalog, history=[], favorites=[], affinity=affinity)
                write_playlists(pls, args.out_dir)
        if args.out_json and not args.dry_run:
            args.out_json.parent.mkdir(parents=True, exist_ok=True)
            args.out_json.write_text(affinity.model_dump_json(indent=2), encoding="utf-8")
        print(json.dumps(payload, indent=2))
        return 0

    if args.command == "serve":
        srv = create_server(target, bind=args.bind, port=args.http_port)
        print(f"Serving diskOS-turbo companion at http://{args.bind}:{args.http_port} (target {target.host}:{target.mpd_port})")
        try:
            srv.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            srv.server_close()
        return 0

    if args.command == "autoeq":
        res = deploy_autoeq(
            target=target,
            transport=args.transport,
            output=args.output,
            activate=args.activate,
            custom_file=args.custom,
            apply_baseline=args.apply_baseline,
            gain=args.gain,
        )
        print(res.model_dump_json(indent=2))
        return 0

    if args.command == "lyrics":
        res = fetch_lyrics_for_directory(
            args.source_dir,
            dry_run=args.dry_run,
            overwrite=args.overwrite,
            synced_only=args.synced_only,
            delay_s=args.delay,
        )
        print(res.model_dump_json(indent=2))
        return 0

    if args.command == "analyze-features":
        store = FeatureStore(args.db)
        res = store.sync_library(args.music_dir, uri_prefix=args.prefix, workers=args.workers)
        exported = store.export_tsv(args.export_tsv) if args.export_tsv else 0
        print(
            json.dumps(
                {
                    "total_files": res.total_files,
                    "analyzed": res.analyzed,
                    "skipped_cached": res.skipped_cached,
                    "errors": res.errors,
                    "exported_tsv": exported,
                },
                indent=2,
            )
        )
        return 0

    return 2


if __name__ == "__main__":
    sys.exit(main())
