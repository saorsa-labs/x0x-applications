"""Runs the packaged App Store against a fake loopback x0xd and saves a screenshot.

Usage: smoke.py PROGRAM OUT_DIR. Fails if the app does not start, sends anything but GET,
sends a bearer token on /health, skips the bearer token on authenticated endpoints, fails
to probe /health and /agent, or saves a missing/blank PNG.
Every name, id, and figure here is invented.
"""

import http.server
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

import window_picture

TOKEN = "app-store-smoke-token"
AGENT_ID = "a1" * 32
MACHINE_ID = "b1" * 32
REQUIRED_PATHS = ("/health", "/agent")
state_lock = threading.Lock()
bad = []
seen = set()


def required_paths_seen():
    with state_lock:
        return all(path in seen for path in REQUIRED_PATHS)


def reply(path):
    if path == "/health":
        return {"ok": True, "status": "healthy", "version": "0.67.2-smoke"}
    if path == "/agent":
        return {
            "agent_id": AGENT_ID,
            "machine_id": MACHINE_ID,
            "display_name": "Smoke Store",
            "human_name": None,
            "user_id": "d0" * 32,
        }
    if path == "/stores":
        return {"ok": True, "stores": []}
    if path == "/contacts":
        return {"ok": True, "contacts": []}
    if path == "/identity/revocations":
        return {"revocations": [], "unsendable_records": 0}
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
        body = reply(self.path)
        with state_lock:
            if self.path == "/health":
                if auth is not None:
                    bad.append("bearer token sent on unauthenticated /health")
            else:
                if auth != f"Bearer {TOKEN}":
                    bad.append(f"no token on {self.path}")
            if body is None:
                bad.append(f"unexpected path {self.path}")
        data = json.dumps(body or {}).encode()
        self.send_response(200 if body else 404)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        with state_lock:
            seen.add(self.path)

    def refuse(self):
        with state_lock:
            bad.append(f"{self.command} {self.path}")
        self.send_error(405)

    do_POST = do_PUT = do_PATCH = do_DELETE = refuse

    def log_message(self, *args):
        pass


def png_non_blank(picture):
    """Checks PNG signature and confirms the decoded scanlines are not a single flat colour."""
    raw = picture.read_bytes()
    if not raw.startswith(b"\x89PNG\r\n\x1a\n"):
        return False, "not a PNG file"
    pos = 8
    width = height = 0
    idat = bytearray()
    while pos + 8 <= len(raw):
        length, kind = struct.unpack(">I4s", raw[pos : pos + 8])
        data = raw[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR" and len(data) >= 8:
            width, height = struct.unpack(">II", data[:8])
        elif kind == b"IDAT":
            idat.extend(data)
        elif kind == b"IEND":
            break
    if width < 100 or height < 100:
        return False, f"unexpected dimensions {width}x{height}"
    pixels = zlib.decompress(bytes(idat))
    sample = set(pixels[::97])
    if len(sample) < 8:
        return False, f"image appears blank ({len(sample)} distinct sampled byte values)"
    return True, f"{width}x{height}, {len(sample)} sampled byte values"


def check_exit(picture, run):
    """On macOS the app saves its own screenshot and exits."""
    try:
        code = run.wait(timeout=60)
    except subprocess.TimeoutExpired:
        run.kill()
        with state_lock:
            bad.append(f"{picture.name}: still running after 60 seconds")
        return
    if code != 0:
        with state_lock:
            bad.append(f"{picture.name}: exit {code}")
    if not picture.is_file():
        with state_lock:
            bad.append(f"{picture.name}: no picture written")
        return
    ok, detail = png_non_blank(picture)
    if not ok:
        with state_lock:
            bad.append(f"{picture.name}: {detail}")


def photograph(picture, run):
    """On Linux/Windows capture a non-blank window frame and keep running until /health and /agent are probed (up to ~30s total)."""
    deadline = time.monotonic() + 30.0
    last_colours = 0
    last_detail = "no frame captured"
    captured = False
    try:
        time.sleep(1.0)
        while time.monotonic() < deadline:
            if run.poll() is not None:
                with state_lock:
                    bad.append(f"{picture.name}: app stopped early, exit {run.returncode}")
                return
            try:
                colours = window_picture.save(run.pid, picture)
            except (OSError, subprocess.CalledProcessError) as exc:
                last_colours = 0
                last_detail = str(exc)
                time.sleep(0.5)
                continue
            last_colours = colours
            if colours > 1 and picture.is_file():
                ok, detail = png_non_blank(picture)
                last_detail = detail
                if ok:
                    captured = True
                    break
            else:
                last_detail = f"only {colours} colour(s)"
            time.sleep(0.5)
        if not captured:
            with state_lock:
                bad.append(
                    f"{picture.name}: window is blank, too small, or missing after 30s "
                    f"({last_colours} colours; {last_detail})"
                )
        while captured and not required_paths_seen() and time.monotonic() < deadline:
            if run.poll() is not None:
                with state_lock:
                    bad.append(f"{picture.name}: app stopped early, exit {run.returncode}")
                return
            time.sleep(0.25)
    finally:
        if run.poll() is None:
            run.kill()
        run.wait()


def main():
    program = str(pathlib.Path(sys.argv[1]).resolve())
    out = pathlib.Path(sys.argv[2]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    picture = out / "app-store.png"
    picture.unlink(missing_ok=True)

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory() as tmp:
        data = pathlib.Path(tmp, "x0x")
        data.mkdir()
        (data / "api.port").write_text(f"127.0.0.1:{server.server_port}")
        (data / "api-token").write_text(TOKEN)
        env = {**os.environ, "XDG_CONFIG_HOME": tmp}
        run = subprocess.Popen([program, str(data), "--picture", str(picture)], env=env)
        if sys.platform == "darwin":
            check_exit(picture, run)
        else:
            photograph(picture, run)
        if (data / "app-store").exists():
            with state_lock:
                bad.append("passive --picture mode created app-store state directory")

    with state_lock:
        for required in REQUIRED_PATHS:
            if required not in seen:
                bad.append(f"never requested {required}")
        failures = list(dict.fromkeys(bad))
        seen_count = len(seen)
    if failures:
        sys.exit("smoke failed:\n  " + "\n  ".join(failures))
    print(f"smoke passed: {seen_count} paths read, bare /health verified, all GET; picture at {picture}")


main()
