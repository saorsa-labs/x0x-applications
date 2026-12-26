#!/usr/bin/env python3
"""
v3 Code-first visual story renderer for x0x-applications.
Features:
- Local neural British voiceover (Kokoro bm_george) synced to exact clip durations
- Warm "Merry Christmas" opening statement right after Cut the Wire
- App Store 3-beat lead story (auto-discovery/WoT, Autonomi/no-MITM, OS sandboxes)
- Tightened v2 chapters with WHY DECENTRALISED + APP & COMMUNITY TAKE (Tight = NOT Slack!)
- Dramatic closing "Tip of the spear / end of canned code" teaser scene
- Auto-ducked Scottish fifths music bed + FFmpeg loudnorm (-16 LUFS) stereo mastering

Usage:
  uv run --with pillow --with numpy python3 render_film_v3.py --stills
  uv run --with pillow --with numpy python3 render_film_v3.py --render
"""
from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

import render_film as rf

HERE = Path(__file__).resolve().parent
VO_DIR = HERE / "vo"
MANIFEST_PATH = VO_DIR / "vo_manifest.json"
OUT_MP4 = HERE / "merry-xmas-2026.mp4"
OUT_MIX = HERE / "mix_raw.wav"
OUT_MASTER = HERE / "mix_master.wav"
STILLS_DIR = HERE / "stills_v3"

W, H, FPS = rf.W, rf.H, rf.FPS
BEAT = rf.BEAT

# ---------------------------------------------------------------------------
# Timeline builder locked to exact VO durations
# ---------------------------------------------------------------------------
def load_manifest() -> dict[str, dict]:
    data = json.loads(MANIFEST_PATH.read_text())
    return {seg["key"]: seg for seg in data["segments"]}


def build_timeline(vo: dict[str, dict]) -> tuple[list[tuple[str, float, float]], dict[str, float], tuple[float, float], float]:
    """
    Returns:
      scenes: [(name, t0, t1), ...]
      vo_starts: {seg_key: start_seconds}
      store_splits: (split_b_local, split_c_local) inside app_store scene
      total_duration
    """
    lead = 0.40
    tail = 0.55
    vo_starts: dict[str, float] = {}
    scenes: list[tuple[str, float, float]] = []
    cur = 0.0

    # Opening: 2.3s Cut the Wire visual + VO starts at 2.6s over the Xmas card!
    open_vo_start = 2.6
    open_dur = max(10.5, open_vo_start + vo["open"]["duration"] + 0.9)
    scenes.append(("open", cur, cur + open_dur))
    vo_starts["open"] = open_vo_start
    cur += open_dur

    # App Store: 3 sequential VO segments (store_a, store_b, store_c)
    s0 = cur
    a_start = s0 + 0.35
    b_start = a_start + vo["store_a"]["duration"] + 0.45
    c_start = b_start + vo["store_b"]["duration"] + 0.45
    s1 = c_start + vo["store_c"]["duration"] + 0.65
    scenes.append(("app_store", s0, s1))
    vo_starts["store_a"] = a_start
    vo_starts["store_b"] = b_start
    vo_starts["store_c"] = c_start
    store_splits = (b_start - s0 - 0.15, c_start - s0 - 0.15)
    cur = s1

    # App chapters 02..09
    for key in [
        "constellation",
        "tight",
        "agent_guild",
        "swarm_studio",
        "dead_drop_arcade",
        "mesh_dj",
        "secret_vault",
        "citizen_press",
    ]:
        t0 = cur
        vo_starts[key] = t0 + lead
        t1 = t0 + lead + vo[key]["duration"] + tail
        scenes.append((key, t0, t1))
        cur = t1

    # 3x3 Closing Folio Grid (brief, confident beat)
    t0 = cur
    vo_starts["close"] = t0 + 0.45
    t1 = t0 + 0.45 + vo["close"]["duration"] + 0.65
    scenes.append(("close", t0, t1))
    cur = t1

    # Final Teaser Card: "Tip of the spear / end of canned code / banger!"
    if "teaser" in vo:
        t0 = cur
        vo_starts["teaser"] = t0 + 0.55
        t1 = t0 + 0.55 + vo["teaser"]["duration"] + 2.2
        scenes.append(("teaser", t0, t1))
        cur = t1

    return scenes, vo_starts, store_splits, cur


