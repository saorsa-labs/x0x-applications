# Mesh DJ

**Synchronized peer-to-peer listening rooms where friends hear the same track together, vote on what plays next, and drop in live over voice.**

## Why It's Exciting
No central streaming server, no account graph, no platform lock-in. Open a room, share a public or private `x0x` space, queue your own audio files or Autonomi track pointers, and let everyone in the room stay locked to the exact same beat.

## Key Features
- **Shared CRDT queue & upvoting:** add tracks, reorder by votes, skip by consensus.
- **Drift-corrected clock sync:** lightweight gossip heartbeats keep playback aligned across peers.
- **Peer-to-peer audio chunks:** stream via `x0x` file transfers or fetch immutable audio blobs by **Autonomi** content address (hash-verified before playback).
- **Drop-in voice overlays:** optional push-to-talk DJ intros over `x0x` calls.
- **Clean now-playing visualizer:** reactive canvas waveform built natively in Blood.

## `x0x` APIs Used
- `/groups`, `/stores` (shared playlist queue, votes, and playback state)
- `/publish`, `/subscribe` (sync heartbeats & reaction bursts)
- `/files/send`, `/files/transfers` (P2P audio distribution)
- Optional **Autonomi**: immutable audio blobs verified by SHA-256

## Milestones
- **M1:** Queue UI, voting logic, and animated waveform canvas + unit tests.
- **M2:** Two-daemon queue sync + clock heartbeat alignment in `smoke.py`.
- **M3:** Verified local/Autonomi audio chunk fetch & push-to-talk hook.
