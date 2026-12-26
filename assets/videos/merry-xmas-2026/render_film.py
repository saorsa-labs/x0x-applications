#!/usr/bin/env python3
"""
Code-first visual story renderer for x0x-applications.
Inspired by anomalyco/bloodshot: deterministic render_frame(t), single beat grid,
synthesized stereo soundtrack, Loch & Sandstone palette.

Usage:
  uv run --with pillow --with numpy python3 render_film.py --stills
  uv run --with pillow --with numpy python3 render_film.py --render
"""
from __future__ import annotations

import argparse
import math
import os
import subprocess
import sys
import wave
from pathlib import Path
from typing import Callable

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

# ---------------------------------------------------------------------------
# Paths & constants
# ---------------------------------------------------------------------------
HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent.parent
OUT_MP4 = HERE / "x0x-applications-story.mp4"
OUT_WAV = HERE / "soundtrack.wav"
STILLS_DIR = HERE / "stills"

W, H = 1920, 1080
FPS = 30
BPM = 120.0
BEAT = 60.0 / BPM  # 0.5 s per beat

# Loch & Sandstone palette (from packages/x0x_base/palette.blood)
BG = (0xF7, 0xF4, 0xEE)            # #F7F4EE sandstone paper
BG_ALT = (0xEC, 0xE7, 0xDE)        # #ECE7DE
SURFACE = (0xFC, 0xFB, 0xF8)       # #FCFBF8 folio card
STMT_BG = (0xDF, 0xEC, 0xEB)       # #DFECEB soft loch tint
HEATHER_BG = (0xF2, 0xE6, 0xE6)    # soft blush tint for refusals
INK = (0x21, 0x30, 0x34)           # #213034 slate ink
MUTED = (0x41, 0x53, 0x58)         # #415358 muted slate
ACCENT = (0x25, 0x62, 0x65)        # #256265 loch teal
ACCENT_HI = (0x1A, 0x4A, 0x4D)     # #1A4A4D deep teal
ACCENT_LT = (0x8E, 0xCA, 0xC8)     # soft loch highlight
HEATHER = (0x8C, 0x4E, 0x51)       # #8C4E51 dusty heather
LINE = (0xD5, 0xCF, 0xC4)          # #D5CFC4 continuous drafting rule
LINE_UI = (0xB8, 0xB2, 0xA6)       # slightly stronger rule
GOLD = (0xB8, 0x8B, 0x2E)          # trusted star
BLUE = (0x3D, 0x6E, 0x8E)          # known star
RED = (0x9E, 0x3E, 0x42)           # blocked star
GREEN = (0x3A, 0x7A, 0x5C)         # verified check

# ---------------------------------------------------------------------------
# Timeline (seconds) — total 63.0 s (1890 frames at 30 fps)
# ---------------------------------------------------------------------------
SCENES = [
    ("open", 0.0, 7.5),
    ("app_store", 7.5, 20.5),         # Lead story: 13 s (3 sub-beats)
    ("constellation", 20.5, 26.0),
    ("tight", 26.0, 34.0),            # Hero community beat: 8 s ("not Slack!")
    ("agent_guild", 34.0, 39.5),
    ("swarm_studio", 39.5, 45.0),
    ("dead_drop_arcade", 45.0, 50.5),
    ("mesh_dj", 50.5, 56.0),
    ("secret_vault", 56.0, 61.5),
    ("citizen_press", 61.5, 67.0),
    ("close", 67.0, 73.0),
]
DURATION = SCENES[-1][2]
TOTAL_FRAMES = int(round(DURATION * FPS))

# Story copy — easy to swap when Fable adds refinements
COPY = {
    "app_store": {
        "num": "01",
        "act": "TRUST THE FRONT DOOR",
        "title": "App Store",
        "tagline": "One catalog. Zero gatekeepers. Every byte accounted for.",
        "beat_a": "Decentralised apps stall without a safe front door — anyone can run this single store, where new apps auto-appear as peers announce them.",
        "beat_b": "Web-of-Trust ratings & ML-DSA-65 signatures verify every release. Autonomi holds permanent immutable copies — zero MITM swaps.",
        "beat_c": "Fail-closed OS sandboxes (Seatbelt, bwrap, AppContainer) and isolated wasm-web keep every app out of your keys.",
        "status": "PRE-ALPHA",
    },
    "constellation": {
        "num": "02",
        "act": "SEE THE NETWORK",
        "title": "Constellation",
        "tagline": "See the room you're actually in.",
        "body": "Decentralised communities can't trust a black-box dashboard. Constellation draws your live x0x peers, fleet, and spaces directly from your local daemon — view-only, zero relays.",
        "edge": "No central analytics or hidden server routing.",
        "take": "App builders inspect live gossip; communities see who is truly in the room.",
        "status": "LIVE TODAY",
        "pills": ["Gold: Trusted", "Blue: Known", "Red: Blocked", "View-only"],
    },
    "tight": {
        "num": "03",
        "act": "BUILD TOGETHER",
        "title": "Tight",
        "tagline": "Keep your community tight — no slacking.",
        "body": "It's NOT Slack: no 270 MB Electron bloat, no SaaS landlord, no federation, no polling. Native Blood (<10 MB) brings humans and AI harnesses together as first-class peers.",
        "edge": "Zero servers, MLS private spaces, DM-only onboarding.",
        "take": "Communities own every room, thread & CRDT canvas.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["Not Slack", "<10 MB Native", "MLS Spaces", "Humans + AI"],
    },
    "agent_guild": {
        "num": "04",
        "act": "BUILD TOGETHER",
        "title": "Agent Guild",
        "tagline": "Many minds. One quiet table.",
        "body": "Cloud agent dashboards trap your workflow behind API keys and billing walls. Agent Guild lets humans and mixed AI agents coordinate inside one local x0x room over CRDT task lists.",
        "edge": "Loopback-only tokens; keys never leave your machine.",
        "take": "Turns solo prompting into a transparent community guild with clear handoffs.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["Multi-agent", "CRDT Tasks", "Loopback only"],
    },
    "swarm_studio": {
        "num": "05",
        "act": "BUILD TOGETHER",
        "title": "Swarm Studio",
        "tagline": "Draw offline. Converge on contact.",
        "body": "Your team's architecture sketches shouldn't lock behind a cloud seat license. Native GPU vector canvases sync peer-to-peer with calm A10 storm bounds: 32 KiB cap and 400 ms debounce.",
        "edge": "No central canvas server; offline laptops stay full studios.",
        "take": "Resilient co-design that refuses noisy floods so every peer stays fast.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["32 KiB cap", "400 ms debounce", "Offline-first"],
    },
    "dead_drop_arcade": {
        "num": "06",
        "act": "PLAY TOGETHER",
        "title": "Dead-Drop Arcade",
        "tagline": "Your move. Your signature.",
        "body": "A timeless board game doesn't need accounts, matchmaking servers, or ad trackers. Every chess move travels peer-to-peer as a signed ML-DSA-65 proof — playable even as a dead drop.",
        "edge": "Zero accounts, zero backends, tamper-evident game logs.",
        "take": "Shows decentralised apps can be joyful, playful, and cryptographically fair.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["ML-DSA-65 moves", "No accounts", "P2P Chess"],
    },
    "mesh_dj": {
        "num": "07",
        "act": "PLAY TOGETHER",
        "title": "Mesh DJ",
        "tagline": "Same bar. Same beat. Zero platform.",
        "body": "Shared music rooms shouldn't die when a streaming API changes its pricing. CRDT vote queues and synchronized clocks keep every peer on the exact same beat with no central DJ.",
        "edge": "Zero subscription lock-in; peers converge on one live clock.",
        "take": "Democratic community curation — the room votes, no algorithm decides.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["CRDT Queue", "Live Sync", "Democratic Vote"],
    },
    "secret_vault": {
        "num": "08",
        "act": "KEEP WHAT MATTERS",
        "title": "Secret Vault",
        "tagline": "What your family keeps, stays yours.",
        "body": "Cloud password managers turn one breach into everyone's crisis. MLS end-to-end encryption syncs recovery notes and keys solely across your enrolled x0x devices with Autonomi backups.",
        "edge": "Zero server trust; revoked devices lose access immediately.",
        "take": "A multi-generational family time capsule built to outlive startups.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["MLS E2EE", "Time Capsule", "Autonomi Backup"],
    },
    "citizen_press": {
        "num": "09",
        "act": "SPEAK FREELY",
        "title": "Citizen Press",
        "tagline": "Publish without permission. Outlast the delete button.",
        "body": "When publishing requires a host, speech can always be quietly unplugged. Signed ML-DSA-65 dispatches travel P2P with Autonomi pinning; anything unverified collapses to \"Unknown writer\".",
        "edge": "No algorithmic gatekeeper, no central kill switch.",
        "take": "Local-only muting gives communities calm curation without censoring peers.",
        "status": "DEMO → LIVE v0.69",
        "pills": ["ML-DSA-65", "Autonomi Pinning", "Neutral Provenance"],
    },
}

