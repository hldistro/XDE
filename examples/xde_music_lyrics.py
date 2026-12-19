#!/usr/bin/env python3
"""
XDE Music + Synced Lyrics Desktop Widget.

Reads the active MPRIS D-Bus media player, downloads/loads album art, extracts a
harmonized accent palette for the card background, fetches synced LRC lyrics from
LRCLIB (with local .lrc + disk cache), and renders a live lyrics widget via
xde-widgets.sock.
"""

import argparse
import base64
import colorsys
import hashlib
import json
import os
import re
import socket
import sys
import threading
import time
import urllib.parse
import urllib.request
from typing import Dict, List, Optional, Tuple

import dbus
from PIL import Image, ImageDraw

if __package__:
    from .widget_transport import WidgetWriter
else:
    from widget_transport import WidgetWriter

WIDGET_ID = "xde-music-lyrics"
CACHE_DIR = os.path.join(os.path.expanduser("~"), ".cache", "xde")
COVER_DIR = os.path.join(CACHE_DIR, "covers")
LYRICS_DIR = os.path.join(CACHE_DIR, "lyrics")

LRC_TS_RE = re.compile(r"\[(\d+):(\d+(?:\.\d+)?)\]")


def ensure_dirs() -> None:
    os.makedirs(COVER_DIR, exist_ok=True)
    os.makedirs(LYRICS_DIR, exist_ok=True)


def get_widget_socket_path() -> str:
    if os.environ.get("XDE_WIDGETS_SOCKET"):
        return os.environ["XDE_WIDGETS_SOCKET"]
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime:
        return os.path.join(runtime, "xde-widgets.sock")
    return "/tmp/xde-widgets.sock"


def sha1_hex(s: str) -> str:
    return hashlib.sha1(s.encode("utf-8", errors="replace")).hexdigest()[:16]


def fmt_time(sec: float) -> str:
    s = max(0, int(sec))
    return f"{s // 60}:{s % 60:02d}"


def rgb_hex(r: int, g: int, b: int, a: int = 255) -> str:
    r = max(0, min(255, int(r)))
    g = max(0, min(255, int(g)))
    b = max(0, min(255, int(b)))
    a = max(0, min(255, int(a)))
    if a == 255:
        return f"#{r:02x}{g:02x}{b:02x}"
    return f"#{r:02x}{g:02x}{b:02x}{a:02x}"


def extract_palette(img: Image.Image) -> Tuple[str, str, str]:
    """Return (outer_bg, lyrics_bg, border_color) hex strings derived from cover art."""
    small = img.convert("RGB").resize((48, 48), Image.Resampling.BILINEAR)
    pixels = list(small.getdata())

    best_hue = 0.35
    best_sat = 0.0
    weighted_r = 0.0
    weighted_g = 0.0
    weighted_b = 0.0
    total_w = 0.0
    avg_r = 0.0
    avg_g = 0.0
    avg_b = 0.0

    for r, g, b in pixels:
        avg_r += r
        avg_g += g
        avg_b += b
        h, s, v = colorsys.rgb_to_hsv(r / 255.0, g / 255.0, b / 255.0)
        if v < 0.08 or (s < 0.10 and v > 0.88):
            continue
        w = (s ** 1.6) * (0.35 + 0.65 * v) + 0.02
        weighted_r += r * w
        weighted_g += g * w
        weighted_b += b * w
        total_w += w

    if total_w > 0.5:
        cr = weighted_r / total_w / 255.0
        cg = weighted_g / total_w / 255.0
        cb = weighted_b / total_w / 255.0
        best_hue, best_sat, _ = colorsys.rgb_to_hsv(cr, cg, cb)
    else:
        n = max(1, len(pixels))
        cr = (avg_r / n) / 255.0
        cg = (avg_g / n) / 255.0
        cb = (avg_b / n) / 255.0
        best_hue, best_sat, _ = colorsys.rgb_to_hsv(cr, cg, cb)

    if best_sat < 0.14:
        # Neutral/monochrome cover -> cool slate charcoal
        outer = (36, 40, 48, 238)
        inner = (22, 24, 30, 236)
        border = (255, 255, 255, 34)
    else:
        sat_outer = max(0.42, min(0.76, best_sat * 0.95))
        val_outer = 0.27
        or_, og, ob = colorsys.hsv_to_rgb(best_hue, sat_outer, val_outer)

        sat_inner = max(0.46, min(0.82, best_sat))
        val_inner = 0.16
        ir, ig, ib = colorsys.hsv_to_rgb(best_hue, sat_inner, val_inner)

        br, bg_, bb = colorsys.hsv_to_rgb(best_hue, sat_outer * 0.65, 0.52)
        outer = (int(or_ * 255), int(og * 255), int(ob * 255), 240)
        inner = (int(ir * 255), int(ig * 255), int(ib * 255), 238)
        border = (int(br * 255), int(bg_ * 255), int(bb * 255), 110)

    return rgb_hex(*outer), rgb_hex(*inner), rgb_hex(*border)


