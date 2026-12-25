# Mesh DJ

Synchronized peer-to-peer listening rooms on `x0x` where friends hear the same track and vote on what plays next.

- **Now-playing card:** shows the active track, elapsed/total time, `Play/Pause`, and `Skip` controls.
- **Waveform canvas:** reactive dark-mode `ui.canvas` visualizer animated on playback ticks.
- **Sync pill:** displays connected peer count and clock drift in milliseconds (`Peers: N • Drift: X ms`).
- **CRDT queue:** click any track or its `+1` button to upvote and reorder highest votes first.
- **Demo startup:** launches with sample tracks and no live daemon required.

Run checks from the repository root with `blood check apps/mesh_dj` and `blood test apps/mesh_dj -k x0x_mesh_dj`.