APPS_ORDER = [
    ("app-store", "App Store"),
    ("constellation", "Constellation"),
    ("tight", "Tight"),
    ("agent_guild", "Agent Guild"),
    ("swarm_studio", "Swarm Studio"),
    ("dead_drop_arcade", "Dead-Drop Arcade"),
    ("mesh_dj", "Mesh DJ"),
    ("secret_vault", "Secret Vault"),
    ("citizen_press", "Citizen Press"),
]

# ---------------------------------------------------------------------------
# Easing & math helpers
# ---------------------------------------------------------------------------
def clamp(x: float, lo: float = 0.0, hi: float = 1.0) -> float:
    return lo if x < lo else hi if x > hi else x


def ease_out_cubic(x: float) -> float:
    x = clamp(x)
    return 1.0 - (1.0 - x) ** 3


def ease_in_out_cubic(x: float) -> float:
    x = clamp(x)
    return 4 * x * x * x if x < 0.5 else 1 - ((-2 * x + 2) ** 3) / 2


def ease_out_back(x: float) -> float:
    x = clamp(x)
    c1 = 1.70158
    c3 = c1 + 1.0
    return 1.0 + c3 * ((x - 1.0) ** 3) + c1 * ((x - 1.0) ** 2)


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def rgba(rgb: tuple[int, int, int], a: float) -> tuple[int, int, int, int]:
    return (rgb[0], rgb[1], rgb[2], int(clamp(a) * 255))


def mix(c1: tuple[int, int, int], c2: tuple[int, int, int], t: float) -> tuple[int, int, int]:
    t = clamp(t)
    return (
        int(c1[0] + (c2[0] - c1[0]) * t),
        int(c1[1] + (c2[1] - c1[1]) * t),
        int(c1[2] + (c2[2] - c1[2]) * t),
    )


def beat_pulse(t: float, decay: float = 6.0) -> float:
    phase = (t / BEAT) % 1.0
    return math.exp(-phase * decay)


# ---------------------------------------------------------------------------
# Fonts & cached assets
# ---------------------------------------------------------------------------
_FONT_CACHE: dict[tuple[str, int], ImageFont.FreeTypeFont] = {}


def font(kind: str, size: int) -> ImageFont.FreeTypeFont:
    key = (kind, size)
    if key in _FONT_CACHE:
        return _FONT_CACHE[key]
    if kind == "bold":
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=0)
    elif kind == "demi":
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=2)
    elif kind == "medium":
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=5)
    elif kind == "reg":
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=7)
    elif kind == "mono":
        f = ImageFont.truetype("/System/Library/Fonts/Menlo.ttc", size, index=0)
    elif kind == "mono_bold":
        f = ImageFont.truetype("/System/Library/Fonts/Menlo.ttc", size, index=1)
    else:
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=7)
    _FONT_CACHE[key] = f
    return f


def wrap_text(draw: ImageDraw.ImageDraw, text: str, fnt: ImageFont.FreeTypeFont, max_w: int) -> list[str]:
    words = text.split()
    lines: list[str] = []
    cur = ""
    for w in words:
        cand = w if not cur else f"{cur} {w}"
        if draw.textlength(cand, font=fnt) <= max_w:
            cur = cand
        else:
            if cur:
                lines.append(cur)
            cur = w
    if cur:
        lines.append(cur)
    return lines


def make_paper_bg() -> Image.Image:
    rng = np.random.default_rng(42)
    noise = rng.normal(0.0, 2.2, (H, W, 1)).astype(np.float32)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    nx = (xx - W * 0.5) / (W * 0.65)
    ny = (yy - H * 0.5) / (H * 0.65)
    vig = np.clip(nx * nx + ny * ny, 0.0, 1.5)[..., None] * 6.5
    base = np.zeros((H, W, 3), dtype=np.float32)
    base[..., 0] = BG[0]
    base[..., 1] = BG[1]
    base[..., 2] = BG[2]
    arr = np.clip(base + noise - vig, 0, 255).astype(np.uint8)
    img = Image.fromarray(arr, mode="RGB")

    # Subtle drafting dot grid
    d = ImageDraw.Draw(img, "RGBA")
    for y in range(60, H, 60):
        for x in range(60, W, 60):
            d.ellipse((x - 1, y - 1, x + 1, y + 1), fill=rgba(LINE, 0.55))

    # Outer folio margin frame
    d.rectangle((48, 48, W - 48, H - 48), outline=rgba(LINE, 0.85), width=1)
    # Corner registration ticks
    for cx, cy, dx, dy in [(48, 48, 1, 1), (W - 48, 48, -1, 1), (48, H - 48, 1, -1), (W - 48, H - 48, -1, -1)]:
        d.line((cx - dx * 12, cy, cx + dx * 18, cy), fill=rgba(ACCENT, 0.55), width=2)
        d.line((cx, cy - dy * 12, cx, cy + dy * 18), fill=rgba(ACCENT, 0.55), width=2)
    return img


def round_mask(size: tuple[int, int], radius: int) -> Image.Image:
    w, h = size
    scale = 2
    m = Image.new("L", (w * scale, h * scale), 0)
    md = ImageDraw.Draw(m)
    md.rounded_rectangle((0, 0, w * scale - 1, h * scale - 1), radius=radius * scale, fill=255)
    return m.resize((w, h), Image.Resampling.LANCZOS)


def make_icon(path: Path, size: int) -> Image.Image:
    im = Image.open(path).convert("RGBA").resize((size, size), Image.Resampling.LANCZOS)
    mask = round_mask((size, size), int(size * 0.22))
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    out.paste(im, (0, 0), mask)
    return out


class Assets:
    def __init__(self) -> None:
        self.bg = make_paper_bg()
        self.icons_lg: dict[str, Image.Image] = {}
        self.icons_sm: dict[str, Image.Image] = {}
        self.icons_xs: dict[str, Image.Image] = {}
        self.headers: dict[str, Image.Image] = {}
        self.hero = Image.open(REPO / "docs/assets/hero-banner.jpg").convert("RGB")
        self.constellation_shot = Image.open(REPO / "apps/constellation/picture.png").convert("RGB")

        for slug, _ in APPS_ORDER:
            ip = REPO / "apps" / slug / "bundle/icon.png"
            self.icons_lg[slug] = make_icon(ip, 128)
            self.icons_sm[slug] = make_icon(ip, 88)
            self.icons_xs[slug] = make_icon(ip, 64)
            hp = REPO / "apps" / slug / "assets/header.jpg"
            if hp.exists():
                self.headers[slug] = Image.open(hp).convert("RGB")


# ---------------------------------------------------------------------------
# UI drawing primitives
# ---------------------------------------------------------------------------
def shadow_card(
    canvas: Image.Image,
    box: tuple[int, int, int, int],
    radius: int = 20,
    fill: tuple[int, int, int, int] = (*SURFACE, 255),
    outline: tuple[int, int, int, int] = (*LINE, 255),
    outline_w: int = 2,
    shadow_alpha: float = 0.08,
    offset_y: int = 10,
) -> None:
    x0, y0, x1, y1 = box
    pad = 24
    sw, sh = (x1 - x0) + pad * 2, (y1 - y0) + pad * 2
    sh_img = Image.new("RGBA", (sw, sh), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sh_img)
    sd.rounded_rectangle(
        (pad, pad + offset_y, sw - pad, sh - pad + offset_y),
        radius=radius,
        fill=rgba(INK, shadow_alpha),
    )
    sh_img = sh_img.filter(ImageFilter.GaussianBlur(12))
    canvas.paste(sh_img, (x0 - pad, y0 - pad), sh_img)
    d = ImageDraw.Draw(canvas, "RGBA")
    d.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=outline_w)