def make_rounded_cover(src_img: Image.Image, out_path: str, size: int = 152, radius: int = 20) -> str:
    im = src_img.convert("RGBA")
    w, h = im.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    im = im.crop((left, top, left + side, top + side)).resize((size, size), Image.Resampling.LANCZOS)

    mask = Image.new("L", (size, size), 0)
    draw = ImageDraw.Draw(mask)
    draw.rounded_rectangle((0, 0, size - 1, size - 1), radius=radius, fill=255)
    im.putalpha(mask)
    im.save(out_path, "PNG")
    return out_path


def make_fallback_cover(out_path: str, size: int = 152) -> str:
    if os.path.exists(out_path):
        return out_path
    im = Image.new("RGBA", (size, size), (44, 48, 58, 255))
    draw = ImageDraw.Draw(im)
    draw.ellipse((size * 0.28, size * 0.56, size * 0.46, size * 0.74), fill=(210, 218, 232, 230))
    draw.ellipse((size * 0.54, size * 0.50, size * 0.72, size * 0.68), fill=(210, 218, 232, 230))
    draw.rectangle((size * 0.43, size * 0.25, size * 0.47, size * 0.65), fill=(210, 218, 232, 230))
    draw.rectangle((size * 0.69, size * 0.21, size * 0.73, size * 0.59), fill=(210, 218, 232, 230))
    draw.polygon(
        [(size * 0.43, size * 0.25), (size * 0.73, size * 0.21), (size * 0.73, size * 0.30), (size * 0.43, size * 0.34)],
        fill=(210, 218, 232, 230),
    )
    return make_rounded_cover(im, out_path, size=size, radius=20)