# ---------------------------------------------------------------------------
# Decorative geometric 8-point Scottish winter star (architectural, not clip-art)
# ---------------------------------------------------------------------------
def draw_winter_star(d: ImageDraw.ImageDraw, cx: int, cy: int, r: float, color: tuple[int, int, int], alpha: float) -> None:
    d.line((cx - r, cy, cx + r, cy), fill=rf.rgba(color, alpha), width=2)
    d.line((cx, cy - r, cx, cy + r), fill=rf.rgba(color, alpha), width=2)
    d2 = r * 0.68
    d.line((cx - d2, cy - d2, cx + d2, cy + d2), fill=rf.rgba(color, alpha * 0.7), width=1)
    d.line((cx - d2, cy + d2, cx + d2, cy - d2), fill=rf.rgba(color, alpha * 0.7), width=1)
    d.ellipse((cx - 4, cy - 4, cx + 4, cy + 4), fill=rf.rgba(color, alpha))


# ---------------------------------------------------------------------------
# Enhanced Opening: Cut the Wire -> Merry Christmas Manifesto Card
# ---------------------------------------------------------------------------
def scene_open_v3(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: rf.Assets, t: float, lt: float, dur: float) -> None:
    cx, cy = W // 2, H // 2 - 16

    if lt < 2.6:
        # Crisp Cut the Wire beat (0 -> 2.6s)
        snip_p = rf.ease_out_cubic((lt - 1.55) / 0.35)
        fold_p = rf.ease_in_out_cubic((lt - 1.9) / 0.65)
        drop_y = int(rf.ease_in_out_cubic((lt - 1.6) / 0.6) * -280) if lt > 1.6 else 0

        wire_end_y = cy - 120 if lt < 1.6 else cy - 120 + drop_y
        if wire_end_y > 100:
            d.line((cx, 100, cx, wire_end_y), fill=rf.rgba(rf.LINE_UI, 1.0), width=3)
            rf.draw_pill(d, cx - 58, max(112, wire_end_y - 160), "SERVER", rf.HEATHER_BG, rf.HEATHER, rf.HEATHER, rf.font("mono_bold", 14))

        if 1.45 < lt < 2.3:
            sa = 1.0 - rf.clamp((lt - 1.95) / 0.35)
            sr = 22 + snip_p * 20
            sy = cy - 155
            d.line((cx - sr, sy - sr * 0.45, cx + sr, sy + sr * 0.45), fill=rf.rgba(rf.HEATHER, sa), width=5)
            d.line((cx - sr, sy + sr * 0.45, cx + sr, sy - sr * 0.45), fill=rf.rgba(rf.HEATHER, sa), width=5)

        mw = int(rf.lerp(560, 1280, fold_p))
        mh = int(rf.lerp(180, 4, fold_p))
        mx0, my0 = cx - mw // 2, cy - mh // 2
        if mh > 14:
            rf.shadow_card(canvas, (mx0, my0, mx0 + mw, my0 + mh), radius=20)
            d = ImageDraw.Draw(canvas, "RGBA")
            txt_a = 1.0 - rf.clamp((lt - 1.6) / 0.3)
            d.ellipse((mx0 + 46, cy - 8, mx0 + 62, cy + 8), fill=rf.rgba(rf.HEATHER, txt_a))
            d.text((mx0 + 82, cy - 22), "Connecting to central server...", font=rf.font("demi", 28), fill=rf.rgba(rf.INK, txt_a))
            d.text((mx0 + 82, cy + 16), "Waiting for approval  ·  account required", font=rf.font("mono", 15), fill=rf.rgba(rf.MUTED, txt_a))
        else:
            d.line((mx0, cy, mx0 + mw, cy), fill=rf.rgba(rf.ACCENT, 0.9), width=4)
    else:
        # Warm Merry Christmas + Sovereign Manifesto Card
        blt = lt - 2.6
        bp = rf.ease_out_cubic(blt / 1.1)
        tp = rf.ease_out_cubic((blt - 0.15) / 0.75)
        sp = rf.ease_out_cubic((blt - 1.2) / 0.9)
        qp = rf.ease_out_cubic((blt - 3.8) / 0.9)

        d.line((120, cy + 170, W - 120, cy + 170), fill=rf.rgba(rf.LINE, 0.9), width=2)
        for r, al in [(210, 0.22), (350, 0.15), (500, 0.10)]:
            rr = int(r * (0.45 + 0.55 * bp))
            d.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), outline=rf.rgba(rf.ACCENT, al * bp), width=2)

        # Subtle architectural winter stars around frame corners
        draw_winter_star(d, 220, 220, 24, rf.ACCENT, 0.55 * bp)
        draw_winter_star(d, W - 220, 220, 20, rf.HEATHER, 0.55 * bp)
        draw_winter_star(d, 260, H - 190, 18, rf.HEATHER, 0.45 * bp)
        draw_winter_star(d, W - 260, H - 190, 22, rf.ACCENT, 0.45 * bp)

        rf.shadow_card(
            canvas,
            (cx - 600, cy - 228, cx + 600, cy + 216),
            radius=28,
            fill=rf.rgba(rf.SURFACE, 0.97 * tp),
            outline=rf.rgba(rf.LINE, tp),
            outline_w=2,
        )
        d = ImageDraw.Draw(canvas, "RGBA")
        draw_winter_star(d, cx, cy - 178, 16, rf.HEATHER, tp)
        rf.draw_pill(d, cx - 156, cy - 146, "MERRY CHRISTMAS  ·  2026", rf.HEATHER_BG, rf.HEATHER, rf.HEATHER, rf.font("mono_bold", 14), alpha=tp)

        h1 = "Merry Christmas, everyone."
        hf = rf.font("bold", 64)
        hw = d.textlength(h1, font=hf)
        d.text((cx - hw / 2, cy - 92), h1, font=hf, fill=rf.rgba(rf.INK, tp))

        sub = "Here is what we have been cooking in the lab."
        sf = rf.font("medium", 30)
        sw = d.textlength(sub, font=sf)
        d.text((cx - sw / 2, cy - 4), sub, font=sf, fill=rf.rgba(rf.MUTED, sp))

        d.line((cx - 340, cy + 54, cx + 340, cy + 54), fill=rf.rgba(rf.LINE, qp), width=2)

        q1 = "Decentralised, sovereign software is different:"
        qf1 = rf.font("demi", 30)
        qw1 = d.textlength(q1, font=qf1)
        d.text((cx - qw1 / 2, cy + 78), q1, font=qf1, fill=rf.rgba(rf.ACCENT, qp))

        q2 = "not copying what exists — imagining what is new."
        qf2 = rf.font("bold", 34)
        qw2 = d.textlength(q2, font=qf2)
        d.text((cx - qw2 / 2, cy + 124), q2, font=qf2, fill=rf.rgba(rf.INK, qp))

        stamp = "0 servers   ·   0 relays   ·   9 native apps   ·   ML-DSA-65 verified"
        stf = rf.font("mono_bold", 16)
        stw = d.textlength(stamp, font=stf)
        d.text((cx - stw / 2, cy + 248), stamp, font=stf, fill=rf.rgba(rf.ACCENT, sp))


