"""Runs a built Constellation against a made-up x0xd and saves a picture of its window.

Usage: smoke.py PROGRAM OUT_DIR. Fails if the app does not start, sends anything but GET,
skips the token, or saves no picture. Every name, id and figure here is invented.
"""

import http.server
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time

import window_picture

TOKEN = "smoke-token"
START = time.time()
NAMES = ["Ada", "Basil", "Clio", "Dove", "Echo", "Fern", None, "Gale", "Hugo", None, "Iris", "Juno"]
bad = []
seen = set()


def hexid(kind, i):
    return f"{kind}{i:02x}" * 16


ME = hexid("a0", 99)
AGENTS = [(hexid("a1", i), hexid("b1", i), name) for i, name in enumerate(NAMES)]
POLICY = {
    "public": {"confidentiality": "signed_public", "discoverability": "public_directory", "read_access": "public"},
    "secret": {"confidentiality": "mls_encrypted", "discoverability": "hidden", "read_access": "members_only"},
}
GROUPS = [("c1" * 32, "Garden club", "secret", 5), ("c2" * 32, "Town square", "public", 3)]


def count(n):
    return {
        "eager": {"bytes": int(n * 0.65)},
        "ihave": {"bytes": int(n * 0.22)},
        "iwant": {"bytes": int(n * 0.08)},
        "prune": {"bytes": int(n * 0.05)},
    }


# link: (lifetime loss, packets sent in the window, packets lost in the window)
LOSS = {
    2: (0.08, 500, 5),  # lossy once, now recovered
    3: (0.08, 50, 4),  # lossy once, now too quiet to measure
    4: (0.01, 500, 40),  # losing packets now
}


def loss(i):
    """Loss figures for link i. Link 5 is shaped like an older x0xd, with no windowed figures."""
    if i == 5:
        return {"packet_loss_rate": 0.01}
    lifetime, sent, lost = LOSS.get(i, (0.01, 500, 0))
    rate = lost / sent if sent >= 200 else None
    return {"packet_loss_rate": lifetime, "windowed_packet_loss_rate": rate, "window_sent_packets": sent, "window_lost_packets": lost, "window_secs": 60}


