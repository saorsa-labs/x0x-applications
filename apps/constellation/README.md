<p align="center">
  <img src="assets/header.jpg" alt="Constellation banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Constellation icon" />
</p>

# Constellation

A live, view-only map of your x0x network, written in Blood.

![Constellation with made-up agents](picture.png)

You are the light in the middle. Each star is an agent your local `x0xd` can see.

- **Line to the middle:** a direct link to you.
- **Glow and moving pulse:** the agent announced itself in the last 12 seconds.
- **Colour:** gold is trusted, blue is known, white is anyone else, red is blocked.
- **Dashed gold line:** two agents that state the same owner.
- **Faint star:** the agent went quiet; it leaves the map after 30 seconds.

Click a star for its card. Press Escape to close it. See [Let someone message you](#let-someone-message-you)
for the card's copy buttons. The panel on the right has three views:
press 1, 2 or 3 to pick one, and F to hide or show the panel.

## Fleet (1)

- **Teal diamond:** one of x0x's eight seeds, matched by machine id.
- **Green ring:** yours. Your owner key certified the agent, you enrolled the machine for
  device sync, or you listed the machine in your fleet file.

"Not seen" means this daemon cannot see it now, not that it is down.

To list a machine, add a line to the fleet file. The app rereads it every two seconds.

```text
<full 64-character machine id> <name>
```

| System | Fleet file |
|---|---|
| macOS, Linux | `~/.config/x0x-constellation/fleet.txt` |
| Windows | `%APPDATA%\x0x-constellation\fleet.txt` |

The seed ids in `fleet.blood` are copied from `SEED_ID_*` in x0x's `src/network.rs`
(24 Dec 2026). Copy them again when a seed key changes.

## Traffic (2)

Lines on the map get thicker with traffic. The panel shows:

- **Download and upload:** bytes on the wire for every connection, averaged over ten seconds,
  with a three-minute graph.
- **What upload is for:** gossip that x0xd tried to send in the last minute, by topic. It does
  not count packet overhead or direct streams, so it adds up to less than the upload figure.
- **What download is for:** x0xd reports only a few groups for incoming gossip.
- **Busiest links:** the six machines you exchange the most with.

## Spaces (3)

- **Private** means that only members can read it. Click a space to see whether it is also
  encrypted; a members-only space can be readable by whoever carries it.
- **Public** means that anyone can read it.
- **Other** spaces come from the public directory. A private space that is not listed there
  cannot be seen unless you belong to it.

Click a space of yours to ring its members on the map in pink. Below the spaces are the other
pub/sub topics this daemon carries.

## Let someone message you

x0x refuses direct messages from people you have not allowed. Marking someone "known" is not
enough. For two people to message each other, both do this:

1. Click the other person's star and press **Copy agent ID**. Anyone can use any name, so
   compare the ID with them another way, such as by phone. They find theirs with `x0x agent`.
2. Press **Copy command to allow DMs** and run it in a terminal:

```bash
x0x grant dm --agent <agent id> --no-harnesses
```

The command allows messages only, for 90 days. It also tells them your owner and machine names;
add `--no-names` to leave those out. The button shows only when your x0xd has an owner key and
you do not trust the person already. Without an owner key, `x0x trust set <agent id> trusted`
also allows messages, but it counts toward calls and other access too, and it unblocks someone
you blocked.

Constellation only copies. It never changes who you trust or allow.

## Run

Get a package from this repository's releases, or see the main README to build one. You need a
running `x0xd` on the same machine.

| System | Needs |
|---|---|
| macOS | Apple silicon, macOS 15 or newer |
| Windows | x64, Windows 10 or newer. The program is not signed for Windows, so SmartScreen warns about it |
| Linux | x64 or arm64, glibc 2.39 or newer, a Vulkan driver, and Wayland or X11 |

Options: `constellation [data-dir] [--traffic | --spaces] [--picture file.png [--card]]`

- `data-dir` picks another daemon, such as `~/.local/share/x0x-alice`.
- `--picture` opens the window for about 25 seconds, saves a picture and quits. `--card` picks
  something to show in it. Only the Mac version saves one so far: elsewhere
  Blood cannot read back a window it shows.

## What it does with your daemon

It reads `api.port` and `api-token` from x0xd's data directory and sends only GET requests. It
refuses any address except `127.0.0.1`, so the token stays on this machine. It never sends,
joins or changes anything.

| How often | What it reads |
|---|---|
| 2 seconds | agents, contacts, links, machines and byte counters |
| 10 seconds | traffic by topic, a reply of several megabytes |
| 30 seconds | spaces, with one request for each space of yours |

## Code

| File | Holds |
|---|---|
| `daemon.blood` | the GET-only client |
| `sky.blood` | the map's state and star placement |
| `traffic.blood` | byte counters turned into rates |
| `spaces.blood` | which spaces are public, private or encrypted |
| `fleet.blood` | seed ids and the fleet file |
| `places.blood` | where files live on each system |
| `view.blood`, `panels.blood` | drawing and clicks |
| `main.blood` | the window, the reader thread and options |
| `smoke.py` | runs the packaged app against a made-up x0xd |
