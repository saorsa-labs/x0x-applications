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
import socket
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
WASM_SMOKE_ANT_ID = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
WASM_SMOKE_HOST = "xj4bnp4pahh6uqkbidpf3lrceoyagyndsylxvhfucd7wd4qacwwq.localhost"
WASM_SMOKE_SECRET = "X0X_SMOKE_DECOY_SECRET_8a7b6c5d"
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


def send_raw_http(port, raw_req):
    with socket.create_connection(("127.0.0.1", port), timeout=3.0) as sock:
        sock.settimeout(3.0)
        sock.sendall(raw_req.encode("ascii"))
        try:
            sock.shutdown(socket.SHUT_WR)
        except OSError:
            pass
        chunks = []
        while True:
            try:
                chunk = sock.recv(65536)
            except OSError:
                break
            if not chunk:
                break
            chunks.append(chunk)
    raw = b"".join(chunks)
    sep = raw.find(b"\r\n\r\n")
    if sep < 0:
        return raw.decode("latin-1"), b""
    return raw[: sep + 4].decode("latin-1"), raw[sep + 4 :]


def check_wasm_serve_helper(program):
    """Proves the real packaged app-store binary runs --wasm-serve-helper cleanly."""
    repo_root = pathlib.Path(__file__).resolve().parents[2]
    toy_dir = repo_root / "fixtures" / "wasm-web-toy"
    if not toy_dir.is_dir():
        return [f"missing wasm-web-toy fixture at {toy_dir}"]

    errs = []
    with tempfile.TemporaryDirectory() as tmp:
        fake_home = pathlib.Path(tmp, "fake-home")
        fake_home.mkdir()
        env = {
            "HOME": str(fake_home),
            "USERPROFILE": str(fake_home),
            "XDG_DATA_HOME": str(fake_home),
            "APPDATA": str(fake_home),
            "LOCALAPPDATA": str(fake_home),
            "X0X_API_TOKEN": WASM_SMOKE_SECRET,
            "X0X_WALLET_SECRET": WASM_SMOKE_SECRET,
        }
        for key in ("PATH", "SystemRoot", "SYSTEMROOT", "WINDIR", "windir", "LD_LIBRARY_PATH"):
            if key in os.environ:
                env[key] = os.environ[key]

        proc = subprocess.Popen(
            [
                program,
                "--wasm-serve-helper",
                "--bundle-dir",
                str(toy_dir),
                "--ant-id",
                WASM_SMOKE_ANT_ID,
                "--port",
                "0",
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=tmp,
            env=env,
        )
        ready_line = ""
        stderr_txt = ""
        try:
            # Bounded wait for single readiness line (never hang)
            line_box = []

            def read_line():
                if proc.stdout is not None:
                    line_box.append(proc.stdout.readline().decode("utf-8", errors="replace"))

            reader = threading.Thread(target=read_line, daemon=True)
            reader.start()
            reader.join(timeout=5.0)
            if not line_box or not line_box[0]:
                errs.append("wasm-serve-helper did not emit WASM_SERVE_READY within 5s")
            else:
                ready_line = line_box[0].strip()
                prefix = f"WASM_SERVE_READY http://{WASM_SMOKE_HOST}:"
                if not ready_line.startswith(prefix) or not ready_line.endswith("/"):
                    errs.append(f"unexpected readiness line: {ready_line!r}")
                elif "127.0.0.1" in ready_line or WASM_SMOKE_SECRET in ready_line:
                    errs.append("readiness line leaked 127.0.0.1 or secret")
                else:
                    port = int(ready_line[len(prefix) : -1])
                    host_hdr = f"{WASM_SMOKE_HOST}:{port}"
                    h_idx, b_idx = send_raw_http(port, f"GET / HTTP/1.1\r\nHost: {host_hdr}\r\n\r\n")
                    if not h_idx.startswith("HTTP/1.1 200 OK\r\n"):
                        errs.append(f"wasm-serve-helper GET / failed: {h_idx[:80]!r}")
                    if "Content-Security-Policy: default-src 'none';" not in h_idx:
                        errs.append("wasm-serve-helper missing CSP header")
                    if "Cross-Origin-Opener-Policy: same-origin\r\n" not in h_idx:
                        errs.append("wasm-serve-helper missing COOP header")
                    if "Server:" in h_idx:
                        errs.append("wasm-serve-helper emitted Server banner")
                    if b"app.js" not in b_idx:
                        errs.append("wasm-serve-helper GET / missing app.js reference")

                    h_wasm, b_wasm = send_raw_http(port, f"GET /app.wasm HTTP/1.1\r\nHost: {host_hdr}\r\n\r\n")
                    if not h_wasm.startswith("HTTP/1.1 200 OK\r\n") or b_wasm != b"\x00asm\x01\x00\x00\x00":
                        errs.append("wasm-serve-helper GET /app.wasm mismatch")

                    h_bad, _ = send_raw_http(port, f"GET / HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n\r\n")
                    if not h_bad.startswith("HTTP/1.1 421 Misdirected Request\r\n"):
                        errs.append(f"wasm-serve-helper failed to reject 127.0.0.1 Host: {h_bad[:80]!r}")

            if proc.stdin is not None:
                proc.stdin.close()
            try:
                code = proc.wait(timeout=5.0)
                if code != 0:
                    errs.append(f"wasm-serve-helper exited with code {code} on stdin EOF")
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3.0)
                errs.append("wasm-serve-helper did not exit within 5s after stdin EOF")
            if proc.stderr is not None:
                stderr_txt = proc.stderr.read().decode("utf-8", errors="replace")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=3.0)
            if proc.stdout is not None:
                proc.stdout.close()
            if proc.stderr is not None:
                proc.stderr.close()

        if WASM_SMOKE_SECRET in stderr_txt:
            errs.append("wasm-serve-helper leaked decoy secret to stderr")
        if list(fake_home.iterdir()):
            errs.append("wasm-serve-helper created files in isolated HOME")
    return errs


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

    helper_failures = check_wasm_serve_helper(program)
    with state_lock:
        for required in REQUIRED_PATHS:
            if required not in seen:
                bad.append(f"never requested {required}")
        bad.extend(helper_failures)
        failures = list(dict.fromkeys(bad))
        seen_count = len(seen)
    if failures:
        sys.exit("smoke failed:\n  " + "\n  ".join(failures))
    print(f"smoke passed: {seen_count} paths read, bare /health verified, all GET, --wasm-serve-helper verified; picture at {picture}")


main()