def draw_pill(
    d: ImageDraw.ImageDraw,
    x: int,
    y: int,
    text: str,
    bg: tuple[int, int, int],
    fg: tuple[int, int, int],
    border: tuple[int, int, int] | None = None,
    fnt: ImageFont.FreeTypeFont | None = None,
    pad_x: int = 16,
    pad_y: int = 8,
    alpha: float = 1.0,
) -> int:
    fnt = fnt or font("mono_bold", 15)
    tw = int(d.textlength(text, font=fnt))
    bbox = d.textbbox((0, 0), text, font=fnt)
    th = bbox[3] - bbox[1]
    w = tw + pad_x * 2
    h = th + pad_y * 2 + 2
    out_c = rgba(border, alpha) if border else None
    d.rounded_rectangle((x, y, x + w, y + h), radius=h // 2, fill=rgba(bg, alpha), outline=out_c, width=1)
    d.text((x + pad_x, y + pad_y - bbox[1]), text, font=fnt, fill=rgba(fg, alpha))
    return w


def paste_image_cover(
    canvas: Image.Image,
    src: Image.Image,
    box: tuple[int, int, int, int],
    radius: int = 16,
    zoom: float = 1.0,
    pan_x: float = 0.0,
    pan_y: float = 0.0,
) -> None:
    x0, y0, x1, y1 = box
    tw, th = x1 - x0, y1 - y0
    sw, sh = src.size
    scale = max(tw / sw, th / sh) * zoom
    nw, nh = int(sw * scale), int(sh * scale)
    resized = src.resize((nw, nh), Image.Resampling.LANCZOS)
    cx = (nw - tw) // 2 + int(pan_x * max(0, (nw - tw) // 2))
    cy = (nh - th) // 2 + int(pan_y * max(0, (nh - th) // 2))
    cx = max(0, min(nw - tw, cx))
    cy = max(0, min(nh - th, cy))
    cropped = resized.crop((cx, cy, cx + tw, cy + th)).convert("RGBA")
    mask = round_mask((tw, th), radius)
    canvas.paste(cropped, (x0, y0), mask)


def draw_chrome(d: ImageDraw.ImageDraw, t: float, label: str, scene_idx: int) -> None:
    frame_no = int(round(t * FPS))
    d.text((76, 66), "X0X  ·  APPLICATIONS", font=font("mono_bold", 15), fill=rgba(ACCENT, 0.9))
    right_txt = f"F{frame_no:04d}  ·  {t:05.2f}s  ·  {label}"
    rw = d.textlength(right_txt, font=font("mono", 14))
    d.text((W - 76 - rw, 66), right_txt, font=font("mono", 14), fill=rgba(MUTED, 0.8))

    # Top hairline progress bar
    prog = clamp(t / DURATION)
    d.line((76, 98, W - 76, 98), fill=rgba(LINE, 0.9), width=2)
    px = int(lerp(76, W - 76, prog))
    d.line((76, 98, px, 98), fill=rgba(ACCENT, 0.95), width=3)
    d.ellipse((px - 4, 94, px + 4, 102), fill=rgba(ACCENT, 1.0))

    # Bottom chapter rail
    d.line((76, H - 82, W - 76, H - 82), fill=rgba(LINE, 0.75), width=1)
    names = ["OPEN", "01 STORE", "02 MAP", "03 TIGHT", "04 GUILD", "05 SWARM", "06 CHESS", "07 DJ", "08 VAULT", "09 PRESS", "SUITE"]
    step = (W - 152) / len(names)
    for i, nm in enumerate(names):
        cx = int(76 + step * i)
        active = i == scene_idx
        col = ACCENT if active else MUTED
        al = 1.0 if active else 0.45
        d.text((cx, H - 70), nm, font=font("mono_bold" if active else "mono", 12), fill=rgba(col, al))
        if active:
            d.line((cx, H - 82, cx + int(d.textlength(nm, font=font("mono_bold", 12))), H - 82), fill=rgba(ACCENT, 1.0), width=3)


def draw_icon_with_shadow(canvas: Image.Image, icon: Image.Image, x: int, y: int) -> None:
    sz = icon.size[0]
    sh = Image.new("RGBA", (sz + 32, sz + 32), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sh)
    sd.rounded_rectangle((16, 22, sz + 16, sz + 22), radius=int(sz * 0.22), fill=rgba(INK, 0.16))
    sh = sh.filter(ImageFilter.GaussianBlur(8))
    canvas.paste(sh, (x - 16, y - 16), sh)
    canvas.paste(icon, (x, y), icon)


# ---------------------------------------------------------------------------
# Scene renderers
# ---------------------------------------------------------------------------
def scene_open(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: Assets, t: float, lt: float) -> None:
    # Opening: "Cut the Wire" (Helium's concept)
    cx, cy = W // 2, H // 2 - 20

    if lt < 3.6:
        # Hanging server modal
        snip_p = ease_out_cubic((lt - 2.15) / 0.35)
        fold_p = ease_in_out_cubic((lt - 2.5) / 0.9)
        drop_y = int(ease_in_out_cubic((lt - 2.2) / 0.8) * -280) if lt > 2.2 else 0

        # Upper wire going off frame
        wire_end_y = cy - 120 if lt < 2.2 else cy - 120 + drop_y
        if wire_end_y > 100:
            d.line((cx, 100, cx, wire_end_y), fill=rgba(LINE_UI, 1.0), width=3)
            # Small "SERVER" badge near top
            draw_pill(d, cx - 58, max(112, wire_end_y - 160), "SERVER", HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 14))

        # Snip X mark in heather
        if 2.05 < lt < 2.9:
            sa = 1.0 - clamp((lt - 2.55) / 0.35)
            sr = 22 + snip_p * 20
            sy = cy - 155
            d.line((cx - sr, sy - sr * 0.45, cx + sr, sy + sr * 0.45), fill=rgba(HEATHER, sa), width=5)
            d.line((cx - sr, sy + sr * 0.45, cx + sr, sy - sr * 0.45), fill=rgba(HEATHER, sa), width=5)

        # Modal box folds flat into horizontal hairline
        mw = int(lerp(560, 1280, fold_p))
        mh = int(lerp(180, 4, fold_p))
        mx0, my0 = cx - mw // 2, cy - mh // 2
        if mh > 14:
            shadow_card(canvas, (mx0, my0, mx0 + mw, my0 + mh), radius=20)
            d = ImageDraw.Draw(canvas, "RGBA")
            txt_a = 1.0 - clamp((lt - 2.2) / 0.3)
            d.ellipse((mx0 + 46, cy - 8, mx0 + 62, cy + 8), fill=rgba(HEATHER, txt_a))
            d.text((mx0 + 82, cy - 22), "Connecting to central server...", font=font("demi", 28), fill=rgba(INK, txt_a))
            d.text((mx0 + 82, cy + 16), "Waiting for approval  ·  account required", font=font("mono", 15), fill=rgba(MUTED, txt_a))
        else:
            d.line((mx0, cy, mx0 + mw, cy), fill=rgba(ACCENT, 0.9), width=4)

    else:
        # Hairline blooms into compass arcs & title lockup
        bp = ease_out_cubic((lt - 3.6) / 1.4)
        tp = ease_out_cubic((lt - 3.9) / 0.9)
        sp = ease_out_cubic((lt - 4.7) / 0.7)

        # Subtle horizon rule
        d.line((120, cy + 120, W - 120, cy + 120), fill=rgba(LINE, 0.95), width=2)

        # Compass rings orbiting center
        for r, al in [(180, 0.25), (300, 0.18), (440, 0.12), (590, 0.08)]:
            rr = int(r * (0.4 + 0.6 * bp))
            d.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), outline=rgba(ACCENT, al * bp), width=2)

        # 9 peer icons orbiting gently around the outer ring
        for i, (slug, _) in enumerate(APPS_ORDER):
            ang = -math.pi / 2 + (2 * math.pi * i / len(APPS_ORDER)) + (lt - 3.6) * 0.06
            dist = lerp(40, 440, bp)
            px = int(cx + math.cos(ang) * dist)
            py = int(cy + math.sin(ang) * dist * 0.62)
            d.line((cx, cy, px, py), fill=rgba(LINE, 0.55 * bp), width=2)
            if bp > 0.25:
                dot_c = ACCENT if i == 0 else LINE_UI
                d.ellipse((px - 8, py - 8, px + 8, py + 8), fill=rgba(dot_c, bp))

        # Title card plate (clean sandstone behind text)
        shadow_card(canvas, (cx - 460, cy - 150, cx + 460, cy + 146), radius=28, fill=rgba(SURFACE, 0.96 * tp), outline=rgba(LINE, tp))
        d = ImageDraw.Draw(canvas, "RGBA")
        draw_pill(d, cx - 126, cy - 108, "ZERO-SERVER  ·  BLOOD", STMT_BG, ACCENT, ACCENT, font("mono_bold", 14), alpha=tp)

        title = "x0x Applications"
        tf = font("bold", 84)
        tw = d.textlength(title, font=tf)
        d.text((cx - tw / 2, cy - 52), title, font=tf, fill=rgba(INK, tp))

        sub = "Sovereign desktop software you actually own."
        sf = font("medium", 30)
        sw = d.textlength(sub, font=sf)
        d.text((cx - sw / 2, cy + 52), sub, font=sf, fill=rgba(MUTED, tp))

        # Lower stamp
        stamp = "0 servers   ·   0 relays   ·   9 native apps   ·   ML-DSA-65 verified"
        stf = font("mono_bold", 17)
        stw = d.textlength(stamp, font=stf)
        d.text((cx - stw / 2, cy + 186), stamp, font=stf, fill=rgba(ACCENT, sp))

        cred = "Story shaped with Helium & Fable  ·  Loch & Sandstone folio"
        draw_pill(d, cx - 266, cy + 224, cred, BG, MUTED, LINE, font("mono", 14), pad_x=16, pad_y=6, alpha=sp * 0.95)


