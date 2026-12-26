# `merry-xmas-2026`

Holiday 2026 visual story showcasing the `x0x-applications` suite (excluding Agent Connect), styled in the **Loch & Sandstone** palette and narrated locally with **Kokoro-82M** (`bm_george`).

## Output Specs

- **File:** `merry-xmas-2026.mp4` (`25.52 MB`)
- **Video:** `1920×1080`, `30 fps`, H.264 (`yuv420p`, CRF 20, `+faststart`)
- **Audio:** `48 kHz` stereo AAC (`192 kbps`), auto-ducked music bed, mastered to `-16 LUFS` / `-1.5 dBTP`
- **Duration:** `225.85s` (`3m 45.85s`, `6775` frames)
- **Voice:** Kokoro-82M `bm_george` (`en-gb`, `speed=0.96`, 100% local ONNX)

## Timeline

| Scene | Time | Beat |
|---|---|---|
| `open` | `0.00–15.40s` | *Cut the Wire* → Merry Christmas manifesto (*"Here is what we have been cooking"*) |
| `app_store` | `15.40–58.73s` | Lead story: auto-discovery/WoT/ratings, Autonomi immutable copies & zero MITM, fail-closed OS sandboxes |
| `constellation` | `58.73–75.15s` | Live view-only network map |
| `tight` | `75.15–98.56s` | *"Not Slack"* — native Blood `<10 MB` vs Electron `270+ MB`, humans + AI peers |
| `agent_guild` | `98.56–113.49s` | Multi-agent mission control over shared conflict-free data structures |
| `swarm_studio` | `113.49–127.96s` | Offline-first vector whiteboard with `32 KiB` / `400 ms` storm bounds |
| `dead_drop_arcade` | `127.96–141.90s` | Serverless post-quantum signed P2P chess |
| `mesh_dj` | `141.90–156.59s` | Synced P2P listening room with democratic voting & beat-locked waveform |
| `secret_vault` | `156.59–172.26s` | Post-quantum encrypted family vault & Autonomi time capsule |
| `citizen_press` | `172.26–191.30s` | Permissionless post-quantum signed publishing, Autonomi pinning, `"Unknown writer"` collapse |
| `close` | `191.30–202.79s` | 3×3 folio grid — *"x0x is dynamic & real-time. Autonomi is permanent & immutable. Together they provide sovereign software. You own everything we give you."* |
| `teaser` | `202.79–225.85s` | *"Tip of the spear / end of canned code / This one should be a banger."* |

## Recreate From Scratch

```sh
cd assets/videos/merry-xmas-2026

# Optional: regenerate voiceover WAVs (downloads Kokoro models once to ~/.cache/kokoro/)
uv run --with kokoro-onnx --with soundfile --with numpy python3 generate_vo.py

# Preview keyframe stills
uv run --with pillow --with numpy python3 render_film_v3.py --stills

# Render & master final MP4
uv run --with pillow --with numpy python3 render_film_v3.py --render
```

See [`assets/README.md`](../../README.md) for the full guide to producing new videos.