def resolve_cover_and_palette(art_url: str) -> Tuple[str, str, str, str]:
    fallback_path = os.path.join(COVER_DIR, "fallback.png")
    make_fallback_cover(fallback_path)
    default_palette = ("#242830ee", "#16181eec", "#ffffff24")

    if not art_url:
        return fallback_path, *default_palette

    key = sha1_hex(art_url)
    rounded_path = os.path.join(COVER_DIR, f"{key}_r.png")
    pal_path = os.path.join(COVER_DIR, f"{key}.pal.json")

    if os.path.exists(rounded_path) and os.path.exists(pal_path):
        try:
            with open(pal_path, "r", encoding="utf-8") as f:
                p = json.load(f)
            return rounded_path, p["outer"], p["inner"], p["border"]
        except Exception:
            pass

    raw_img: Optional[Image.Image] = None
    try:
        if art_url.startswith("file://"):
            local_path = urllib.parse.unquote(urllib.parse.urlparse(art_url).path)
            raw_img = Image.open(local_path)
        elif art_url.startswith("http://") or art_url.startswith("https://"):
            req = urllib.request.Request(art_url, headers={"User-Agent": "xde-music-lyrics/1.0"})
            with urllib.request.urlopen(req, timeout=5) as resp:
                data = resp.read()
            tmp_raw = os.path.join(COVER_DIR, f"{key}_raw")
            with open(tmp_raw, "wb") as f:
                f.write(data)
            raw_img = Image.open(tmp_raw)
        elif art_url.startswith("data:image/") and ";base64," in art_url:
            b64 = art_url.split(";base64,", 1)[1]
            data = base64.b64decode(b64)
            tmp_raw = os.path.join(COVER_DIR, f"{key}_raw")
            with open(tmp_raw, "wb") as f:
                f.write(data)
            raw_img = Image.open(tmp_raw)
        elif os.path.exists(art_url):
            raw_img = Image.open(art_url)
    except Exception:
        raw_img = None

    if raw_img is None:
        return fallback_path, *default_palette

    try:
        outer, inner, border = extract_palette(raw_img)
        make_rounded_cover(raw_img, rounded_path)
        with open(pal_path, "w", encoding="utf-8") as f:
            json.dump({"outer": outer, "inner": inner, "border": border}, f)
        return rounded_path, outer, inner, border
    except Exception:
        return fallback_path, *default_palette


def parse_lrc(lrc_text: str) -> List[Tuple[float, str]]:
    lines: List[Tuple[float, str]] = []
    for raw_line in lrc_text.splitlines():
        matches = list(LRC_TS_RE.finditer(raw_line))
        if not matches:
            continue
        text = LRC_TS_RE.sub("", raw_line).strip()
        if not text:
            text = "♪"
        for m in matches:
            mins = int(m.group(1))
            secs = float(m.group(2))
            lines.append((mins * 60.0 + secs, text))
    lines.sort(key=lambda x: x[0])
    return lines


def fetch_lyrics_for_track(
    artist: str, title: str, album: str, duration_sec: float, track_url: str
) -> Tuple[List[Tuple[float, str]], List[str], str]:
    """Return (synced_lines, plain_lines, status_msg)."""
    if track_url.startswith("file://"):
        local_audio = urllib.parse.unquote(urllib.parse.urlparse(track_url).path)
        base, _ = os.path.splitext(local_audio)
        lrc_local = base + ".lrc"
        if os.path.exists(lrc_local):
            try:
                with open(lrc_local, "r", encoding="utf-8", errors="replace") as f:
                    parsed = parse_lrc(f.read())
                if parsed:
                    return parsed, [], "synced"
            except Exception:
                pass

    cache_key = sha1_hex(f"{artist.lower()}|{title.lower()}|{album.lower()}")
    cache_lrc = os.path.join(LYRICS_DIR, f"{cache_key}.lrc")
    cache_plain = os.path.join(LYRICS_DIR, f"{cache_key}.txt")

    if os.path.exists(cache_lrc):
        try:
            with open(cache_lrc, "r", encoding="utf-8", errors="replace") as f:
                parsed = parse_lrc(f.read())
            if parsed:
                return parsed, [], "synced"
        except Exception:
            pass

    if os.path.exists(cache_plain):
        try:
            with open(cache_plain, "r", encoding="utf-8", errors="replace") as f:
                plain = [ln.strip() for ln in f.read().splitlines() if ln.strip()]
            if plain:
                return [], plain, "plain"
        except Exception:
            pass

    if not title:
        return [], [], "empty"

    headers = {"User-Agent": "xde-music-lyrics/1.0 (https://github.com/iwco)"}

    def query_lrclib(url: str) -> Optional[dict]:
        req = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(req, timeout=6) as resp:
            return json.loads(resp.read().decode("utf-8"))

    data = None
    try:
        params = {"track_name": title}
        if artist:
            params["artist_name"] = artist
        if album:
            params["album_name"] = album
        if duration_sec > 1.0:
            params["duration"] = str(int(round(duration_sec)))
        url = "https://lrclib.net/api/get?" + urllib.parse.urlencode(params)
        data = query_lrclib(url)
    except Exception:
        data = None

    if not data or (not data.get("syncedLyrics") and not data.get("plainLyrics")):
        try:
            q = f"{artist} {title}".strip()
            surl = "https://lrclib.net/api/search?" + urllib.parse.urlencode({"q": q})
            results = query_lrclib(surl)
            if isinstance(results, list) and results:
                for item in results:
                    if item.get("syncedLyrics"):
                        data = item
                        break
                if not data:
                    data = results[0]
        except Exception:
            pass

    if isinstance(data, dict):
        synced_raw = data.get("syncedLyrics") or ""
        plain_raw = data.get("plainLyrics") or ""
        if synced_raw:
            parsed = parse_lrc(synced_raw)
            if parsed:
                try:
                    with open(cache_lrc, "w", encoding="utf-8") as f:
                        f.write(synced_raw)
                except Exception:
                    pass
                return parsed, [], "synced"
        if plain_raw:
            plain = [ln.strip() for ln in plain_raw.splitlines() if ln.strip()]
            if plain:
                try:
                    with open(cache_plain, "w", encoding="utf-8") as f:
                        f.write(plain_raw)
                except Exception:
                    pass
                return [], plain, "plain"

    return [], [], "none"