def scene_app_store(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: Assets, t: float, lt: float) -> None:
    meta = COPY["app_store"]
    # 3 sub-beats across 13.0 seconds
    sub = 0 if lt < 4.5 else (1 if lt < 8.8 else 2)
    slt = lt if sub == 0 else (lt - 4.5 if sub == 1 else lt - 8.8)
    ent = ease_out_cubic(lt / 0.65)

    # Left column: Lead hero copy
    lx = 104
    draw_pill(d, lx, 148, f"{meta['num']}  ·  {meta['act']}", STMT_BG, ACCENT, ACCENT, font("mono_bold", 14), alpha=ent)
    draw_icon_with_shadow(canvas, assets.icons_lg["app-store"], lx, 206)
    d = ImageDraw.Draw(canvas, "RGBA")
    d.text((lx + 154, 214), meta["title"], font=font("bold", 68), fill=rgba(INK, ent))
    draw_pill(d, lx + 156, 294, meta["status"], HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 13), alpha=ent)

    # Tagline
    d.line((lx, 368, lx + 640, 368), fill=rgba(LINE, ent), width=2)
    for i, ln in enumerate(wrap_text(d, meta["tagline"], font("demi", 34), 630)):
        d.text((lx, 392 + i * 44), ln, font=font("demi", 34), fill=rgba(ACCENT, ent))

    # Active sub-beat caption
    beat_txt = meta["beat_a"] if sub == 0 else (meta["beat_b"] if sub == 1 else meta["beat_c"])
    bp = ease_out_cubic(slt / 0.45)
    for i, ln in enumerate(wrap_text(d, beat_txt, font("reg", 24), 610)):
        d.text((lx, 512 + i * 36), ln, font=font("reg", 24), fill=rgba(MUTED, bp))

    # 3 Pillar tabs showing progression
    pillars = [
        ("1. ONE STORE · AUTO-DISCOVERY", "Ratings, WoT, anyone can run it"),
        ("2. AUTONOMI · ZERO MITM", "Permanent immutable copies"),
        ("3. FAIL-CLOSED SANDBOX", "Zero secret stealing"),
    ]
    py = 696
    for i, (ptitle, psub) in enumerate(pillars):
        active = i == sub
        bx0, by0, bx1, by1 = lx, py + i * 82, lx + 610, py + i * 82 + 68
        shadow_card(
            canvas,
            (bx0, by0, bx1, by1),
            radius=14,
            fill=rgba(SURFACE if active else BG_ALT, 1.0),
            outline=rgba(ACCENT if active else LINE, 1.0),
            outline_w=2 if active else 1,
            shadow_alpha=0.07 if active else 0.02,
            offset_y=5,
        )
        d = ImageDraw.Draw(canvas, "RGBA")
        if active:
            d.rounded_rectangle((bx0 + 10, by0 + 14, bx0 + 17, by1 - 14), radius=3, fill=rgba(ACCENT, 1.0))
        d.text((bx0 + 30, by0 + 12), ptitle, font=font("mono_bold", 15), fill=rgba(ACCENT if active else MUTED, 1.0))
        d.text((bx0 + 30, by0 + 36), psub, font=font("reg", 18), fill=rgba(INK if active else MUTED, 0.9 if active else 0.7))

    # Right column: Animated interactive stage card
    rx0, ry0, rx1, ry1 = 790, 148, 1824, 944
    shadow_card(canvas, (rx0, ry0, rx1, ry1), radius=24, fill=rgba(SURFACE, 1.0), outline=rgba(LINE, 1.0), outline_w=2)
    d = ImageDraw.Draw(canvas, "RGBA")

    if sub == 0:
        # Sub-beat 1: Auto-discovery catalog grid with WoT ratings
        d.text((rx0 + 42, ry0 + 36), "LOCAL CATALOG  ·  AUTO-SYNCED FROM x0x NETWORK", font=font("mono_bold", 16), fill=rgba(ACCENT, 1.0))
        draw_pill(d, rx1 - 246, ry0 + 28, "ANYONE CAN RUN", STMT_BG, ACCENT, ACCENT, font("mono_bold", 13))
        d.line((rx0 + 42, ry0 + 78, rx1 - 42, ry0 + 78), fill=rgba(LINE, 0.9), width=1)

        items = [
            ("constellation", "Constellation", "4.9", "142 peers", "LIVE"),
            ("tight", "Tight", "4.8", "96 peers", "DEMO"),
            ("agent_guild", "Agent Guild", "4.9", "84 peers", "DEMO"),
            ("swarm_studio", "Swarm Studio", "4.7", "61 peers", "DEMO"),
            ("dead_drop_arcade", "Dead-Drop", "4.8", "53 peers", "DEMO"),
            ("mesh_dj", "Mesh DJ", "4.9", "77 peers", "DEMO"),
            ("secret_vault", "Secret Vault", "5.0", "118 peers", "DEMO"),
            ("citizen_press", "Citizen Press", "4.8", "105 peers", "DEMO"),
        ]
        for idx, (slug, name, rating, peers, tag) in enumerate(items):
            appear = ease_out_back((slt - idx * 0.28) / 0.55)
            if appear <= 0.01:
                continue
            col = idx % 2
            row = idx // 2
            cw, ch = 460, 134
            cx0 = rx0 + 42 + col * (cw + 28)
            cy0 = ry0 + 104 + row * (ch + 24) + int((1.0 - min(1.0, appear)) * 28)
            d.rounded_rectangle((cx0, cy0, cx0 + cw, cy0 + ch), radius=16, fill=rgba(BG, min(1.0, appear)), outline=rgba(LINE, min(1.0, appear)), width=1)
            if appear > 0.3:
                icon = assets.icons_sm[slug]
                canvas.paste(icon, (cx0 + 20, cy0 + 23), icon)
                d = ImageDraw.Draw(canvas, "RGBA")
                d.text((cx0 + 126, cy0 + 22), name, font=font("bold", 25), fill=rgba(INK, min(1.0, appear)))
                d.text((cx0 + 126, cy0 + 58), f"★ {rating}  ·  {peers}", font=font("mono_bold", 15), fill=rgba(GOLD, min(1.0, appear)))
                d.text((cx0 + 126, cy0 + 86), "ML-DSA-65 ✓   WoT Verified", font=font("mono", 13), fill=rgba(GREEN, min(1.0, appear)))
                draw_pill(d, cx0 + cw - 92, cy0 + 20, tag, STMT_BG if tag == "LIVE" else BG_ALT, ACCENT if tag == "LIVE" else MUTED, None, font("mono_bold", 12), pad_x=10, pad_y=5, alpha=min(1.0, appear))

        # Auto-appear toast banner
        if slt > 2.2:
            ta = ease_out_cubic((slt - 2.2) / 0.45)
            d.rounded_rectangle((rx0 + 42, ry1 - 78, rx1 - 42, ry1 - 26), radius=12, fill=rgba(STMT_BG, ta), outline=rgba(ACCENT, ta), width=1)
            d.text((rx0 + 68, ry1 - 63), "+ New app announced on x0x gossip  →  appeared automatically in your local store", font=font("mono_bold", 15), fill=rgba(ACCENT, ta))

    elif sub == 1:
        # Sub-beat 2: Autonomi Immutable Storage + Tamper/MITM Bounce!
        d.text((rx0 + 42, ry0 + 36), "AUTONOMI STORE  ·  IMMUTABLE COPY & ZERO MITM", font=font("mono_bold", 16), fill=rgba(ACCENT, 1.0))
        d.line((rx0 + 42, ry0 + 78, rx1 - 42, ry0 + 78), fill=rgba(LINE, 0.9), width=1)

        mid_y = ry0 + 320
        # Left box: Autonomi Permanent Chunk
        bx0, by0, bx1, by1 = rx0 + 60, mid_y - 120, rx0 + 360, mid_y + 120
        shadow_card(canvas, (bx0, by0, bx1, by1), radius=20, fill=rgba(STMT_BG, 1.0), outline=rgba(ACCENT, 1.0), outline_w=2)
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((bx0 + 30, by0 + 34), "AUTONOMI", font=font("mono_bold", 18), fill=rgba(ACCENT, 1.0))
        d.text((bx0 + 30, by0 + 66), "Permanent\nImmutable\nArchive", font=font("bold", 28), fill=rgba(INK, 1.0))
        d.text((bx0 + 30, by1 - 44), "sha256: 9f4a…c21e", font=font("mono", 14), fill=rgba(MUTED, 1.0))

        # Right box: Local App Store Verified
        lx0, ly0, lx1, ly1 = rx1 - 360, mid_y - 120, rx1 - 60, mid_y + 120
        shadow_card(canvas, (lx0, ly0, lx1, ly1), radius=20, fill=rgba(SURFACE, 1.0), outline=rgba(GREEN, 1.0), outline_w=3)
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((lx0 + 30, ly0 + 34), "LOCAL STORE", font=font("mono_bold", 18), fill=rgba(GREEN, 1.0))
        d.text((lx0 + 30, ly0 + 66), "ML-DSA-65\nSignature\nVerified", font=font("bold", 28), fill=rgba(INK, 1.0))
        # Crisp vector checkmark badge
        ck_x, ck_y = lx1 - 74, ly0 + 44
        d.ellipse((ck_x - 20, ck_y - 20, ck_x + 20, ck_y + 20), fill=rgba(GREEN, 1.0))
        d.line((ck_x - 9, ck_y + 1, ck_x - 2, ck_y + 8, ck_x + 10, ck_y - 7), fill=rgba(SURFACE, 1.0), width=4, joint="curve")
        d.text((lx0 + 30, ly1 - 44), "Exact hash match", font=font("mono", 14), fill=rgba(GREEN, 1.0))

        # Clean teal packet gliding across
        p_t = clamp(slt / 1.8)
        d.line((bx1, mid_y, lx0, mid_y), fill=rgba(ACCENT, 0.55), width=4)
        pkt_x = int(lerp(bx1 + 20, lx0 - 20, ease_in_out_cubic((slt * 0.65) % 1.0)))
        d.rounded_rectangle((pkt_x - 36, mid_y - 20, pkt_x + 36, mid_y + 20), radius=10, fill=rgba(ACCENT, 1.0))
        d.text((pkt_x - 22, mid_y - 9), "BYTES", font=font("mono_bold", 12), fill=rgba(SURFACE, 1.0))

        # Tamper / MITM attack bouncing off a heather shield!
        shield_x = int((bx1 + lx0) * 0.5)
        att_y = ry0 + 575
        d.line((shield_x, ry0 + 470, shield_x, ry0 + 680), fill=rgba(HEATHER, 0.9), width=5)
        draw_pill(d, shield_x - 95, ry0 + 455, "NO MITM SHIELD", HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 13))

        # Attacker packet comes in from left, hits shield at slt=1.6, bounces back!
        if slt < 1.65:
            ax = int(lerp(rx0 + 90, shield_x - 42, ease_in_out_cubic(slt / 1.65)))
            flash = 0.0
        else:
            bounce = ease_out_cubic(clamp((slt - 1.65) / 1.1))
            ax = int(lerp(shield_x - 42, rx0 + 130, bounce))
            flash = 1.0 - bounce
        d.rounded_rectangle((ax - 76, att_y - 30, ax + 76, att_y + 30), radius=12, fill=rgba(HEATHER, 1.0))
        d.text((ax - 58, att_y - 10), "TAMPERED !", font=font("mono_bold", 14), fill=rgba(SURFACE, 1.0))

        if flash > 0.05:
            d.ellipse((shield_x - 36 - flash * 30, att_y - 36 - flash * 30, shield_x + 36 + flash * 30, att_y + 36 + flash * 30), outline=rgba(HEATHER, flash), width=4)

        draw_pill(d, shield_x + 28, att_y - 20, "REFUSED  ·  HASH MISMATCH", HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 15))
        d.text((rx0 + 42, ry1 - 68), "Immutable content-addressed copies mean nobody can swap your app in transit.", font=font("reg", 22), fill=rgba(MUTED, 1.0))

    else:
        # Sub-beat 3: Fail-closed OS Sandbox Isolation
        d.text((rx0 + 42, ry0 + 36), "OS SANDBOX ISOLATION  ·  ZERO SECRET STEALING", font=font("mono_bold", 16), fill=rgba(ACCENT, 1.0))
        d.line((rx0 + 42, ry0 + 78, rx1 - 42, ry0 + 78), fill=rgba(LINE, 0.9), width=1)

        # Double-walled sandbox frame
        sx0, sy0, sx1, sy1 = rx0 + 74, ry0 + 130, rx0 + 570, ry0 + 600
        d.rounded_rectangle((sx0 - 14, sy0 - 14, sx1 + 14, sy1 + 14), radius=26, outline=rgba(ACCENT, 0.45), width=2)
        shadow_card(canvas, (sx0, sy0, sx1, sy1), radius=20, fill=rgba(STMT_BG, 0.55), outline=rgba(ACCENT, 1.0), outline_w=3)
        d = ImageDraw.Draw(canvas, "RGBA")
        draw_pill(d, sx0 + 24, sy0 + 22, "ISOLATED SANDBOX", ACCENT, SURFACE, None, font("mono_bold", 13))

        # App inside sandbox
        icon = assets.icons_lg["dead_drop_arcade"]
        canvas.paste(icon, (sx0 + 184, sy0 + 120), icon)
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((sx0 + 136, sy0 + 266), "Third-Party App", font=font("bold", 26), fill=rgba(INK, 1.0))
        d.text((sx0 + 100, sy0 + 312), "Seatbelt  ·  bwrap  ·  AppContainer", font=font("mono", 14), fill=rgba(MUTED, 1.0))
        d.text((sx0 + 136, sy0 + 340), "+ isolated wasm-web host", font=font("mono", 14), fill=rgba(ACCENT, 1.0))
        draw_pill(d, sx0 + 148, sy0 + 388, "FAIL-CLOSED", SURFACE, ACCENT, ACCENT, font("mono_bold", 13))

        # Protected Host Secrets column on right
        kx0, ky0, kx1, ky1 = rx1 - 370, ry0 + 150, rx1 - 60, ry0 + 580
        shadow_card(canvas, (kx0, ky0, kx1, ky1), radius=20, fill=rgba(SURFACE, 1.0), outline=rgba(HEATHER, 0.85), outline_w=2)
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((kx0 + 28, ky0 + 26), "HOST SECRETS", font=font("mono_bold", 16), fill=rgba(HEATHER, 1.0))
        secrets = ["~/.x0x/agent.key", "~/.x0x/user.key", "~/.x0x/api-token", "~/.ssh/id_ed25519", "Browser cookies"]
        for i, sname in enumerate(secrets):
            ry = ky0 + 78 + i * 64
            d.rounded_rectangle((kx0 + 24, ry, kx1 - 24, ry + 48), radius=10, fill=rgba(BG, 1.0), outline=rgba(LINE, 1.0), width=1)
            d.text((kx0 + 40, ry + 14), sname, font=font("mono", 14), fill=rgba(INK, 1.0))

            # Red blocked line from sandbox edge to secret
            p_hit = ease_out_cubic(clamp((slt - 0.3 - i * 0.22) / 0.5))
            if p_hit > 0.05:
                ex = int(lerp(sx1 + 14, kx0 - 12, min(0.75, p_hit)))
                d.line((sx1 + 14, ry + 24, ex, ry + 24), fill=rgba(HEATHER, 0.75), width=2)
                if p_hit >= 0.7:
                    d.line((ex - 7, ry + 17, ex + 7, ry + 31), fill=rgba(HEATHER, 1.0), width=3)
                    d.line((ex - 7, ry + 31, ex + 7, ry + 17), fill=rgba(HEATHER, 1.0), width=3)

        draw_pill(d, sx0 + 90, ry1 - 126, "READ DENIED  ·  NO SECRETS, NO ARBITRARY FILES", HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 15))
        d.text((rx0 + 42, ry1 - 68), "Run community apps safely: zero access to daemon tokens or private keys.", font=font("reg", 22), fill=rgba(MUTED, 1.0))


