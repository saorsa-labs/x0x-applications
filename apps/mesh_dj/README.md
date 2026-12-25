# Mesh DJ

Synchronized peer-to-peer listening rooms on `x0x` where friends hear the same track and vote on what plays next — no central streaming or coordination servers.

- **Zero-server guarantees:** `is_loopback` restricts `x0xd` HTTP endpoints to local loopback addresses (`127.0.0.1`, `localhost`, `[::1]`), `clean` strips control and bidirectional override characters from track titles/artists, and `add_track` rejects empty titles after sanitization.
- **Now-playing card:** shows the active track, elapsed/total time, `Play/Pause` (`Space`), `Skip`, and `Cmd+Q` to quit.
- **Waveform canvas:** reactive dark-mode `ui.canvas` visualizer animated on playback ticks.
- **Sync pill:** displays connected peer count and formatted CRDT clock drift (`In sync`, `+12 ms`, `-4 ms`).
- **CRDT queue:** click `+ Demo Track` to queue a sample track, or click any track / `+1` to upvote and reorder highest votes first.
- **Demo startup:** launches with sample tracks and no live daemon required.

Run checks from the repository root with `blood check apps/mesh_dj` and `blood test apps/mesh_dj -k x0x_mesh_dj`.