class MprisWatcher:
    def __init__(self) -> None:
        self.bus = dbus.SessionBus()
        self.active_service: Optional[str] = None

    def _get_player_props(self, service: str) -> Optional[dict]:
        try:
            proxy = self.bus.get_object(service, "/org/mpris/MediaPlayer2")
            props = dbus.Interface(proxy, "org.freedesktop.DBus.Properties")
            status = str(props.Get("org.mpris.MediaPlayer2.Player", "PlaybackStatus"))
            meta = props.Get("org.mpris.MediaPlayer2.Player", "Metadata")
            try:
                pos_us = int(props.Get("org.mpris.MediaPlayer2.Player", "Position"))
            except Exception:
                pos_us = 0
            try:
                rate = float(props.Get("org.mpris.MediaPlayer2.Player", "Rate"))
            except Exception:
                rate = 1.0

            title = str(meta.get("xesam:title", "") or "")
            artists_raw = meta.get("xesam:artist", [])
            if isinstance(artists_raw, (list, dbus.Array)):
                artist = ", ".join(str(a) for a in artists_raw if str(a))
            else:
                artist = str(artists_raw or "")
            album = str(meta.get("xesam:album", "") or "")
            art_url = str(meta.get("mpris:artUrl", "") or "")
            track_url = str(meta.get("xesam:url", "") or "")
            length_us = int(meta.get("mpris:length", 0) or 0)

            return {
                "service": service,
                "status": status,
                "title": title,
                "artist": artist,
                "album": album,
                "art_url": art_url,
                "track_url": track_url,
                "position": pos_us / 1_000_000.0,
                "duration": length_us / 1_000_000.0,
                "rate": rate if rate > 0.0 else 1.0,
            }
        except Exception:
            return None

    def poll(self) -> Optional[dict]:
        try:
            dbus_obj = self.bus.get_object("org.freedesktop.DBus", "/org/freedesktop/DBus")
            dbus_iface = dbus.Interface(dbus_obj, "org.freedesktop.DBus")
            names = [str(n) for n in dbus_iface.ListNames() if str(n).startswith("org.mpris.MediaPlayer2.")]
        except Exception:
            return None

        best: Optional[dict] = None
        for svc in names:
            info = self._get_player_props(svc)
            if not info or not info["title"]:
                continue
            if info["status"] == "Playing":
                self.active_service = svc
                return info
            if svc == self.active_service and best is None:
                best = info
            elif best is None:
                best = info

        if best:
            self.active_service = best["service"]
        else:
            self.active_service = None
        return best

    def call_method(self, method: str) -> None:
        if not self.active_service:
            return
        try:
            proxy = self.bus.get_object(self.active_service, "/org/mpris/MediaPlayer2")
            player = dbus.Interface(proxy, "org.mpris.MediaPlayer2.Player")
            getattr(player, method)()
        except Exception:
            pass