# ---------------------------------------------------------------------------
# App Store v3 (uses dynamic splits locked to store_a / store_b / store_c WAVs)
# ---------------------------------------------------------------------------
def scene_app_store_v3(
    canvas: Image.Image,
    d: ImageDraw.ImageDraw,
    assets: rf.Assets,
    t: float,
    lt: float,
    splits: tuple[float, float],
) -> None:
    sb, sc = splits
    sub = 0 if lt < sb else (1 if lt < sc else 2)
    slt = lt if sub == 0 else (lt - sb if sub == 1 else lt - sc)
    # Remap into rf.scene_app_store's expected sub-beat windows (0..4.5, 4.5..8.8, 8.8..13.0)
    if sub == 0:
        fake_lt = min(4.4, slt * 0.6)
    elif sub == 1:
        fake_lt = 4.5 + min(4.2, slt * 0.55)
    else:
        fake_lt = 8.8 + min(4.1, slt * 0.55)
    # Keep entrance animation instant once we're past 0.8s
    if lt > 0.8 and fake_lt < 0.8:
        fake_lt = 0.8
    rf.scene_app_store(canvas, d, assets, t, fake_lt)


# ---------------------------------------------------------------------------
# New Closing Teaser Card: "Tip of the spear / end of canned code"
# ---------------------------------------------------------------------------
def scene_teaser(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: rf.Assets, t: float, lt: float, dur: float) -> None:
    cx, cy = W // 2, H // 2 - 12
    p1 = rf.ease_out_cubic(lt / 0.85)
    p2 = rf.ease_out_cubic((lt - 4.2) / 0.9)
    p3 = rf.ease_out_cubic((lt - 8.0) / 0.9)

    # Subtle glowing spear/axis line rising from center
    d.line((120, cy + 168, W - 120, cy + 168), fill=rf.rgba(rf.LINE, 0.9), width=1)
    for r, al in [(240, 0.16), (400, 0.10), (560, 0.06)]:
        d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=rf.rgba(rf.ACCENT, al * p1), width=2)

    draw_winter_star(d, 200, 210, 22, rf.ACCENT, 0.5 * p1)
    draw_winter_star(d, W - 200, 210, 22, rf.HEATHER, 0.5 * p1)

    # Main sandstone folio card
    rf.shadow_card(
        canvas,
        (cx - 640, cy - 260, cx + 640, cy + 244),
        radius=30,
        fill=rf.rgba(rf.SURFACE, 0.98 * p1),
        outline=rf.rgba(rf.ACCENT, 0.75 * p1),
        outline_w=2,
        shadow_alpha=0.09,
        offset_y=12,
    )
    d = ImageDraw.Draw(canvas, "RGBA")

    rf.draw_pill(d, cx - 144, cy - 216, "WHAT COMES NEXT  ·  TEASER", rf.HEATHER_BG, rf.HEATHER, rf.HEATHER, rf.font("mono_bold", 14), alpha=p1)

    t1 = "This is the tip of the spear."
    f1 = rf.font("bold", 62)
    d.text((cx - d.textlength(t1, font=f1) / 2, cy - 160), t1, font=f1, fill=rf.rgba(rf.INK, p1))

    s1 = "Over to you, builders — cast your spells and do your magic."
    fs1 = rf.font("medium", 30)
    d.text((cx - d.textlength(s1, font=fs1) / 2, cy - 72), s1, font=fs1, fill=rf.rgba(rf.MUTED, p1))

    d.line((cx - 420, cy - 8, cx + 420, cy - 8), fill=rf.rgba(rf.LINE, p2), width=2)

    t2 = "Something else is coming."
    f2 = rf.font("bold", 48)
    d.text((cx - d.textlength(t2, font=f2) / 2, cy + 16), t2, font=f2, fill=rf.rgba(rf.ACCENT, p2))

    s2 = "A completely new take on software — natural evolution,"
    fs2 = rf.font("reg", 27)
    d.text((cx - d.textlength(s2, font=fs2) / 2, cy + 84), s2, font=fs2, fill=rf.rgba(rf.INK, p2))

    s3 = "and the end of canned code."
    fs3 = rf.font("bold", 34)
    d.text((cx - d.textlength(s3, font=fs3) / 2, cy + 128), s3, font=fs3, fill=rf.rgba(rf.HEATHER, p2))

    # Punchy kicker pill (mathematically centered)
    kf = rf.font("mono_bold", 16)
    kt = "THIS ONE SHOULD BE A BANGER."
    kw = int(d.textlength(kt, font=kf)) + 44
    rf.draw_pill(d, cx - kw // 2, cy + 186, kt, rf.INK, rf.SURFACE, None, kf, pad_x=22, pad_y=10, alpha=p3)

    # Bottom footer credit
    cred = "Merry Christmas from everyone building x0x  ·  github.com/saorsa-labs/x0x-applications"
    cf = rf.font("mono", 15)
    d.text((cx - d.textlength(cred, font=cf) / 2, cy + 278), cred, font=cf, fill=rf.rgba(rf.MUTED, p1 * 0.9))


# ---------------------------------------------------------------------------
# Frame dispatcher
# ---------------------------------------------------------------------------
def draw_chrome_v3(d: ImageDraw.ImageDraw, t: float, dur: float, label: str, scene_idx: int) -> None:
    frame_no = int(round(t * FPS))
    d.text((76, 66), "X0X  ·  APPLICATIONS", font=rf.font("mono_bold", 15), fill=rf.rgba(rf.ACCENT, 0.9))
    right_txt = f"F{frame_no:04d}  ·  {t:05.2f}s  ·  {label}"
    rw = d.textlength(right_txt, font=rf.font("mono", 14))
    d.text((W - 76 - rw, 66), right_txt, font=rf.font("mono", 14), fill=rf.rgba(rf.MUTED, 0.8))

    prog = rf.clamp(t / dur)
    d.line((76, 98, W - 76, 98), fill=rf.rgba(rf.LINE, 0.9), width=2)
    px = int(rf.lerp(76, W - 76, prog))
    d.line((76, 98, px, 98), fill=rf.rgba(rf.ACCENT, 0.95), width=3)
    d.ellipse((px - 4, 94, px + 4, 102), fill=rf.rgba(rf.ACCENT, 1.0))

    d.line((76, H - 82, W - 76, H - 82), fill=rf.rgba(rf.LINE, 0.75), width=1)
    names = ["XMAS", "01 STORE", "02 MAP", "03 TIGHT", "04 GUILD", "05 SWARM", "06 CHESS", "07 DJ", "08 VAULT", "09 PRESS", "SUITE", "NEXT"]
    step = (W - 152) / len(names)
    for i, nm in enumerate(names):
        cx = int(76 + step * i)
        active = i == scene_idx
        col = rf.ACCENT if active else rf.MUTED
        al = 1.0 if active else 0.45
        d.text((cx, H - 70), nm, font=rf.font("mono_bold" if active else "mono", 12), fill=rf.rgba(col, al))
        if active:
            d.line((cx, H - 82, cx + int(d.textlength(nm, font=rf.font("mono_bold", 12))), H - 82), fill=rf.rgba(rf.ACCENT, 1.0), width=3)


def scene_close_v3(canvas: Image.Image, d: ImageDraw.ImageDraw, assets: rf.Assets, t: float, lt: float) -> None:
    p = rf.ease_out_cubic(lt / 0.85)
    tp = rf.ease_out_cubic((lt - 0.5) / 0.8)

    gw, gh = 336, 118
    gap_x, gap_y = 32, 22
    total_w = 3 * gw + 2 * gap_x
    sx0 = (W - total_w) // 2
    sy0 = 156

    for r in range(3):
        yy = sy0 + r * (gh + gap_y) + gh // 2
        d.line((sx0 + 60, yy, sx0 + total_w - 60, yy), fill=rf.rgba(rf.LINE, 0.9 * p), width=2)
    for c in range(3):
        xx = sx0 + c * (gw + gap_x) + gw // 2
        d.line((xx, sy0 + 40, xx, sy0 + 3 * gh + 2 * gap_y - 40), fill=rf.rgba(rf.LINE, 0.9 * p), width=2)

    for idx, (slug, name) in enumerate(rf.APPS_ORDER):
        r, c = idx // 3, idx % 3
        bx0 = sx0 + c * (gw + gap_x)
        by0 = sy0 + r * (gh + gap_y)
        ep = rf.ease_out_back((lt - idx * 0.06) / 0.5)
        if ep <= 0.01:
            continue
        dy = int((1.0 - min(1.0, ep)) * 20)
        rf.shadow_card(canvas, (bx0, by0 + dy, bx0 + gw, by0 + gh + dy), radius=18, fill=rf.rgba(rf.SURFACE, min(1.0, ep)), outline=rf.rgba(rf.LINE, min(1.0, ep)), outline_w=1, shadow_alpha=0.06, offset_y=6)
        canvas.paste(assets.icons_xs[slug], (bx0 + 22, by0 + 27 + dy), assets.icons_xs[slug])
        d = ImageDraw.Draw(canvas, "RGBA")
        d.text((bx0 + 102, by0 + 32 + dy), name, font=rf.font("bold", 21), fill=rf.rgba(rf.INK, min(1.0, ep)))
        d.text((bx0 + 102, by0 + 64 + dy), "ML-DSA-65 ✓", font=rf.font("mono_bold", 13), fill=rf.rgba(rf.GREEN, min(1.0, ep)))

    # Statement card below grid
    card_y0, card_y1 = 602, 858
    rf.shadow_card(canvas, (220, card_y0, W - 220, card_y1), radius=24, fill=rf.rgba(rf.SURFACE, 0.96 * tp), outline=rf.rgba(rf.LINE, tp), outline_w=2)
    d = ImageDraw.Draw(canvas, "RGBA")

    l1 = "x0x is dynamic & real-time.   Autonomi is permanent & immutable."
    f1 = rf.font("demi", 34)
    d.text((W / 2 - d.textlength(l1, font=f1) / 2, card_y0 + 38), l1, font=f1, fill=rf.rgba(rf.ACCENT, tp))

    d.line((420, card_y0 + 98, W - 420, card_y0 + 98), fill=rf.rgba(rf.LINE, tp), width=2)

    l2 = "Together they provide sovereign software."
    f2 = rf.font("bold", 42)
    d.text((W / 2 - d.textlength(l2, font=f2) / 2, card_y0 + 118), l2, font=f2, fill=rf.rgba(rf.INK, tp))

    l3 = "You own everything we give you."
    f3 = rf.font("bold", 34)
    d.text((W / 2 - d.textlength(l3, font=f3) / 2, card_y0 + 178), l3, font=f3, fill=rf.rgba(rf.HEATHER, tp))

    sub = "Constellation live  ·  App Store pre-alpha  ·  7 showcase apps moving to live on x0x v0.69"
    subf = rf.font("mono", 16)
    d.text((W / 2 - d.textlength(sub, font=subf) / 2, 888), sub, font=subf, fill=rf.rgba(rf.MUTED, tp))

    pf = rf.font("mono_bold", 14)
    pt = "NO SERVERS  ·  NO GATEKEEPERS  ·  NO MITM"
    pw = int(d.textlength(pt, font=pf)) + 34
    rf.draw_pill(d, W // 2 - pw // 2, 926, pt, rf.STMT_BG, rf.ACCENT, rf.ACCENT, pf, pad_x=17, pad_y=8, alpha=tp)


def render_frame_v3(
    assets: rf.Assets,
    t: float,
    scenes: list[tuple[str, float, float]],
    store_splits: tuple[float, float],
    total_dur: float,
) -> Image.Image:
    canvas = assets.bg.copy()
    d = ImageDraw.Draw(canvas, "RGBA")

    scene_idx = 0
    sname, t0, t1 = scenes[0]
    for i, (nm, a, b) in enumerate(scenes):
        if a <= t < b or (i == len(scenes) - 1 and t >= a):
            scene_idx = i
            sname, t0, t1 = nm, a, b
            break
    lt = t - t0
    dur = t1 - t0

    if sname == "open":
        scene_open_v3(canvas, d, assets, t, lt, dur)
    elif sname == "app_store":
        scene_app_store_v3(canvas, d, assets, t, lt, store_splits)
    elif sname == "close":
        scene_close_v3(canvas, d, assets, t, lt)
    elif sname == "teaser":
        scene_teaser(canvas, d, assets, t, lt, dur)
    else:
        rf.scene_app_chapter(canvas, d, assets, sname, t, lt)

    d = ImageDraw.Draw(canvas, "RGBA")
    draw_chrome_v3(d, t, total_dur, sname.upper().replace("_", " "), scene_idx)

    fade = 0.0
    if sname != "open" and lt < 0.18:
        fade = 1.0 - lt / 0.18
    elif sname != "teaser" and (dur - lt) < 0.18:
        fade = 1.0 - (dur - lt) / 0.18
    if fade > 0.01:
        veil = Image.new("RGB", (W, H), rf.BG)
        canvas = Image.blend(canvas, veil, rf.clamp(fade * 0.72))

    return canvas


# ---------------------------------------------------------------------------
# Soundtrack + Voiceover auto-ducked stereo mix + loudnorm (-16 LUFS)
# ---------------------------------------------------------------------------
def build_master_audio(
    vo: dict[str, dict],
    scenes: list[tuple[str, float, float]],
    vo_starts: dict[str, float],
    total_dur: float,
) -> None:
    sr = 48000
    n = int(math.ceil(total_dur * sr))
    tt = np.arange(n, dtype=np.float64) / sr
    music_l = np.zeros(n, dtype=np.float64)
    music_r = np.zeros(n, dtype=np.float64)
    voice = np.zeros(n, dtype=np.float64)

    # Warm Scottish fifths chord progression
    chords = [
        [146.83, 220.00, 293.66, 329.63, 440.00],  # D5/9
        [196.00, 246.94, 293.66, 369.99],          # Gmaj7
        [123.47, 185.00, 220.00, 293.66],          # Bm7
        [110.00, 164.81, 220.00, 293.66],          # Asus4
    ]
    bar_s = 4.0
    for b in range(int(total_dur / bar_s) + 1):
        t0 = b * bar_s
        i0 = int(t0 * sr)
        i1 = min(n, int((t0 + bar_s + 0.9) * sr))
        if i0 >= n:
            break
        lt = tt[i0:i1] - t0
        env = np.clip(lt / 0.7, 0, 1) * np.exp(-lt / 3.9)
        chord = chords[b % len(chords)]
        for k, freq in enumerate(chord):
            pan = 0.35 + 0.3 * (k / max(1, len(chord) - 1))
            tone = (np.sin(2 * np.pi * freq * lt) + 0.16 * np.sin(2 * np.pi * freq * 2 * lt)) * env * 0.045
            music_l[i0:i1] += tone * (1.0 - pan)
            music_r[i0:i1] += tone * pan

    def add_fx(t0: float, freq: float, dur: float, amp: float, pan: float = 0.5, decay: float = 4.5) -> None:
        i0 = int(t0 * sr)
        i1 = min(n, int((t0 + dur) * sr))
        if i0 < 0 or i0 >= n or i1 <= i0:
            return
        lt = tt[i0:i1] - t0
        w = np.sin(2 * np.pi * freq * lt) * np.exp(-lt * decay) * amp
        music_l[i0:i1] += w * (1.0 - pan)
        music_r[i0:i1] += w * pan

    # Wire snip at 1.55s
    add_fx(1.55, 190.0, 0.35, 0.22, 0.5, decay=16.0)
    add_fx(1.57, 1320.0, 0.18, 0.08, 0.5, decay=24.0)

    # Opening Xmas chime at 2.6s
    for k, f in enumerate([293.66, 440.0, 587.33, 659.25]):
        add_fx(2.6 + k * 0.08, f, 2.2, 0.085, 0.3 + k * 0.13, decay=2.8)

    # Scene transitions
    for _, t0, _ in scenes[1:]:
        add_fx(t0, 620.0, 0.08, 0.05, 0.5, decay=42.0)
        add_fx(t0 + 0.03, 880.0, 0.4, 0.04, 0.52, decay=6.5)

    # Subtle rhythmic pulse during Mesh DJ
    for nm, a, b in scenes:
        if nm == "mesh_dj":
            bt = a
            while bt < b:
                add_fx(bt, 98.0, 0.25, 0.11, 0.5, decay=11.0)
                add_fx(bt + 0.25, 587.33, 0.09, 0.028, 0.6, decay=28.0)
                bt += BEAT

    # Closing resolution chord on teaser scene
    t_end = scenes[-1][1]
    for k, f in enumerate([146.83, 293.66, 440.0, 587.33, 739.99]):
        add_fx(t_end + k * 0.09, f, 6.0, 0.09, 0.25 + k * 0.12, decay=0.95)

    # Place voiceover WAVs & build speech-activity ducking mask
    speech_mask = np.zeros(n, dtype=np.float64)
    for key, start_s in vo_starts.items():
        wav_path = VO_DIR / f"{key}.wav"
        with wave.open(str(wav_path), "rb") as wf:
            raw = np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float64) / 32768.0
        i0 = int(start_s * sr)
        i1 = min(n, i0 + len(raw))
        if i0 < n:
            voice[i0:i1] += raw[: i1 - i0]
            pad_l = max(0, i0 - int(0.18 * sr))
            pad_r = min(n, i1 + int(0.28 * sr))
            speech_mask[pad_l:pad_r] = 1.0

    # Smooth ducking envelope (music ducks smoothly to 28% under speech)
    win = int(0.22 * sr)
    kernel = np.ones(win, dtype=np.float64) / win
    duck = np.convolve(speech_mask, kernel, mode="same")
    music_gain = 1.0 - 0.72 * np.clip(duck, 0.0, 1.0)

    # Gentle fade in / fade out
    fi = int(0.6 * sr)
    fo = int(1.8 * sr)
    fade = np.ones(n, dtype=np.float64)
    fade[:fi] = np.linspace(0, 1, fi)
    fade[-fo:] = np.linspace(1, 0, fo)

    mix_l = (music_l * music_gain + voice * 1.15) * fade
    mix_r = (music_r * music_gain + voice * 1.15) * fade

    peak = max(1e-6, float(max(np.max(np.abs(mix_l)), np.max(np.abs(mix_r)))))
    gain = 0.85 / peak
    stereo = np.stack([mix_l * gain, mix_r * gain], axis=1)
    pcm = np.clip(stereo * 32767.0, -32767, 32767).astype(np.int16)

    with wave.open(str(OUT_MIX), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())

    # Broadcast loudness mastering (-16 LUFS, -1.5 dBTP)
    subprocess.run(
        [
            "ffmpeg", "-y", "-loglevel", "error",
            "-i", str(OUT_MIX),
            "-af", "loudnorm=I=-16:TP=-1.5:LRA=11",
            "-ar", "48000", "-ac", "2",
            str(OUT_MASTER),
        ],
        check=True,
    )
    OUT_MIX.unlink(missing_ok=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stills", action="store_true")
    ap.add_argument("--render", action="store_true")
    args = ap.parse_args()

    vo = load_manifest()
    scenes, vo_starts, store_splits, total_dur = build_timeline(vo)
    total_frames = int(round(total_dur * FPS))
    print(f"Timeline: {len(scenes)} scenes, {total_dur:.2f}s ({total_frames} frames @ {FPS} fps)")
    for nm, a, b in scenes:
        print(f"  {nm:18s} {a:6.2f}s -> {b:6.2f}s  ({b - a:5.2f}s)")

    assets = rf.Assets()

    if args.stills:
        STILLS_DIR.mkdir(parents=True, exist_ok=True)
        # Opening Xmas card + Teaser card
        probes = [
            ("v3_xmas", scenes[0][0] and (scenes[0][1] + 6.5)),
            ("v3_teaser", scenes[-1][1] + 9.2),
        ]
        for nm, ts in probes:
            img = render_frame_v3(assets, ts, scenes, store_splits, total_dur)
            out = STILLS_DIR / f"{nm}.png"
            img.save(out)
            print(f"wrote {out}")

    if args.render:
        print("mixing soundtrack + voiceover (auto-ducked, -16 LUFS mastered)...")
        build_master_audio(vo, scenes, vo_starts, total_dur)
        print(f"rendering {total_frames} frames @ {FPS}fps -> {OUT_MP4}")
        cmd = [
            "ffmpeg", "-y",
            "-f", "rawvideo", "-vcodec", "rawvideo",
            "-s", f"{W}x{H}", "-pix_fmt", "rgb24", "-r", str(FPS),
            "-i", "-",
            "-i", str(OUT_MASTER),
            "-c:v", "libx264", "-preset", "medium", "-crf", "20",
            "-pix_fmt", "yuv420p", "-movflags", "+faststart",
            "-c:a", "aac", "-b:a", "192k", "-shortest",
            str(OUT_MP4),
        ]
        proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
        assert proc.stdin is not None
        for f in range(total_frames):
            t = f / FPS
            img = render_frame_v3(assets, t, scenes, store_splits, total_dur)
            proc.stdin.write(img.tobytes())
            if f % 300 == 0 or f == total_frames - 1:
                print(f"  frame {f + 1}/{total_frames} ({t:.1f}s)")
        proc.stdin.close()
        rc = proc.wait()
        if rc != 0:
            sys.exit(rc)
        print(f"DONE -> {OUT_MP4} ({OUT_MP4.stat().st_size / (1024 * 1024):.2f} MB)")


if __name__ == "__main__":
    main()