def draw_app_diagram(canvas: Image.Image, d: ImageDraw.ImageDraw, slug: str, box: tuple[int, int, int, int], lt: float, t: float) -> None:
    x0, y0, x1, y1 = box
    shadow_card(canvas, box, radius=18, fill=rgba(SURFACE, 1.0), outline=rgba(LINE, 1.0), outline_w=1, shadow_alpha=0.05, offset_y=6)
    d = ImageDraw.Draw(canvas, "RGBA")
    cx, cy = (x0 + x1) // 2, (y0 + y1) // 2

    if slug == "constellation":
        # Animated loch pulse radar rings + node legend
        for r in [36, 70, 104]:
            d.ellipse((x0 + 130 - r, cy - r, x0 + 130 + r, cy + r), outline=rgba(ACCENT, 0.25), width=1)
        pr = 18 + ((lt * 52) % 92)
        pa = 1.0 - (pr - 18) / 92
        d.ellipse((x0 + 130 - pr, cy - pr, x0 + 130 + pr, cy + pr), outline=rgba(ACCENT, pa * 0.9), width=2)
        d.ellipse((x0 + 130 - 9, cy - 9, x0 + 130 + 9, cy + 9), fill=rgba(ACCENT, 1.0))
        nodes = [(-48, -42, GOLD), (62, -28, BLUE), (42, 54, GOLD), (-60, 38, RED), (12, -72, GREEN)]
        for dx, dy, col in nodes:
            nx, ny = x0 + 130 + dx, cy + dy
            d.line((x0 + 130, cy, nx, ny), fill=rgba(LINE, 0.9), width=2)
            d.ellipse((nx - 7, ny - 7, nx + 7, ny + 7), fill=rgba(col, 1.0))
        d.text((x0 + 280, y0 + 36), "LIVE PEER SIGNAL", font=font("mono_bold", 15), fill=rgba(ACCENT, 1.0))
        d.text((x0 + 280, y0 + 70), "Gold  — Trusted owner\nBlue  — Known peer\nRed   — Blocked\nRing  — Enrolled fleet", font=font("mono", 16), fill=rgba(INK, 0.9))

    elif slug == "tight":
        # Tight vs Slack visual contrast + dual cursors (Human + AI harness)
        d.text((x0 + 34, y0 + 22), "NOT SLACK  ·  NATIVE BLOOD (<10 MB) VS ELECTRON (270+ MB)", font=font("mono_bold", 13), fill=rgba(ACCENT, 1.0))
        d.rounded_rectangle((x0 + 34, y0 + 54, x0 + 336, y0 + 130), radius=10, fill=rgba(HEATHER_BG, 0.65), outline=rgba(HEATHER, 0.65), width=1)
        d.text((x0 + 52, y0 + 66), "OLD: SLACK", font=font("mono_bold", 13), fill=rgba(HEATHER, 1.0))
        d.text((x0 + 52, y0 + 90), "270 MB · central cloud · rent", font=font("mono", 13), fill=rgba(MUTED, 1.0))

        d.rounded_rectangle((x0 + 356, y0 + 54, x1 - 34, y0 + 130), radius=10, fill=rgba(STMT_BG, 0.9), outline=rgba(ACCENT, 0.9), width=2)
        d.text((x0 + 374, y0 + 66), "NEW: TIGHT (x0x + BLOOD)", font=font("mono_bold", 13), fill=rgba(ACCENT, 1.0))
        d.text((x0 + 374, y0 + 90), "<10 MB · MLS · 0 servers · CRDT", font=font("mono", 13), fill=rgba(INK, 1.0))

        p = ease_in_out_cubic(clamp(lt / 2.2))
        hx = int(lerp(x0 + 34, x0 + 160, p))
        ax = int(lerp(x0 + 520, x0 + 330, p))
        draw_pill(d, hx, y0 + 154, "HUMAN PEER", ACCENT, SURFACE, None, font("mono_bold", 12), pad_x=12, pad_y=6)
        draw_pill(d, ax, y0 + 154, "AI HARNESS PEER", HEATHER, SURFACE, None, font("mono_bold", 12), pad_x=12, pad_y=6)
        draw_pill(d, x1 - 300, y0 + 154, "DM-ONLY ONBOARDING ✓", BG_ALT, GREEN, GREEN, font("mono_bold", 12), pad_x=12, pad_y=6)

    elif slug == "agent_guild":
        # Semicircular arc of agent pips passing a teal baton
        d.text((x0 + 34, y0 + 24), "MISSION CONTROL  ·  BATON HANDOFF", font=font("mono_bold", 14), fill=rgba(ACCENT, 1.0))
        roles = ["PLAN", "CODE", "AUDIT", "TEST", "SHIP"]
        acx, acy, ar = cx, y1 - 34, 150
        d.arc((acx - ar, acy - ar, acx + ar, acy + ar), start=190, end=350, fill=rgba(LINE, 1.0), width=2)
        active_i = int(lt * 1.4) % len(roles)
        for i, rl in enumerate(roles):
            ang = math.radians(200 + i * 35)
            px = int(acx + math.cos(ang) * ar)
            py = int(acy + math.sin(ang) * ar)
            is_act = i == active_i
            r_pip = 18 if is_act else 12
            d.ellipse((px - r_pip, py - r_pip, px + r_pip, py + r_pip), fill=rgba(ACCENT if is_act else BG_ALT, 1.0), outline=rgba(ACCENT if is_act else LINE_UI, 1.0), width=2)
            tw = d.textlength(rl, font=font("mono_bold", 12))
            d.text((px - tw / 2, py - 38), rl, font=font("mono_bold", 12), fill=rgba(ACCENT if is_act else MUTED, 1.0))

    elif slug == "swarm_studio":
        # Vector boxes + A10 storm control gauge (32 KiB / 400 ms)
        d.text((x0 + 34, y0 + 24), "VECTOR SYNC  ·  A10 STORM BOUNDS", font=font("mono_bold", 14), fill=rgba(ACCENT, 1.0))
        # Sketch boxes
        d.rounded_rectangle((x0 + 44, y0 + 70, x0 + 200, y0 + 130), radius=10, fill=rgba(STMT_BG, 1.0), outline=rgba(ACCENT, 1.0), width=2)
        d.text((x0 + 74, y0 + 90), "Agent A", font=font("mono_bold", 15), fill=rgba(INK, 1.0))
        d.line((x0 + 200, y0 + 100, x0 + 290, y0 + 100), fill=rgba(ACCENT, 1.0), width=3)
        d.rounded_rectangle((x0 + 290, y0 + 70, x0 + 446, y0 + 130), radius=10, fill=rgba(BG, 1.0), outline=rgba(ACCENT, 1.0), width=2)
        d.text((x0 + 322, y0 + 90), "Mesh CRDT", font=font("mono_bold", 15), fill=rgba(INK, 1.0))
        # 32 KiB cap bar
        frac = 0.25 + 0.55 * (0.5 + 0.5 * math.sin(lt * 2.1))
        d.text((x0 + 44, y0 + 158), "ELEMENT CAP: 32 KiB", font=font("mono", 13), fill=rgba(MUTED, 1.0))
        d.rounded_rectangle((x0 + 44, y0 + 180, x1 - 44, y0 + 196), radius=8, fill=rgba(BG_ALT, 1.0), outline=rgba(LINE, 1.0), width=1)
        d.rounded_rectangle((x0 + 44, y0 + 180, int(x0 + 44 + (x1 - x0 - 88) * frac), y0 + 196), radius=8, fill=rgba(ACCENT, 1.0))
        draw_pill(d, x1 - 210, y0 + 22, "400 ms DEBOUNCE", BG_ALT, MUTED, LINE, font("mono_bold", 12), pad_x=12, pad_y=5)

    elif slug == "dead_drop_arcade":
        # Mini chessboard with move-proof hash trail
        bsz = 42
        ox, oy = x0 + 44, y0 + 34
        for r in range(4):
            for c in range(4):
                col = BG_ALT if (r + c) % 2 else SURFACE
                d.rectangle((ox + c * bsz, oy + r * bsz, ox + (c + 1) * bsz, oy + (r + 1) * bsz), fill=rgba(col, 1.0), outline=rgba(LINE, 1.0))
        step = ease_in_out_cubic(clamp(lt / 1.8))
        kx = int(lerp(ox + bsz * 0.5, ox + bsz * 2.5, step))
        ky = int(lerp(oy + bsz * 2.5, oy + bsz * 1.5, step))
        d.ellipse((kx - 14, ky - 14, kx + 14, ky + 14), fill=rgba(INK, 1.0))
        d.text((kx - 7, ky - 10), "N", font=font("mono_bold", 16), fill=rgba(SURFACE, 1.0))
        d.text((ox + 210, y0 + 44), "SIGNED MOVE ENVELOPE", font=font("mono_bold", 15), fill=rgba(ACCENT, 1.0))
        d.text((ox + 210, y0 + 82), "1. W  e2 → e4", font=font("mono_bold", 22), fill=rgba(INK, 1.0))
        d.text((ox + 210, y0 + 118), "sig: mldsa65:8b4f…d02a", font=font("mono", 15), fill=rgba(MUTED, 1.0))
        draw_pill(d, ox + 210, y0 + 150, "MOVE PROOF VERIFIED", STMT_BG, GREEN, GREEN, font("mono_bold", 13))

    elif slug == "mesh_dj":
        # Reactive 28-bar waveform synced to soundtrack beat!
        d.text((x0 + 34, y0 + 24), "SYNCED LISTENING ROOM  ·  CRDT VOTE QUEUE", font=font("mono_bold", 14), fill=rgba(ACCENT, 1.0))
        bp = beat_pulse(t, decay=5.5)
        nb = 28
        bw = 14
        gap = 8
        total_w = nb * bw + (nb - 1) * gap
        sx = x0 + 44
        base_y = y0 + 178
        for i in range(nb):
            wave_v = 0.25 + 0.75 * abs(math.sin(t * 5.2 + i * 0.42)) * (0.55 + 0.45 * bp)
            bh = int(18 + wave_v * 92)
            col = HEATHER if i in (8, 9, 19) else ACCENT
            d.rounded_rectangle((sx + i * (bw + gap), base_y - bh, sx + i * (bw + gap) + bw, base_y), radius=5, fill=rgba(col, 0.92))
        # Upvote badge sliding
        up_p = ease_out_cubic(clamp((lt - 0.8) / 0.8))
        draw_pill(d, x1 - 210, int(lerp(y0 + 128, y0 + 78, up_p)), "+1 UPVOTE  ↑", HEATHER_BG, HEATHER, HEATHER, font("mono_bold", 13))

    elif slug == "secret_vault":
        # Concentric MLS rings + envelope
        vcx, vcy = x0 + 135, cy
        for r in [84, 62, 40]:
            d.ellipse((vcx - r, vcy - r, vcx + r, vcy + r), outline=rgba(ACCENT, 0.45 + (84 - r) * 0.008), width=3)
        d.rounded_rectangle((vcx - 24, vcy - 16, vcx + 24, vcy + 16), radius=5, fill=rgba(ACCENT, 1.0))
        d.line((vcx - 22, vcy - 14, vcx, vcy + 2), fill=rgba(SURFACE, 1.0), width=2)
        d.line((vcx + 22, vcy - 14, vcx, vcy + 2), fill=rgba(SURFACE, 1.0), width=2)
        d.text((x0 + 265, y0 + 38), "MLS END-TO-END ENCRYPTED", font=font("mono_bold", 15), fill=rgba(ACCENT, 1.0))
        d.text((x0 + 265, y0 + 74), "Studio Mac  ·  Trusted ✓\nTravel Air  ·  Trusted ✓\nOld Phone   ·  Revoked", font=font("mono", 16), fill=rgba(INK, 0.9))
        draw_pill(d, x0 + 265, y0 + 160, "AUTONOMI TIME CAPSULE", STMT_BG, ACCENT, ACCENT, font("mono_bold", 12))

    elif slug == "citizen_press":
        # Letterpress card + neutral provenance collapse
        d.rounded_rectangle((x0 + 34, y0 + 28, x1 - 34, y0 + 110), radius=12, fill=rgba(BG, 1.0), outline=rgba(ACCENT, 0.8), width=1)
        d.text((x0 + 54, y0 + 42), "Elena Vance  ·  v2", font=font("bold", 20), fill=rgba(INK, 1.0))
        draw_pill(d, x1 - 290, y0 + 40, "VERIFIED · ML-DSA-65", STMT_BG, GREEN, GREEN, font("mono_bold", 12), pad_x=10, pad_y=4)
        d.text((x0 + 54, y0 + 74), "Autonomi pinned  ·  tamper-evident dispatch", font=font("mono", 14), fill=rgba(MUTED, 1.0))

        d.rounded_rectangle((x0 + 34, y0 + 126, x1 - 34, y0 + 198), radius=12, fill=rgba(HEATHER_BG, 0.65), outline=rgba(HEATHER, 0.65), width=1)
        d.text((x0 + 54, y0 + 140), "Unknown writer", font=font("bold", 20), fill=rgba(HEATHER, 1.0))
        d.text((x0 + 54, y0 + 168), "Unverified / Unsigned / Invalid collapse identically", font=font("mono", 13), fill=rgba(MUTED, 1.0))


