# `x0x-applications` Assets

Self-contained media assets, code-first film scripts, voiceover narration, and reproducible build recipes for `x0x-applications`.

## Structure

Each video lives in its own folder under `assets/videos/<slug>/` containing everything required to inspect or recreate it from scratch:

```text
assets/
├── README.md
└── videos/
    └── merry-xmas-2026/
        ├── README.md               # Specs, timeline, credits, exact commands
        ├── merry-xmas-2026.mp4     # Final rendered video (1920×1080, 30 fps, -16 LUFS)
        ├── render_film.py          # Shared scene primitives, Loch & Sandstone palette, asset loaders
        ├── render_film_v3.py       # Timeline, cards, VO-locked scenes, audio ducking & mastering
        ├── generate_vo.py          # Local Kokoro-82M neural VO generator + pronunciation helpers
        └── vo/
            ├── vo_manifest.json    # Segment durations & exact narration script
            └── *.wav               # Pre-generated 48 kHz mono narration clips
```

## Prerequisites

- **`uv`** (handles Python dependencies in isolated transient envs — no global installs needed)
- **`ffmpeg` & `ffprobe`** (`brew install ffmpeg`)
- **macOS fonts** used by `render_film.py`: `Avenir Next.ttc` and `Menlo.ttc` (built into macOS)
- **Kokoro-82M ONNX models** (auto-downloaded once to `~/.cache/kokoro/` when running `generate_vo.py` — not needed if re-rendering with existing `vo/*.wav` clips)

## How to Make a New Video Like `merry-xmas-2026`

1. **Create a new folder:**
   ```sh
   cp -R assets/videos/merry-xmas-2026 assets/videos/<new-slug>
   ```
   Rename the target output in `render_film_v3.py` (`OUT_MP4 = HERE / "<new-slug>.mp4"`).

2. **Follow the standing house style (`Loch & Sandstone`):**
   - Load palette tokens matching [`packages/x0x_base/palette.blood`](../packages/x0x_base/palette.blood):
     - Background `#F7F4EE`, surface `#FCFBF8`, slate ink `#213034`, muted `#415358`
     - Loch teal accent `#256265`, heather refusal/emphasis `#8C4E51`, sandstone rule `#D5CFC4`
   - Pull real app artwork directly from `apps/<app>/bundle/icon.png`, `apps/<app>/assets/header.jpg`, and screenshots like `apps/constellation/picture.png` (mock/smoke data only — never live private agent or space names).
   - Keep the continuous `1px` sandstone hairline motif across transitions, and let *refusal moments* carry the drama (tamper bounce, sandbox `DENIED`, `"Unknown writer"` collapse, `32 KiB` cap).

3. **Write & polish the voiceover script (`generate_vo.py`):**
   - Use **Kokoro-82M** locally (`bm_george` for British documentary tone; other voices in `voices-v1.0.bin` include `bm_lewis`, `bf_emma`, etc.) — zero cloud API keys required.
   - Apply spoken pronunciation helpers in `to_spoken()` while keeping exact spelling on screen:
     - `x0x` → `"ex-oh-ex"`
     - `Autonomi` → `"aw-TON-uh-mee"`
     - `CRDT` / `CRDTs` → `"conflict-free data structures"`
     - Avoid reciting crypto algorithm acronyms aloud — say **`"post-quantum signed"`** or **`"post-quantum encrypted"`** depending on context.
   - Generate or update only changed clips:
     ```sh
     cd assets/videos/<new-slug>
     uv run --with kokoro-onnx --with soundfile --with numpy python3 generate_vo.py
     ```
   - This writes `vo/*.wav` (48 kHz mono) and `vo/vo_manifest.json` with exact clip durations.

4. **Check keyframe stills before doing a full render:**
   ```sh
   uv run --with pillow --with numpy python3 render_film_v3.py --stills
   ```
   Visually inspect `stills_v3/*.png` for missing glyphs (e.g., avoid `✓` inside `Avenir Next`; draw a vector checkmark or use `Menlo`), card padding, and centered pills.

5. **Render & master the final MP4:**
   ```sh
   uv run --with pillow --with numpy python3 render_film_v3.py --render
   ```
   `render_film_v3.py` automatically:
   - Locks every scene's start/end time directly to `vo/vo_manifest.json` so narration is never clipped
   - Synthesizes a 48 kHz stereo Scottish fifths music bed + SFX on a 120 BPM grid
   - Smoothly auto-ducks the music under speech
   - Masters the mix to **`-16 LUFS` / `-1.5 dBTP`** via `ffmpeg loudnorm`
   - Streams raw RGB frames directly into H.264 (`yuv420p`, `+faststart`, CRF 20) + AAC 192 kbps

6. **Verify the output:**
   ```sh
   ffprobe -v error -show_entries format=duration,size,bit_rate \
     -show_entries stream=codec_name,width,height,r_frame_rate,sample_rate,channels \
     -of default=noprint_wrappers=1 <new-slug>.mp4
   ```

7. **Clean up temporary inspection folders** (`stills/`, `stills_v3/`, `mix_master.wav`) before committing if you don't want intermediate files in git.