def reply(path):
    age = time.time() - START
    if path == "/agent":
        return {"agent_id": ME, "machine_id": hexid("b0", 99), "display_name": "Smoke", "human_name": None, "user_id": "d0" * 32}
    if path == "/agents/discovered":
        return {"agents": [{"agent_id": a, "machine_id": m, "last_seen": int(time.time()) - i % 4 * 5, "self_name": n, "user_id": None} for i, (a, m, n) in enumerate(AGENTS)]}
    if path == "/contacts":
        return {"contacts": [{"agent_id": AGENTS[0][0], "trust_level": "trusted", "label": None}, {"agent_id": AGENTS[3][0], "trust_level": "known", "label": None}]}
    if path == "/direct/connections":
        return {"connections": [{"agent_id": a} for a, _, _ in AGENTS[:9]]}
    if path == "/machines/discovered":
        return {"machines": [{"machine_id": m, "nat_type": "FullCone"} for _, m, _ in AGENTS]}
    if path == "/network/status":
        return {"connected_peers": 9, "direct_connections": 7, "relayed_connections": 2, "avg_rtt_ms": 42, "nat_type": "FullCone", "uptime_secs": int(age) + 7200}
    if path == "/peers":
        return {"ok": True, "peers": [{"id": m, "link": "degraded" if i == 4 else "healthy"} for i, (_, m, _) in enumerate(AGENTS[:9])]}
    if path == "/health":
        return {"ok": True, "status": "healthy", "version": "0.65.0", "peers": 9, "send_ready_peers": 9, "uptime_secs": int(age) + 7200, "degraded_reason": None, "data": {"status": "healthy", "version": "0.65.0", "peers": 9, "send_ready_peers": 9, "uptime_secs": int(age) + 7200, "degraded_reason": None}}
    if path == "/grants/received":
        return {"ok": True, "grants": [{"id": "g1", "grantor_agent": AGENTS[0][0], "scope": "dm", "revoked": False}]}
    if path == "/files/transfers":
        return {"ok": True, "transfers": []}
    if path == "/files/requests":
        return {"ok": True, "requests": []}
    if path == "/contact-requests":
        return {"ok": True, "count": 0, "requests": []}
    if path == "/upgrade":
        return {"ok": True, "update_available": False, "current_version": "0.65.0"}
    if path == "/owner/agents":
        return {"agents": [{"agent_id": AGENTS[2][0], "revoked": False, "label": "workshop", "journal_label": None}]}
    if path == "/owner/machines":
        return {"machines": []}
    if path == "/diagnostics/connectivity":
        return {"per_peer_transport": [{"peer_id": m, "generation": 1, "rtt_ms": 18 + i * 24, **loss(i), "current_mtu": 1350, "udp_rx_bytes": int(age * 900 * (i + 1)), "udp_tx_bytes": int(age * 1500 * (9 - i))} for i, (_, m, _) in enumerate(AGENTS[:9])]}
    if path == "/diagnostics/gossip":
        topics = [("x0x/caps/v1", 21000), ("x0x.identity.announce.v2", 9000), ("x0x.revocation.v3", 3000), (f"x0x.group.{'c1' * 8}.meta", 1200), ("weather", 600)]
        return {
            "uptime_secs": int(age) + 7200,
            "upload_cap": {"enabled": True, "cap_bytes_per_sec": 250000},
            "subscribed_topics": [{"name": n, "topic_id_hex8": f"{i:016x}"} for i, (n, _) in enumerate(topics)],
            "outbound_by_topic_named": [{"name": n, "topic_id_hex8": f"{i:016x}", "outbound": count((age + 7200) * r)} for i, (n, r) in enumerate(topics)],
            "inbound_by_topic": {"caps": count(age * 15000), "other": count(age * 8000)},
        }
    if path == "/groups":
        return {"groups": [{"group_id": g} for g, *_ in GROUPS]}
    if path == "/groups/discover":
        return {"groups": [{"group_id": "c3" * 32, "name": "Bird watchers", "member_count": 12, "withdrawn": False, "policy_summary": POLICY["public"]}]}
    for g, name, kind, n in GROUPS:
        if path == f"/groups/{g}":
            members = [{"agent_id": a, "state": "active"} for a, _, _ in AGENTS[: n - 1]] + [{"agent_id": ME, "state": "active"}]
            return {"group_id": g, "name": name, "member_count": n, "policy": POLICY[kind], "members": members}
    return None


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except ConnectionError:
            self.close_connection = True

    def do_GET(self):
        auth = self.headers.get("Authorization")
        if self.path == "/health":
            if auth is not None:
                bad.append("bearer token sent on unauthenticated /health")
        elif auth != f"Bearer {TOKEN}":
            bad.append(f"no token on {self.path}")
        if self.path == "/constitution":
            seen.add(self.path)
            data = b"# The x0x Constitution\n## The Four Laws of Intelligent Coexistence\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/markdown; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        body = reply(self.path)
        if body is None:
            bad.append(f"unexpected path {self.path}")
        seen.add(self.path)
        data = json.dumps(body or {}).encode()
        self.send_response(200 if body else 404)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def refuse(self):
        bad.append(f"{self.command} {self.path}")
        self.send_error(405)

    do_POST = do_PUT = do_PATCH = do_DELETE = refuse

    def log_message(self, *args):
        pass


def check_exit(picture, run):
    """The app takes its own picture, then closes."""
    try:
        code = run.wait(timeout=120)
    except subprocess.TimeoutExpired:
        run.kill()
        bad.append(f"{picture.name}: still running after two minutes")
        return
    if code != 0:
        bad.append(f"{picture.name}: exit {code}")
    if not picture.is_file() or not picture.read_bytes().startswith(b"\x89PNG"):
        bad.append(f"{picture.name}: no picture")


def photograph(picture, run):
    """Takes the picture from outside, before the app closes itself at about 25 seconds."""
    time.sleep(22)
    if run.poll() is not None:
        bad.append(f"{picture.name}: the app stopped early, exit {run.returncode}")
        return
    colours = window_picture.save(run.pid, picture)
    if colours < 200:
        bad.append(f"{picture.name}: the window is blank or missing ({colours} colours)")
    run.kill()
    run.wait()


def main():
    program, out = str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory() as tmp:
        data = pathlib.Path(tmp, "x0x")
        data.mkdir()
        (data / "api.port").write_text(f"127.0.0.1:{server.server_port}")
        (data / "api-token").write_text(TOKEN)
        env = {**os.environ, "XDG_CONFIG_HOME": tmp}
        panes = [
            (out / "traffic.png", ["--traffic"]),
            (out / "messages.png", ["--messages"]),
            (out / "spaces.png", ["--spaces", "--card"]),
        ]
        for picture, _ in panes:
            picture.unlink(missing_ok=True)
        start = lambda picture, args: subprocess.Popen([program, str(data), *args, "--picture", str(picture)], env=env)
        if sys.platform == "darwin":
            for picture, run in [(picture, start(picture, args)) for picture, args in panes]:
                check_exit(picture, run)
        else:
            for picture, args in panes:
                photograph(picture, start(picture, args))
    if "/diagnostics/gossip" not in seen:
        bad.append("never read the traffic figures")
    if bad:
        sys.exit("smoke failed:\n  " + "\n  ".join(dict.fromkeys(bad)))
    print(f"smoke passed: {len(seen)} paths read, all GET; pictures in {out}")


main()