def scene_app_chapter(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: Assets, slug: str, t: float, lt: float) -> None:
    meta = COPY[slug]
    ent = ease_out_cubic(lt / 0.55)
    slide = int((1.0 - ent) * 28)

    # Left column: Copy & identity
    lx = 104
    draw_pill(d, lx, 152 + slide, f"{meta['num']}  ·  {meta['act']}", STMT_BG, ACCENT, ACCENT, font("mono_bold", 14), alpha=ent)
    draw_icon_with_shadow(canvas, assets.icons_lg[slug], lx, 214 + slide)
    d = ImageDraw.Draw(canvas, "RGBA")
    d.text((lx + 154, 224 + slide), meta["title"], font=font("bold", 62), fill=rgba(INK, ent))
    is_live = meta["status"] == "LIVE TODAY"
    draw_pill(d, lx + 156, 302 + slide, meta["status"], STMT_BG if is_live else BG_ALT, GREEN if is_live else MUTED, GREEN if is_live else LINE, font("mono_bold", 13), alpha=ent)

    d.line((lx, 382 + slide, lx + 680, 382 + slide), fill=rgba(LINE, ent), width=2)
    for i, ln in enumerate(wrap_text(d, meta["tagline"], font("demi", 36), 660)):
        d.text((lx, 412 + slide + i * 48), ln, font=font("demi", 36), fill=rgba(ACCENT, ent))

    for i, ln in enumerate(wrap_text(d, meta["body"], font("reg", 22), 650)):
        d.text((lx, 520 + slide + i * 32), ln, font=font("reg", 22), fill=rgba(MUTED, ent))

    # Dual architectural callout box (Decentralised Edge + App & Community Take)
    cy_card = 674 + slide
    shadow_card(canvas, (lx, cy_card, lx + 668, cy_card + 138), radius=14, fill=rgba(SURFACE, 1.0), outline=rgba(LINE, 1.0), outline_w=1, shadow_alpha=0.04, offset_y=4)
    d = ImageDraw.Draw(canvas, "RGBA")
    d.rounded_rectangle((lx + 12, cy_card + 16, lx + 17, cy_card + 62), radius=2, fill=rgba(ACCENT, 1.0))
    d.text((lx + 30, cy_card + 14), "WHY DECENTRALISED", font=font("mono_bold", 12), fill=rgba(ACCENT, 1.0))
    d.text((lx + 30, cy_card + 34), wrap_text(d, meta["edge"], font("reg", 17), 618)[0], font=font("reg", 17), fill=rgba(INK, 0.95))
    d.line((lx + 30, cy_card + 69, lx + 644, cy_card + 69), fill=rgba(LINE, 0.8), width=1)
    d.rounded_rectangle((lx + 12, cy_card + 80, lx + 17, cy_card + 124), radius=2, fill=rgba(HEATHER, 1.0))
    d.text((lx + 30, cy_card + 78), "APP & COMMUNITY TAKE", font=font("mono_bold", 12), fill=rgba(HEATHER, 1.0))
    d.text((lx + 30, cy_card + 98), wrap_text(d, meta["take"], font("reg", 17), 618)[0], font=font("reg", 17), fill=rgba(INK, 0.95))

    # Pills row
    px = lx
    py = 836 + slide
    for ptxt in meta["pills"]:
        w = draw_pill(d, px, py, ptxt, SURFACE, INK, LINE, font("mono_bold", 14), pad_x=15, pad_y=8, alpha=ent)
        px += w + 10

    # Right column: Real artwork folio + live animated schematic diagram
    rx0, ry0, rx1, ry1 = 830, 152 + slide, 1824, 672 + slide
    shadow_card(canvas, (rx0, ry0, rx1, ry1), radius=24, fill=rgba(SURFACE, 1.0), outline=rgba(LINE, 1.0), outline_w=2)
    shot = assets.constellation_shot if slug == "constellation" else assets.headers[slug]
    zoom = 1.0 + 0.06 * ease_in_out_cubic(clamp(lt / 5.0))
    paste_image_cover(canvas, shot, (rx0 + 14, ry0 + 14, rx1 - 14, ry1 - 14), radius=16, zoom=zoom, pan_x=lerp(-0.2, 0.2, lt / 5.0))
    d = ImageDraw.Draw(canvas, "RGBA")
    draw_pill(d, rx0 + 30, ry0 + 30, "NATIVE BLOOD UI" if slug == "constellation" else "APP FOLIO ARTWORK", INK, SURFACE, None, font("mono_bold", 12), alpha=0.88)

    # Bottom-right animated diagram card
    draw_app_diagram(canvas, d, slug, (830, 704 + slide, 1824, 944 + slide), lt, t)


