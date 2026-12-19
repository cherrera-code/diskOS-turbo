"""Deterministic Pydantic v2 domain models for diskOS-turbo PC Companion."""

from __future__ import annotations

from datetime import datetime
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field


class DeviceTarget(BaseModel):
    model_config = ConfigDict(frozen=True)

    host: str = "snowsky-disk-fa08.local"
    mpd_port: int = Field(default=6600, ge=1, le=65535)
    mpd_password: str | None = None
    ssh_user: str = "root"
    remote_data_dir: str = "/usr/data/discfw"
    remote_music_dir: str = "/media/sd"
    remote_playlist_dir: str = "/usr/data/discfw/mpd/playlists"
    usb_serial_port: str = "/dev/serial/by-id/usb-discfw_discfw_Serial_discfw-if00"


class HistoryEntry(BaseModel):
    model_config = ConfigDict(frozen=True)

    ts: int = Field(ge=0)
    uri: str = Field(min_length=1)
    artist: str = ""
    album: str = ""
    title: str = ""
    genre: str = ""
    date: str = ""
    ms_played: int = Field(default=0, ge=0)


class TrackInfo(BaseModel):
    model_config = ConfigDict(frozen=True)

    uri: str = Field(min_length=1)
    title: str = ""
    artist: str = ""
    album_artist: str = ""
    album: str = ""
    genre: str = ""
    date: str = ""
    duration_s: float = Field(default=0.0, ge=0.0)
    last_modified: str = ""

    @property
    def effective_artist(self) -> str:
        return self.artist or self.album_artist


class TrackFeatures(BaseModel):
    model_config = ConfigDict(frozen=True)

    uri: str = Field(min_length=1)
    bpm: float = Field(ge=20.0, le=300.0)
    energy: float = Field(ge=0.0, le=1.0)
    mtime: float = Field(default=0.0, ge=0.0)
    size: int = Field(default=0, ge=0)


class PlayerStatus(BaseModel):
    model_config = ConfigDict(frozen=True)

    state: Literal["play", "pause", "stop", "unknown"] = "unknown"
    volume: int = Field(default=-1, ge=-1, le=100)
    repeat: bool = False
    random: bool = False
    single: bool = False
    crossfade: int = Field(default=0, ge=0)
    elapsed_s: float = Field(default=0.0, ge=0.0)
    duration_s: float = Field(default=0.0, ge=0.0)
    queue_length: int = Field(default=0, ge=0)
    song_uri: str = ""
    song_title: str = ""
    song_artist: str = ""
    song_album: str = ""
    updating_db: bool = False


class TakeoutPlay(BaseModel):
    model_config = ConfigDict(frozen=True)

    title: str = Field(min_length=1)
    artist: str = ""
    video_id: str = ""
    watched_at: datetime | None = None
    source: Literal["youtube_music", "youtube"] = "youtube_music"


class AffinityWeights(BaseModel):
    model_config = ConfigDict(frozen=True)

    artist_weights: dict[str, float] = Field(default_factory=dict)
    track_weights: dict[str, float] = Field(default_factory=dict)
    title_weights: dict[str, float] = Field(default_factory=dict)
    total_plays: int = Field(default=0, ge=0)
    unique_artists: int = Field(default=0, ge=0)
    unique_tracks: int = Field(default=0, ge=0)


class MixConfig(BaseModel):
    model_config = ConfigDict(frozen=True)

    daily_mix_size: int = Field(default=30, ge=1, le=500)
    discovery_mix_size: int = Field(default=30, ge=1, le=500)
    mood_mix_size: int = Field(default=30, ge=1, le=500)
    heavy_rotation_size: int = Field(default=25, ge=1, le=500)
    forgotten_gems_size: int = Field(default=25, ge=1, le=500)
    forgotten_min_age_days: int = Field(default=30, ge=1)
    recent_exclude_count: int = Field(default=15, ge=0)
    discovery_ratio: float = Field(default=0.30, ge=0.0, le=1.0)
    adaptive_forgotten: bool = False
    seed: int | Literal["daily"] = 42
    salt: int = Field(default=0, ge=0)
    now_ts: int | None = None


class MixPlaylist(BaseModel):
    model_config = ConfigDict(frozen=True)

    name: str = Field(min_length=1)
    filename: str = Field(min_length=1)
    uris: list[str] = Field(default_factory=list)

    def to_m3u(self) -> str:
        lines = ["#EXTM3U", *self.uris]
        return "\n".join(lines) + "\n"


class IngestResult(BaseModel):
    model_config = ConfigDict(frozen=True)

    source_dir: str
    audio_files: list[str] = Field(default_factory=list)
    sanitized_paths: list[str] = Field(default_factory=list)
    albumartist_fixed: list[str] = Field(default_factory=list)
    metadata_normalized: list[str] = Field(default_factory=list)
    organized_paths: list[str] = Field(default_factory=list)
    covers_extracted: list[str] = Field(default_factory=list)
    lyrics_fetched: list[str] = Field(default_factory=list)
    replaygain_applied: bool = False
    replaygain_skipped_reason: str | None = None
    covers_prepared: list[str] = Field(default_factory=list)
    uploaded_files: list[str] = Field(default_factory=list)
    playlists_generated: list[str] = Field(default_factory=list)
    playlists_pushed: list[str] = Field(default_factory=list)
    transport: Literal["sftp", "usb", "dry-run"] = "dry-run"
    mpd_update_job: str | None = None


class WatchlistMusicItem(BaseModel):
    model_config = ConfigDict(frozen=True)

    title: str = Field(min_length=1)
    artist: str = ""
    item_type: str = ""
    playlist: str = ""


class WatchlistPlaylistResult(BaseModel):
    model_config = ConfigDict(frozen=True)

    playlists_generated: dict[str, list[str]] = Field(default_factory=dict)
    unmatched_items: dict[str, list[str]] = Field(default_factory=dict)
    pushed_files: list[str] = Field(default_factory=list)
    transport: Literal["sftp", "usb", "dry-run"] = "dry-run"


class LyricsResult(BaseModel):
    model_config = ConfigDict(frozen=True)

    source_dir: str
    fetched: list[str] = Field(default_factory=list)
    skipped_existing: list[str] = Field(default_factory=list)
    skipped_instrumental: list[str] = Field(default_factory=list)
    not_found: list[str] = Field(default_factory=list)
    errors: list[str] = Field(default_factory=list)
    dry_run: bool = False


class AutoEqPreset(BaseModel):
    model_config = ConfigDict(frozen=True)

    name: str = Field(min_length=1)
    description: str = ""
    preamp_db: float = 0.0
    filters: tuple[str, ...] = ()


class AutoEqResult(BaseModel):
    model_config = ConfigDict(frozen=True)

    presets_pushed: list[str] = Field(default_factory=list)
    output: Literal["jack44", "jack35", "bt", "usb"] = "jack44"
    activated_preset: str | None = None
    baseline_commands: list[str] = Field(default_factory=list)
    transport: Literal["sftp", "usb", "dry-run"] = "dry-run"
