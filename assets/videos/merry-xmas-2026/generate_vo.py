#!/usr/bin/env python3
"""
Update voiceover clips in vo/ with David's exact wording & pronunciation notes:
- "cooking to show you" -> "cooking"
- Autonomi pronounced "aw-TON-uh-mee" (kept as "Autonomi" in text/visuals)
- CRDT / CRDTs -> "conflict-free data structures"
- No reciting algorithm acronyms (ML-DSA-65 / MLS): say "post-quantum signed" / "post-quantum encrypted"
"""
from __future__ import annotations

import json
import subprocess
from pathlib import Path

import numpy as np
import soundfile as sf
from kokoro_onnx import Kokoro

HERE = Path(__file__).resolve().parent
VO_DIR = HERE / "vo"
CACHE_DIR = Path.home() / ".cache" / "kokoro"

VOICE = "bm_george"
LANG = "en-gb"
SPEED = 0.96

SEGMENTS: list[tuple[str, str]] = [
    (
        "open",
        "Merry Christmas to everyone. Here is what we have been cooking in the lab. "
        "Decentralised, sovereign software is different. "
        "It is not about copying what exists — it is about imagining what is new.",
    ),
    (
        "store_a",
        "It starts with the App Store. Decentralised apps need a safe front door — "
        "one catalog anyone can run, with no gatekeepers. "
        "As new apps join the network, they appear automatically in your local store, "
        "complete with peer ratings and Web of Trust badges.",
    ),
    (
        "store_b",
        "Releases live on Autonomi as permanent, immutable copies, post-quantum signed. "
        "Nobody can swap your download in transit — tampered bytes are refused cold.",
    ),
    (
        "store_c",
        "And every app runs inside a fail-closed operating system sandbox — Seatbelt, bubblewrap, "
        "or AppContainer, plus isolated WebAssembly. Zero secret stealing. Your keys stay yours.",
    ),
    (
        "constellation",
        "Constellation is live today. No black-box relay sits between you and your peers — "
        "it maps your real x0x network, fleet, and spaces directly from your local daemon, "
        "giving builders clarity and communities honesty.",
    ),
    (
        "tight",
        "Next is Tight — and it is definitely not Slack. "
        "No two-hundred-and-seventy-megabyte Electron bloat, no cloud landlord, no rent. "
        "Built natively in Blood under ten megabytes, Tight puts humans and AI harnesses side by side "
        "in post-quantum encrypted private spaces, with shared conflict-free data structures "
        "and least-privilege onboarding.",
    ),
    (
        "agent_guild",
        "Agent Guild turns solo prompting into a quiet mission-control room. "
        "Humans and mixed AI agents coordinate over shared conflict-free data structures, "
        "while tokens and keys stay strictly on loopback.",
    ),
    (
        "swarm_studio",
        "Swarm Studio is an offline-first vector whiteboard built for resilience. "
        "Disconnect and keep sketching — when peers reconnect, calm storm bounds merge every stroke "
        "without ever flooding the room.",
    ),
    (
        "dead_drop_arcade",
        "Dead-Drop Arcade proves sovereign software can be playful. "
        "Zero accounts, zero matchmaking servers — just peer-to-peer chess where every move "
        "is post-quantum signed and provably yours.",
    ),
    (
        "mesh_dj",
        "Mesh DJ brings friends into the same listening room on one synced clock. "
        "The room votes with conflict-free data structures, no algorithm picks the vibe, "
        "and no subscription can shut the party down.",
    ),
    (
        "secret_vault",
        "Secret Vault keeps what your family treasures out of cloud breach headlines. "
        "Post-quantum encrypted sync works solely across your enrolled devices, "
        "with Autonomi time capsules built to outlast startups.",
    ),
    (
        "citizen_press",
        "And Citizen Press protects the right to publish without permission. "
        "Dispatches travel peer-to-peer, post-quantum signed and pinned on Autonomi, "
        "while anything unverified collapses cleanly to unknown writer. "
        "Calm local muting — no delete button for the rest of the world.",
    ),
    (
        "close",
        "x0x is dynamic and real-time. "
        "Autonomi is permanent and immutable. "
        "Together, they provide sovereign software. "
        "You own everything we give you.",
    ),
    (
        "teaser",
        "This is the tip of the spear. It is over to you, builders, now, "
        "to cast your spells and do your magic. "
        "However, this is also not the only drop we will make. "
        "There is something else coming — a completely new take on software that is, "
        "we believe, natural evolution, but the end to canned code. "
        "This one coming should be a banger!",
    ),
]


def to_spoken(text: str) -> str:
    return (
        text.replace("x0x", "ex-oh-ex")
        .replace("Autonomi", "aw-TON-uh-mee")
        .replace("AI", "A I")
    )


def main() -> None:
    kokoro = Kokoro(str(CACHE_DIR / "kokoro-v1.0.onnx"), str(CACHE_DIR / "voices-v1.0.bin"))
    items = []
    # Only re-synthesize changed keys; keep unchanged WAVs untouched
    re_keys = {"open", "store_b", "tight", "agent_guild", "dead_drop_arcade", "mesh_dj", "secret_vault", "citizen_press", "close"}
    for key, text in SEGMENTS:
        wav = VO_DIR / f"{key}.wav"
        if key in re_keys or not wav.exists():
            spoken = to_spoken(text)
            samples, sr = kokoro.create(spoken, voice=VOICE, speed=SPEED, lang=LANG)
            raw_wav = VO_DIR / f"{key}_raw.wav"
            sf.write(str(raw_wav), np.asarray(samples, dtype=np.float32), sr)
            subprocess.run(
                [
                    "ffmpeg", "-y", "-loglevel", "error",
                    "-i", str(raw_wav),
                    "-ar", "48000", "-ac", "1", "-c:a", "pcm_s16le",
                    str(wav),
                ],
                check=True,
            )
            raw_wav.unlink(missing_ok=True)
            tag = "RESYNTH"
        else:
            tag = "KEPT"
        dur = float(
            subprocess.check_output(
                [
                    "ffprobe", "-v", "error",
                    "-show_entries", "format=duration",
                    "-of", "default=noprint_wrappers=1:nokey=1",
                    str(wav),
                ],
                text=True,
            ).strip()
        )
        print(f"  [{tag:7s}] {key:18s} {dur:5.2f}s")
        items.append({"key": key, "wav": f"vo/{key}.wav", "duration": dur, "text": text})

    manifest = {"voice": VOICE, "lang": LANG, "speed": SPEED, "segments": items}
    (VO_DIR / "vo_manifest.json").write_text(json.dumps(manifest, indent=2))
    print(f"Updated vo_manifest.json (total speech: {sum(x['duration'] for x in items):.2f}s)")


if __name__ == "__main__":
    main()