def scene_close(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: Assets, t: float, lt: float) -> None:
    # Closing: Serene 3x3 folio grid + "x0x — software you actually own."
    p = ease_out_cubic(lt / 0.9)
    tp = ease_out_cubic((lt - 0.7) / 0.8)

    gw, gh = 336, 118
    gap_x, gap_y = 32, 26
    total_w = 3 * gw + 2 * gap_x
    sx0 = (W - total_w) // 2
    sy0 = 210

    # Continuous sandstone hairline pulse across grid centers
    for r in range(3):
        yy = sy0 + r * (gh + gap_y) + gh // 2
        d.line((sx0 + 60, yy, sx0 + total_w - 60, yy), fill=rgba(LINE, 0.9 * p), width=2)
    for c in range(3):
        xx = sx0 + c * (gw + gap_x) + gw // 2
        d.line((xx, sy0 + 40, xx, sy0 + 3 * gh + 2 * gap_y - 40), fill=rgba(LINE, 0.9 * p), width=2)

    for idx, (slug, name) in enumerate(APPS_ORDER):
        r, c = idx // 3, idx % 3
        bx0 = sx0 + c * (gw + gap_x)
        by0 = sy0 + r * (gh + gap_y)
        ep = ease_out_back((lt - idx * 0.08) / 0.55)
        if ep <= 0.01:
            continue
        dy = int((1.0 - min(1.0, ep)) * 24)
        shadow_card(canvas, (bx0, by0 + dy, bx0 + gw, by0 + gh + dy), radius=18, fill=rgba(SURFACE, min(1.0, ep)), outline=rgba(LINE, min(1.0, ep)), outline_w=1, shadow_alpha=0.06, offset_y=6)
        canvas.paste(assets.icons_xs[slug], (bx0 + 22, by0 + 27 + dy), assets.icons_xs[slug])
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((bx0 + 102, by0 + 32 + dy), name, font=font("bold", 21), fill=rgba(INK, min(1.0, ep)))
        d.text((bx0 + 102, by0 + 64 + dy), "ML-DSA-65 ✓", font=font("mono_bold", 13), fill=rgba(GREEN, min(1.0, ep)))

    # Main closing statement
    stmt = "x0x — software you actually own."
    sf = font("bold", 64)
    sw = d.textlength(stmt, font=sf)
    d.text((W / 2 - sw / 2, 686), stmt, font=sf, fill=rgba(INK, tp))

    sub = "Constellation live  ·  App Store pre-alpha  ·  7 showcase apps moving to live on x0x v0.69"
    subf = font("mono", 18)
    subw = d.textlength(sub, font=subf)
    d.text((W / 2 - subw / 2, 782), sub, font=subf, fill=rgba(MUTED, tp))

    draw_pill(d, W // 2 - 224, 838, "NO SERVERS  ·  NO GATEKEEPERS  ·  NO MITM", STMT_BG, ACCENT, ACCENT, font("mono_bold", 15), alpha=tp)

    cred = "github.com/saorsa-labs/x0x-applications  ·  Inspired by anomalyco/bloodshot  ·  Helium & Fable"
    cf = font("mono", 14)
    cw = d.textlength(cred, font=cf)
    d.text((W / 2 - cw / 2, 906), cred, font=cf, fill=rgba(MUTED, tp * 0.8))


# ---------------------------------------------------------------------------
# Master frame dispatcher
# ---------------------------------------------------------------------------
def render_frame(assets: Assets, t: float) -> Image.Image:
    canvas = assets.bg.copy()
    d = ImageDraw.Draw(canvas, "RGBA")

    scene_idx = 0
    sname, t0, t1 = SCENES[0]
    for i, (nm, a, b) in enumerate(SCENES):
        if a <= t < b or (i == len(SCENES) - 1 and t >= a):
            scene_idx = i
            sname, t0, t1 = nm, a, b
            break
    lt = t - t0
    dur = t1 - t0

    if sname == "open":
        scene_open(canvas, d, assets, t, lt)
    elif sname == "app_store":
        scene_app_store(canvas, d, assets, t, lt)
    elif sname == "close":
        scene_close(canvas, d, assets, t, lt)
    else:
        scene_app_chapter(canvas, d, assets, sname, t, lt)

    d = ImageDraw.Draw(canvas, "RGBA")
    draw_chrome(d, t, sname.upper().replace("_", " "), scene_idx)

    # Gentle paper cross-fade at scene edges (0.22s)
    fade = 0.0
    if sname != "open" and lt < 0.18:
        fade = 1.0 - lt / 0.18
    elif sname != "close" and (dur - lt) < 0.18:
        fade = 1.0 - (dur - lt) / 0.18
    if fade > 0.01:
        veil = Image.new("RGB", (W, H), BG)
        canvas = Image.blend(canvas, veil, clamp(fade * 0.72))

    return canvas


# ---------------------------------------------------------------------------
# Synthesized Loch & Sandstone stereo soundtrack (48 kHz)
# ---------------------------------------------------------------------------
def synth_soundtrack(out_wav: Path) -> None:
    sr = 48000
    n = int(DURATION * sr)
    tt = np.arange(n, dtype=np.float64) / sr
    left = np.zeros(n, dtype=np.float64)
    right = np.zeros(n, dtype=np.float64)

    # Warm Scottish fifths chord progression (D major9 -> G maj7 -> Bm7 -> A sus4)
    chords = [
        [146.83, 220.00, 293.66, 329.63, 440.00],  # D5/9
        [196.00, 246.94, 293.66, 369.99],          # Gmaj7
        [123.47, 185.00, 220.00, 293.66],          # Bm7
        [110.00, 164.81, 220.00, 293.66],          # Asus4
    ]
    bar_s = 4.0
    for b in range(int(DURATION / bar_s) + 1):
        t0 = b * bar_s
        i0 = int(t0 * sr)
        i1 = min(n, int((t0 + bar_s + 0.8) * sr))
        if i0 >= n:
            break
        lt = tt[i0:i1] - t0
        env = np.clip(lt / 0.65, 0, 1) * np.exp(-lt / 3.8)
        chord = chords[b % len(chords)]
        for k, freq in enumerate(chord):
            pan = 0.35 + 0.3 * (k / max(1, len(chord) - 1))
            tone = (np.sin(2 * np.pi * freq * lt) + 0.18 * np.sin(2 * np.pi * freq * 2 * lt)) * env * 0.045
            left[i0:i1] += tone * (1.0 - pan)
            right[i0:i1] += tone * pan

    def add_tone(t0: float, freq: float, dur: float, amp: float, pan: float = 0.5, decay: float = 4.5) -> None:
        i0 = int(t0 * sr)
        i1 = min(n, int((t0 + dur) * sr))
        if i0 < 0 or i0 >= n or i1 <= i0:
            return
        lt = tt[i0:i1] - t0
        w = np.sin(2 * np.pi * freq * lt) * np.exp(-lt * decay) * amp
        left[i0:i1] += w * (1.0 - pan)
        right[i0:i1] += w * pan

    # Subtle wire snip at 2.15s
    add_tone(2.15, 190.0, 0.35, 0.22, 0.5, decay=16.0)
    add_tone(2.17, 1320.0, 0.18, 0.08, 0.5, decay=24.0)

    # Opening bloom chime at 3.6s
    for k, f in enumerate([293.66, 440.0, 587.33, 659.25]):
        add_tone(3.6 + k * 0.08, f, 2.2, 0.09, 0.3 + k * 0.13, decay=2.8)

    # Scene transition letterpress ticks
    for _, t0, _ in SCENES[1:]:
        add_tone(t0, 620.0, 0.09, 0.07, 0.5, decay=42.0)
        add_tone(t0 + 0.03, 880.0, 0.45, 0.055, 0.52, decay=6.5)

    # Tamper bounce muted thud inside App Store sub-beat 2 (~13.65s)
    add_tone(13.65, 118.0, 0.4, 0.24, 0.45, decay=10.0)
    add_tone(13.65, 220.0, 0.18, 0.10, 0.55, decay=18.0)

    # Sandbox denial gentle double-tap (~16.8s)
    add_tone(16.8, 165.0, 0.2, 0.14, 0.5, decay=15.0)
    add_tone(17.0, 146.8, 0.25, 0.14, 0.5, decay=14.0)

    # Rhythmic pulse during Mesh DJ (50.5 -> 56.0) synced to 120 BPM
    bt = 50.5
    while bt < 56.0:
        add_tone(bt, 98.0, 0.28, 0.18, 0.5, decay=11.0)
        add_tone(bt + 0.25, 587.33, 0.10, 0.04, 0.6, decay=28.0)
        bt += BEAT

    # Closing resolution chord (67.0s)
    for k, f in enumerate([146.83, 293.66, 440.0, 587.33, 739.99]):
        add_tone(67.0 + k * 0.09, f, 5.2, 0.085, 0.25 + k * 0.12, decay=1.1)

    # Gentle fade in / fade out
    fi = int(0.8 * sr)
    fo = int(2.0 * sr)
    left[:fi] *= np.linspace(0, 1, fi)
    right[:fi] *= np.linspace(0, 1, fi)
    left[-fo:] *= np.linspace(1, 0, fo)
    right[-fo:] *= np.linspace(1, 0, fo)

    peak = max(1e-6, float(max(np.max(np.abs(left)), np.max(np.abs(right)))))
    gain = 0.72 / peak
    stereo = np.stack([left * gain, right * gain], axis=1)
    pcm = np.clip(stereo * 32767.0, -32767, 32767).astype(np.int16)

    with wave.open(str(out_wav), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())


# ---------------------------------------------------------------------------
# Entrypoint
# ---------------------------------------------------------------------------
def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stills", action="store_true")
    ap.add_argument("--render", action="store_true")
    args = ap.parse_args()

    assets = Assets()

    if args.stills:
        STILLS_DIR.mkdir(parents=True, exist_ok=True)
        probes = [
            ("00_open_cut", 2.3),
            ("00_open_title", 5.8),
            ("01_store_catalog", 10.6),
            ("01_store_autonomi", 14.0),
            ("01_store_sandbox", 18.2),
            ("02_constellation", 23.0),
            ("03_tight", 28.0),
            ("07_mesh_dj", 47.2),
            ("09_citizen_press", 56.2),
            ("10_close", 61.5),
        ]
        for nm, ts in probes:
            img = render_frame(assets, ts)
            out = STILLS_DIR / f"{nm}.png"
            img.save(out)
            print(f"wrote {out}")

    if args.render:
        print("synthesizing soundtrack...")
        synth_soundtrack(OUT_WAV)
        print(f"rendering {TOTAL_FRAMES} frames @ {FPS}fps -> {OUT_MP4}")
        cmd = [
            "ffmpeg",
            "-y",
            "-f", "rawvideo",
            "-vcodec", "rawvideo",
            "-s", f"{W}x{H}",
            "-pix_fmt", "rgb24",
            "-r", str(FPS),
            "-i", "-",
            "-i", str(OUT_WAV),
            "-c:v", "libx264",
            "-preset", "medium",
            "-crf", "20",
            "-pix_fmt", "yuv420p",
            "-movflags", "+faststart",
            "-c:a", "aac",
            "-b:a", "192k",
            "-shortest",
            str(OUT_MP4),
        ]
        proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
        assert proc.stdin is not None
        for f in range(TOTAL_FRAMES):
            t = f / FPS
            img = render_frame(assets, t)
            proc.stdin.write(img.tobytes())
            if f % 150 == 0 or f == TOTAL_FRAMES - 1:
                print(f"  frame {f + 1}/{TOTAL_FRAMES} ({t:.1f}s)")
        proc.stdin.close()
        rc = proc.wait()
        if rc != 0:
            sys.exit(rc)
        print(f"DONE -> {OUT_MP4} ({OUT_MP4.stat().st_size / (1024 * 1024):.2f} MB)")


if __name__ == "__main__":
    main()
