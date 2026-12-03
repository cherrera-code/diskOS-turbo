import fcntl
import hashlib
import os
import shutil
import subprocess

GENERATOR_VERSION = 1

ALBUMS = [
    ("Alpha Band", "Alpha Band", "First Light", "2001", "Rock", "J. Alpha", "flac", 44100,
     ["Dawn", "Morning Road", "High Noon", "Dusk"]),
    ("Alpha Band", "Alpha Band", "Second Wind", "2005", "Rock", "", "mp3", 44100,
     ["Gust", "Breeze", "Gale"]),
    ("Beta Duo", "Beta Duo", "Twin Peaks", "2010", "Jazz", "B. Duo", "ogg", 48000,
     ["Left", "Right", "Center"]),
    ("Gamma Solo", "Gamma Solo", "Opus Pocus", "2015", "Electronic", "", "opus", 48000,
     ["Spell", "Wand", "Hat"]),
    ("Délta Ünicode", "Délta Ünicode", "Ёлка", "1999", "Folk", "", "m4a", 44100,
     ["Снег", "Мороз"]),
    ("Various Artists", None, "Mixed Bag", "2020", "Pop", "", "flac", 44100,
     [("Alpha Band", "Mix One"), ("Beta Duo", "Mix Two"), ("Gamma Solo", "Mix Three")]),
    ("Various Artists", "Various Artists", "Guest Spots", "2003", "Pop", "", "flac", 44100,
     [("Zeta Guest", "Cameo"), ("Zeta Guest", "Feature")]),
]

LRC = """[ti:Dawn]
[ar:Alpha Band]
[00:00.00]First light on the hill
[00:01.00]Second line of dawn
[00:02.00]Third line, the end
"""

CUE = """PERFORMER "Cue Artist"
TITLE "Cue Album"
REM DATE 2012
REM GENRE "Ambient"
FILE "album.wav" WAVE
  TRACK 01 AUDIO
    TITLE "Cue One"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Cue Two"
    INDEX 01 00:03:00
  TRACK 03 AUDIO
    TITLE "Cue Three"
    INDEX 01 00:06:00
"""

AUTOEQ = """Preamp: -6.2 dB
Filter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70
Filter 2: ON PK Fc 2000 Hz Gain -3.1 dB Q 1.40
Filter 3: ON HSC Fc 10000 Hz Gain 2.0 dB Q 0.70
"""

CODECS = {
    "flac": ["-c:a", "flac"],
    "mp3": ["-c:a", "libmp3lame", "-b:a", "128k", "-id3v2_version", "3"],
    "ogg": ["-c:a", "libvorbis", "-q:a", "2"],
    "opus": ["-c:a", "libopus", "-b:a", "64k"],
    "m4a": ["-c:a", "aac", "-b:a", "96k"],
    "wav": ["-c:a", "pcm_s16le"],
}


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", *args], check=True)


def tone(path, seconds=3, freq=440, rate=44100, fmt=None, tags=None, extra=()):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fmt = fmt or os.path.splitext(path)[1][1:]
    meta = []
    for k, v in (tags or {}).items():
        if v:
            meta += ["-metadata", f"{k}={v}"]
    ffmpeg("-f", "lavfi", "-i", f"sine=frequency={freq}:duration={seconds}:sample_rate={rate}",
           *CODECS[fmt], *extra, *meta, path)


def generate(root):
    for n, (folder_artist, albumartist, album, date, genre, composer, fmt, rate, tracks) in enumerate(ALBUMS):
        d = os.path.join(root, folder_artist, album)
        for i, t in enumerate(tracks, 1):
            artist, title = t if isinstance(t, tuple) else (folder_artist, t)
            tags = {"title": title, "artist": artist, "album": album, "album_artist": albumartist, "date": date,
                    "genre": genre, "composer": composer, "track": f"{i}/{len(tracks)}"}
            if album == "Twin Peaks":
                tags["disc"] = "1/2" if i < 3 else "2/2"
            tone(os.path.join(d, f"{i:02d} {title}.{fmt}"), freq=200 + 40 * (n * 5 + i), rate=rate, tags=tags)
    ffmpeg("-f", "lavfi", "-i", "color=c=0x2060a0:s=300x300", "-frames:v", "1",
           os.path.join(root, "Alpha Band", "First Light", "cover.jpg"))
    with open(os.path.join(root, "Alpha Band", "First Light", "01 Dawn.lrc"), "w") as f:
        f.write(LRC)
    tone(os.path.join(root, "Gamma Solo", "Studio Master", "01 Master.flac"), rate=96000,
         extra=["-sample_fmt", "s32"],
         tags={"title": "Master", "artist": "Gamma Solo", "album": "Studio Master", "date": "2021",
               "genre": "Electronic", "track": "1"})
    tone(os.path.join(root, "Long", "Long Song.flac"), seconds=40,
         tags={"title": "Long Song", "artist": "Endless", "album": "Long", "date": "2018", "track": "1"})
    cue_dir = os.path.join(root, "Cue Artist", "Cue Album")
    tone(os.path.join(cue_dir, "album.flac"), seconds=9)
    with open(os.path.join(cue_dir, "album.cue"), "w") as f:
        f.write(CUE)
    for i, name in enumerate(["deep.flac", "deeper.flac"]):
        tone(os.path.join(root, "Folders", "A", "B", "C" if i == 0 else "D", name),
             tags={"title": name[:-5].title(), "artist": "Folder Artist", "album": "Nested"})
    os.makedirs(os.path.join(root, "Folders", "Empty"), exist_ok=True)
    with open(os.path.join(root, "Folders", "notes.txt"), "w") as f:
        f.write("not music\n")
    os.makedirs(os.path.join(root, "EQ"), exist_ok=True)
    with open(os.path.join(root, "EQ", "Fake Phones ParametricEQ.txt"), "w") as f:
        f.write(AUTOEQ)


def media_key():
    h = hashlib.sha256()
    with open(__file__, "rb") as f:
        h.update(f.read())
    h.update(str(GENERATOR_VERSION).encode())
    h.update(subprocess.run(["ffmpeg", "-version"], capture_output=True).stdout.split(b"\n")[0])
    return h.hexdigest()[:16]


def ensure_media(cache_dir):
    os.makedirs(cache_dir, exist_ok=True)
    root = os.path.join(cache_dir, media_key())
    with open(os.path.join(cache_dir, ".lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not os.path.exists(os.path.join(root, ".done")):
            shutil.rmtree(root, ignore_errors=True)
            tmp = root + ".tmp"
            shutil.rmtree(tmp, ignore_errors=True)
            generate(os.path.join(tmp, "music"))
            open(os.path.join(tmp, ".done"), "w").close()
            os.rename(tmp, root)
    return os.path.join(root, "music")