def build_widget_tree(
    cover_path: str,
    outer_bg: str,
    lyrics_bg: str,
    border_col: str,
    title: str,
    artist: str,
    play_icon: str,
    progress_ratio: float,
    time_str: str,
    lyrics_lines: List[str],
    active_idx: int,
) -> dict:
    return {
        "id": "music_card",
        "type": "column",
        "width": "grow",
        "height": "grow",
        "bg": outer_bg,
        "border": border_col,
        "animate": True,
        "radius": 16,
        "padding": [14, 14, 14, 14],
        "gap": 12,
        "children": [
            {
                "type": "row",
                "width": "grow",
                "gap": 14,
                "alignY": "center",
                "children": [
                    {"id": "cover_img", "type": "icon", "path": cover_path, "size": 74},
                    {
                        "type": "column",
                        "width": "grow",
                        "gap": 4,
                        "children": [
                            {
                                "id": "track_title",
                                "type": "text",
                                "text": title,
                                "font": "Google Sans Display",
                                "weight": "bold",
                                "size": 19,
                                "color": "#ffffff",
                                "width": "grow",
                                "wrap": "none",
                                "ellipsis": True,
                                "transition": "fade",
                            },
                            {
                                "id": "track_artist",
                                "type": "text",
                                "text": artist,
                                "font": "Google Sans",
                                "weight": "medium",
                                "size": 14,
                                "color": "#ffffffc4",
                                "width": "grow",
                                "wrap": "none",
                                "ellipsis": True,
                                "transition": "fade",
                            },
                            {
                                "type": "row",
                                "width": "grow",
                                "gap": 8,
                                "padding": [0, 0, 4, 0],
                                "alignY": "center",
                                "children": [
                                    {
                                        "id": "track_prog",
                                        "type": "progress",
                                        "value": progress_ratio,
                                        "height": 4,
                                        "width": "grow",
                                        "bg": "#ffffff2c",
                                        "color": "#ffffffdc",
                                    },
                                    {
                                        "id": "track_time",
                                        "type": "text",
                                        "text": time_str,
                                        "font": "Google Sans",
                                        "weight": "medium",
                                        "size": 11,
                                        "color": "#ffffff96",
                                        "wrap": "none",
                                    },
                                ],
                            },
                        ],
                    },
                    {
                        "type": "row",
                        "gap": 5,
                        "alignY": "center",
                        "children": [
                            {
                                "id": "btn_prev",
                                "type": "button",
                                "icon": "media-skip-backward-symbolic",
                                "iconSize": 14,
                                "bg": "#ffffff1c",
                                "color": "#ffffffeb",
                                "radius": 9,
                                "padding": [8, 8, 8, 8],
                            },
                            {
                                "id": "btn_play",
                                "type": "button",
                                "icon": play_icon,
                                "iconSize": 15,
                                "bg": "#ffffff2c",
                                "color": "#ffffffff",
                                "radius": 9,
                                "padding": [9, 9, 9, 9],
                            },
                            {
                                "id": "btn_next",
                                "type": "button",
                                "icon": "media-skip-forward-symbolic",
                                "iconSize": 14,
                                "bg": "#ffffff1c",
                                "color": "#ffffffeb",
                                "radius": 9,
                                "padding": [8, 8, 8, 8],
                            },
                        ],
                    },
                ],
            },
            {
                "id": "lyrics_card",
                "type": "column",
                "width": "grow",
                "height": "grow",
                "bg": lyrics_bg,
                "animate": True,
                "radius": 13,
                "padding": [14, 14, 10, 10],
                "children": [
                    {
                        "id": "lyrics_view",
                        "type": "lyrics",
                        "width": "grow",
                        "height": "grow",
                        "font": "Google Sans Display",
                        "weight": "bold",
                        "size": 24,
                        "mutedSize": 18,
                        "color": "#ffffffff",
                        "mutedColor": "#ffffff72",
                        "gap": 12,
                        "maxLines": 2,
                        "lines": lyrics_lines,
                        "active": active_idx,
                    },
                ],
            },
        ],
    }


def active_lyrics_state(synced: List[Tuple[float, str]], plain: List[str], pos: float, status: str) -> Tuple[Tuple[str, ...], int]:
    if synced:
        lines = tuple(txt for _, txt in synced[:256])
        idx = -1
        for i, (ts, _) in enumerate(synced[:256]):
            if pos + 0.15 >= ts:
                idx = i
            else:
                break
        return lines, idx
    if plain:
        return tuple(plain[:256]), 0
    if status == "loading":
        return ("Searching synced lyrics...",), 0
    if status == "none":
        return ("No synced lyrics found",), 0
    return ("Play a track to see lyrics",), 0


def create_preview_sample(out_cover: str) -> None:
    # Green-accented dark album cover matching the user's "2001" reference
    im = Image.new("RGB", (256, 256), (6, 8, 6))
    draw = ImageDraw.Draw(im)
    draw.rectangle((18, 18, 110, 42), fill=(32, 168, 28))
    draw.rectangle((160, 200, 238, 238), fill=(32, 168, 28))
    draw.ellipse((128, 185, 162, 236), fill=(48, 205, 42))
    im.save(out_cover, "PNG")


def main() -> int:
    parser = argparse.ArgumentParser(description="XDE Music + Synced Lyrics Desktop Widget")
    parser.add_argument("--preview-test", action="store_true", help="Run with simulated Forgot About Dre track")
    args = parser.parse_args()

    ensure_dirs()
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.connect(get_widget_socket_path())
    sock.setblocking(False)
    writer = WidgetWriter(sock)

    fallback_cover = os.path.join(COVER_DIR, "fallback.png")
    make_fallback_cover(fallback_cover)

    current_cover = fallback_cover
    outer_bg, lyrics_bg, border_col = "#242830ee", "#16181eec", "#ffffff24"

    create_payload = {
        "op": "create",
        "id": WIDGET_ID,
        "target": "desktop",
        "cols": 5,
        "rows": 3,
        "draggable": True,
        "persist": False,
        "root": build_widget_tree(
            current_cover,
            outer_bg,
            lyrics_bg,
            border_col,
            "No Active Track",
            "Waiting for media player",
            "media-playback-start-symbolic",
            0.0,
            "0:00",
            ["Play music in any MPRIS player"],
            0,
        ),
    }

    watcher = None if args.preview_test else MprisWatcher()
    lock = threading.Lock()
    track_state: Dict[str, object] = {
        "key": "",
        "synced": [],
        "plain": [],
        "lyr_status": "empty",
        "cover": fallback_cover,
        "outer": outer_bg,
        "inner": lyrics_bg,
        "border": border_col,
    }

    if args.preview_test:
        preview_raw = os.path.join(COVER_DIR, "preview_2001.png")
        create_preview_sample(preview_raw)
        cpath, obg, ibg, bcol = resolve_cover_and_palette(preview_raw)
        sample_lrc = parse_lrc(
            "[00:00.00]Y'all know me, still same O.G.\n"
            "[00:01.20]But I've been low-key\n"
            "[00:03.60]Hated on by most these niggas\n"
            "[00:06.00]With no cheese, no deals and no G's\n"
            "[00:08.40]No wheels and no keys, no boats, no snowmobiles\n"
            "[00:11.00]And no skis\n"
        )
        track_state.update(
            {
                "key": "preview",
                "synced": sample_lrc,
                "lyr_status": "synced",
                "cover": cpath,
                "outer": obg,
                "inner": ibg,
                "border": bcol,
            }
        )

    def load_track_assets_async(tkey: str, artist: str, title: str, album: str, dur: float, art_url: str, turl: str):
        cpath, obg, ibg, bcol = resolve_cover_and_palette(art_url)
        with lock:
            if track_state["key"] == tkey:
                track_state["cover"] = cpath
                track_state["outer"] = obg
                track_state["inner"] = ibg
                track_state["border"] = bcol
        synced, plain, lstatus = fetch_lyrics_for_track(artist, title, album, dur, turl)
        with lock:
            if track_state["key"] == tkey:
                track_state["synced"] = synced
                track_state["plain"] = plain
                track_state["lyr_status"] = lstatus

    last_mpris_poll = 0.0
    last_info: Optional[dict] = None
    last_sent_sig = None
    last_sent_lines: Optional[Tuple[str, ...]] = ("Play music in any MPRIS player",)
    last_bg_sig = (outer_bg, lyrics_bg, border_col, current_cover)
    rx_buf = b""
    start_t = time.monotonic()
    last_tick_t = start_t
    smooth_pos = 0.0
    smooth_key = ""
    last_raw_pos: Optional[float] = None
    mpris_drift = 0.0

    try:
        writer.send_json(create_payload)
        while True:
            writer.flush()
            try:
                chunk = sock.recv(4096)
                if chunk == b"":
                    break
                rx_buf += chunk
                while b"\n" in rx_buf:
                    line, rx_buf = rx_buf.split(b"\n", 1)
                    if not line:
                        continue
                    msg = json.loads(line.decode("utf-8"))
                    if msg.get("op") == "event" and msg.get("id") == WIDGET_ID:
                        ev_name = msg.get("event")
                        ctrl = msg.get("control")
                        if ev_name == "removed":
                            return 0
                        if watcher and ev_name == "click":
                            if ctrl == "btn_prev":
                                watcher.call_method("Previous")
                                last_mpris_poll = 0.0
                            elif ctrl == "btn_play":
                                watcher.call_method("PlayPause")
                                last_mpris_poll = 0.0
                            elif ctrl == "btn_next":
                                watcher.call_method("Next")
                                last_mpris_poll = 0.0
            except BlockingIOError:
                pass

            now = time.monotonic()
            tick_dt = max(0.0, min(0.5, now - last_tick_t))
            last_tick_t = now

            if args.preview_test:
                elapsed = now - start_t + 1.5
                last_info = {
                    "status": "Playing",
                    "title": "Forgot About Dre",
                    "artist": "Dr. Dre, Eminem",
                    "album": "2001",
                    "position": elapsed,
                    "duration": 222.0,
                    "rate": 1.0,
                }
                smooth_pos = elapsed
                smooth_key = "preview"
            else:
                if last_info and last_info["status"] == "Playing":
                    rate_scale = 0.88 if mpris_drift < -0.20 else 1.0
                    smooth_pos += tick_dt * float(last_info["rate"]) * rate_scale

                if now - last_mpris_poll >= 0.45:
                    last_mpris_poll = now
                    info = watcher.poll() if watcher else None
                    last_info = info
                    if info:
                        tkey = f"{info['artist']}|{info['title']}|{info['album']}|{info['art_url']}"
                        raw_pos = float(info["position"])
                        if tkey != smooth_key:
                            smooth_key = tkey
                            smooth_pos = raw_pos
                            last_raw_pos = raw_pos
                            mpris_drift = 0.0
                        else:
                            pos_changed = last_raw_pos is None or abs(raw_pos - last_raw_pos) >= 0.005
                            last_raw_pos = raw_pos
                            diff = raw_pos - smooth_pos
                            if info["status"] != "Playing":
                                if abs(diff) > 0.15:
                                    smooth_pos = raw_pos
                                mpris_drift = 0.0
                            elif diff > 0.8 or diff < -1.2 or (raw_pos <= 0.25 and smooth_pos > 0.9):
                                # Real seek / track restart
                                smooth_pos = raw_pos
                                mpris_drift = 0.0
                            elif pos_changed:
                                mpris_drift = diff
                                if diff > 0.0:
                                    smooth_pos += diff * 0.35

                        with lock:
                            if track_state["key"] != tkey:
                                track_state["key"] = tkey
                                track_state["synced"] = []
                                track_state["plain"] = []
                                track_state["lyr_status"] = "loading"
                                th = threading.Thread(
                                    target=load_track_assets_async,
                                    args=(
                                        tkey,
                                        info["artist"],
                                        info["title"],
                                        info["album"],
                                        info["duration"],
                                        info["art_url"],
                                        info["track_url"],
                                    ),
                                    daemon=True,
                                )
                                th.start()
                    else:
                        smooth_key = ""
                        smooth_pos = 0.0
                        last_raw_pos = None
                        mpris_drift = 0.0
                        with lock:
                            if track_state["key"] != "":
                                track_state["key"] = ""
                                track_state["synced"] = []
                                track_state["plain"] = []
                                track_state["lyr_status"] = "empty"
                                track_state["cover"] = fallback_cover
                                track_state["outer"] = "#242830ee"
                                track_state["inner"] = "#16181eec"
                                track_state["border"] = "#ffffff24"

            with lock:
                synced = list(track_state["synced"])
                plain = list(track_state["plain"])
                lstatus = str(track_state["lyr_status"])
                cov = str(track_state["cover"])
                obg = str(track_state["outer"])
                ibg = str(track_state["inner"])
                bcol = str(track_state["border"])

            if last_info:
                dur = float(last_info["duration"])
                if dur > 0.0:
                    smooth_pos = max(0.0, min(dur, smooth_pos))
                    pos = smooth_pos
                    prog = pos / dur
                    tstr = f"{fmt_time(pos)} / {fmt_time(dur)}"
                else:
                    pos = max(0.0, smooth_pos)
                    prog = 0.0
                    tstr = fmt_time(pos)
                title = last_info["title"]
                artist = last_info["artist"] or "Unknown Artist"
                play_icon = (
                    "media-playback-pause-symbolic"
                    if last_info["status"] == "Playing"
                    else "media-playback-start-symbolic"
                )
            else:
                pos = 0.0
                prog = 0.0
                tstr = "0:00"
                title = "No Active Track"
                artist = "Waiting for media player"
                play_icon = "media-playback-start-symbolic"

            lyr_lines, lyr_active = active_lyrics_state(synced, plain, pos, lstatus)
            bg_sig = (obg, ibg, bcol, cov)
            ui_sig = (title, artist, play_icon, round(prog, 3), tstr, lyr_lines, lyr_active)

            if bg_sig != last_bg_sig or ui_sig != last_sent_sig:
                patches: List[dict] = [
                    {"id": "track_title", "text": title},
                    {"id": "track_artist", "text": artist},
                    {"id": "btn_play", "icon": play_icon},
                    {"id": "track_prog", "value": prog},
                    {"id": "track_time", "text": tstr},
                ]
                lyr_patch: dict = {"id": "lyrics_view", "active": lyr_active}
                if lyr_lines != last_sent_lines:
                    last_sent_lines = lyr_lines
                    lyr_patch["lines"] = list(lyr_lines)
                patches.append(lyr_patch)
                if bg_sig != last_bg_sig:
                    last_bg_sig = bg_sig
                    patches.extend(
                        [
                            {"id": "music_card", "bg": obg, "border": bcol},
                            {"id": "lyrics_card", "bg": ibg},
                            {"id": "cover_img", "path": cov},
                        ]
                    )
                last_sent_sig = ui_sig
                writer.send_json({"op": "update", "id": WIDGET_ID, "patch": patches})

            time.sleep(0.08)
    except KeyboardInterrupt:
        pass
    except (OSError, BufferError) as error:
        print(f"Widget connection failed: {error}", file=sys.stderr)
        return 1
    finally:
        sock.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
