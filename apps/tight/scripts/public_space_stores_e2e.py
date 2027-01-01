#!/usr/bin/env python3
"""Isolated two-daemon live E2E verification for Issue #98: Public Space Docs & Board stores.

Verifies the full two-node public Space (`signed_public`) Docs (`tight-docs`) and
Kanban Board (`tight-kanban`) flow against real `x0xd` daemons on loopback:
- Spawns isolated `tight-alice` (API 13711, P2P 13721) and `tight-bob` (API 13712, P2P 13722)
  with temp HOME/XDG/X0X_HOME dirs, per-node configs, and `--no-hard-coded-bootstrap`.
- Explicitly refuses to touch port 12700 (the user's live owner daemon).
- Connects Bob to Alice over loopback P2P, verifies `signed_public` policy on both nodes,
  connects Bob's and Alice's RFC 6455 `/ws` watchers FIRST (with `Authorization: Bearer` header,
  never `?token=`), opens `tight-docs` and `tight-kanban` with `group_signed` policy & idempotency,
  verifies Doc + Card create push sync (`kv:changed`), `writer.verified == True` and
  `writer.agent == alice_agent_id`, verifies delete propagation, and observes whether Alice's
  `/ws` receives local `kv:changed` events with `"local"` in `origins`.
- Uses Python 3 stdlib ONLY (zero third-party dependencies).
- Intended to run on studio1 (multi-node E2E). Cleans up groups, WS, daemons, and temp dirs
  in a `finally` block.
"""
from __future__ import annotations

import base64
import hashlib
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

ALICE_PORT = 13711
BOB_PORT = 13712
ALICE_P2P_PORT = 13721
BOB_P2P_PORT = 13722
FORBIDDEN_PORTS = {12700}

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
WS_MAX_PAYLOAD_BYTES = 16 * 1024 * 1024
WS_TIMEOUT_S = 15.0
LOCAL_WS_TIMEOUT_S = 5.0
SYNC_SETTLE_S = 10.0


def find_x0xd() -> str:
    env_bin = os.environ.get("X0XD_BIN", "").strip()
    if env_bin and Path(env_bin).is_file() and os.access(env_bin, os.X_OK):
        return env_bin
    found = shutil.which("x0xd")
    if found:
        return found
    for cand in [
        "/opt/homebrew/bin/x0xd",
        "/usr/local/bin/x0xd",
        str(Path.home() / ".local/bin/x0xd"),
        str(Path.home() / ".cargo/bin/x0xd"),
    ]:
        if Path(cand).is_file() and os.access(cand, os.X_OK):
            return cand
    raise FileNotFoundError("x0xd binary not found in X0XD_BIN, PATH, or standard locations")


def assert_port_free(port: int, check_udp: bool = False) -> None:
    if port in FORBIDDEN_PORTS:
        raise RuntimeError(f"Refusing to use forbidden port {port}")
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        if s.connect_ex(("127.0.0.1", port)) == 0:
            raise RuntimeError(f"TCP port {port} is already in use")
    if check_udp:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
            try:
                u.bind(("127.0.0.1", port))
            except OSError as exc:
                raise RuntimeError(f"UDP port {port} is already in use ({exc})") from exc


def http_req(
    port: int,
    method: str,
    path: str,
    token: str | None = None,
    body: dict[str, Any] | None = None,
    timeout: float = 10.0,
) -> tuple[int, dict[str, Any] | list[Any] | str]:
    if port in FORBIDDEN_PORTS:
        raise RuntimeError(f"Refusing to send HTTP request to forbidden port {port}")
    url = f"http://127.0.0.1:{port}{path}"
    headers: dict[str, str] = {"Accept": "application/json"}
    data = None
    if token:
        headers["Authorization"] = f"Bearer {token}"
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", errors="replace")
            if not raw.strip():
                return resp.status, {}
            try:
                return resp.status, json.loads(raw)
            except json.JSONDecodeError:
                return resp.status, raw
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8", errors="replace")
        try:
            return e.code, json.loads(raw)
        except json.JSONDecodeError:
            return e.code, raw


def wait_health(port: int, timeout_s: float = 25.0) -> dict[str, Any]:
    deadline = time.monotonic() + timeout_s
    last_err = ""
    while time.monotonic() < deadline:
        try:
            code, payload = http_req(port, "GET", "/health", timeout=2.0)
            if code == 200 and isinstance(payload, dict) and payload.get("ok"):
                return payload
        except Exception as e:
            last_err = str(e)
        time.sleep(0.25)
    raise RuntimeError(f"x0xd on port {port} did not become healthy within {timeout_s}s ({last_err})")


def find_token(node_root: Path, data_dir: Path, name: str) -> str:
    candidates = [
        data_dir / "api-token",
        data_dir / f"{name}.api-token",
        node_root / "Library/Application Support/x0x" / f"{name}.api-token",
        node_root / "Library/Application Support/x0x/api-token",
        node_root / ".local/share/x0x" / f"{name}.api-token",
        node_root / ".local/share/x0x/api-token",
        node_root / ".x0x" / f"{name}.api-token",
        node_root / ".x0x/api-token",
    ]
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline:
        for p in candidates:
            if p.is_file():
                tok = p.read_text(encoding="utf-8").strip()
                if tok:
                    return tok
        for search_root in (data_dir, node_root):
            if search_root.is_dir():
                for p in search_root.rglob("*api-token*"):
                    if p.is_file():
                        tok = p.read_text(encoding="utf-8").strip()
                        if tok:
                            return tok
        time.sleep(0.2)
    raise RuntimeError(f"api-token not found under {node_root}")


def extract_store_keys(payload: dict[str, Any] | list[Any] | str) -> list[str]:
    """Extracts key names from `GET /stores/:id/keys`, supporting object rows `{"key": ...}` or strings."""
    items: list[Any]
    if isinstance(payload, dict):
        raw_keys = payload.get("keys", [])
        items = raw_keys if isinstance(raw_keys, list) else []
    elif isinstance(payload, list):
        items = payload
    else:
        return []
    out: list[str] = []
    for entry in items:
        if isinstance(entry, str):
            out.append(entry)
        elif isinstance(entry, dict) and isinstance(entry.get("key"), str):
            out.append(entry["key"])
    return out


def get_group_confidentiality(
    port: int,
    token: str,
    group_id: str,
) -> tuple[int, str | None, dict[str, Any] | list[Any] | str]:
    code, resp = http_req(port, "GET", f"/groups/{group_id}", token)
    if code == 200 and isinstance(resp, dict):
        policy = resp.get("policy")
        if isinstance(policy, dict) and isinstance(policy.get("confidentiality"), str):
            return code, policy["confidentiality"], resp
    return code, None, resp


class WsWatcher:
    """Lightweight Python-stdlib RFC 6455 WebSocket client for `x0xd` `GET /ws`.

    Authenticates strictly via `Authorization: Bearer <token>` HTTP upgrade header
    (never `?token=` in the URL), automatically replies to Ping with Pong, and records
    decoded JSON frames (`kv:changed`, `resync`, `lagged`, `connected`, etc.) in a
    condition-variable queue for zero-poll waiting.
    """

    def __init__(
        self,
        port: int,
        token: str,
        path: str = "/ws",
        name: str = "ws-watcher",
    ) -> None:
        if port in FORBIDDEN_PORTS:
            raise RuntimeError(f"Refusing to open WebSocket to forbidden port {port}")
        if not token:
            raise ValueError("WsWatcher requires a non-empty bearer token")
        self._port = port
        self._token = token
        self._path = path
        self.name = name
        self._sock: socket.socket | None = None
        self._buf = bytearray()
        self._send_lock = threading.Lock()
        self._cond = threading.Condition()
        self._events: list[tuple[float, dict[str, Any]]] = []
        self._thread: threading.Thread | None = None
        self._closing = False
        self.closed = False
        self.error: str | None = None
        self.connected_frame: dict[str, Any] | None = None
        self.kv_changed_count = 0
        self.resync_count = 0
        self.ping_count = 0

    def connect(self, timeout: float = 10.0) -> dict[str, Any] | None:
        sock = socket.create_connection(("127.0.0.1", self._port), timeout=timeout)
        sock.settimeout(timeout)
        sec_key = base64.b64encode(os.urandom(16)).decode("ascii")
        expected_accept = base64.b64encode(
            hashlib.sha1((sec_key + WS_GUID).encode("ascii")).digest()
        ).decode("ascii")

        req_lines = [
            f"GET {self._path} HTTP/1.1",
            f"Host: 127.0.0.1:{self._port}",
            "Upgrade: websocket",
            "Connection: Upgrade",
            f"Sec-WebSocket-Key: {sec_key}",
            "Sec-WebSocket-Version: 13",
            f"Authorization: Bearer {self._token}",
            "",
            "",
        ]
        sock.sendall("\r\n".join(req_lines).encode("ascii"))

        raw = bytearray()
        header_end = -1
        while header_end == -1:
            chunk = sock.recv(4096)
            if not chunk:
                sock.close()
                raise RuntimeError("EOF during WebSocket HTTP upgrade handshake")
            raw.extend(chunk)
            header_end = raw.find(b"\r\n\r\n")
            if len(raw) > 65536:
                sock.close()
                raise RuntimeError("WebSocket upgrade response headers exceeded 64 KiB")

        header_bytes = bytes(raw[:header_end])
        leftover = raw[header_end + 4 :]
        lines = header_bytes.decode("iso-8859-1").split("\r\n")
        status_line = lines[0] if lines else ""
        parts = status_line.split(" ", 2)
        if len(parts) < 2 or parts[1] != "101":
            sock.close()
            raise RuntimeError(f"WebSocket upgrade failed: {status_line!r}")

        headers: dict[str, str] = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                headers[k.strip().lower()] = v.strip()

        got_accept = headers.get("sec-websocket-accept", "")
        if got_accept != expected_accept:
            sock.close()
            raise RuntimeError(
                f"WebSocket Sec-WebSocket-Accept mismatch: expected {expected_accept!r}, got {got_accept!r}"
            )

        # Switch to short read timeout so close() unwinds cleanly without blocking forever.
        sock.settimeout(0.5)
        self._sock = sock
        self._buf = bytearray(leftover)
        self._thread = threading.Thread(target=self._reader_loop, name=self.name, daemon=True)
        self._thread.start()

        # Briefly wait for optional initial `connected` frame from x0xd.
        deadline = time.monotonic() + 2.0
        with self._cond:
            while self.connected_frame is None and not self.closed:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                self._cond.wait(timeout=remaining)
        return self.connected_frame

    def _recv_exact(self, n: int) -> bytes:
        assert self._sock is not None
        while len(self._buf) < n:
            if self._closing:
                raise EOFError("closing")
            try:
                chunk = self._sock.recv(max(4096, n - len(self._buf)))
            except socket.timeout:
                continue
            if not chunk:
                raise EOFError("WebSocket peer closed connection")
            self._buf.extend(chunk)
        out = bytes(self._buf[:n])
        del self._buf[:n]
        return out

    def _send_frame(self, opcode: int, payload: bytes = b"") -> None:
        sock = self._sock
        if sock is None:
            return
        n = len(payload)
        b0 = 0x80 | (opcode & 0x0F)
        if n < 126:
            header = struct.pack("!BB", b0, 0x80 | n)
        elif n < 65536:
            header = struct.pack("!BBH", b0, 0x80 | 126, n)
        else:
            header = struct.pack("!BBQ", b0, 0x80 | 127, n)
        mask = os.urandom(4)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        with self._send_lock:
            sock.sendall(header + mask + masked)

    def send_text(self, text: str) -> None:
        self._send_frame(0x1, text.encode("utf-8"))

    def _reader_loop(self) -> None:
        frag_opcode: int | None = None
        frag_chunks: list[bytes] = []
        try:
            while not self._closing:
                hdr = self._recv_exact(2)
                b0, b1 = hdr[0], hdr[1]
                fin = bool(b0 & 0x80)
                opcode = b0 & 0x0F
                masked = bool(b1 & 0x80)
                length = b1 & 0x7F
                if length == 126:
                    length = struct.unpack("!H", self._recv_exact(2))[0]
                elif length == 127:
                    length = struct.unpack("!Q", self._recv_exact(8))[0]
                if length > WS_MAX_PAYLOAD_BYTES:
                    raise RuntimeError(f"WebSocket frame too large ({length} bytes)")
                mask_key = self._recv_exact(4) if masked else b""
                payload = self._recv_exact(length) if length > 0 else b""
                if masked and payload:
                    payload = bytes(b ^ mask_key[i & 3] for i, b in enumerate(payload))

                # Control frames (RFC 6455 §5.5) may be interleaved inside fragmented messages.
                if opcode == 0x9:  # Ping -> Pong
                    self.ping_count += 1
                    try:
                        self._send_frame(0xA, payload)
                    except OSError:
                        break
                    continue
                if opcode == 0xA:  # Pong
                    continue
                if opcode == 0x8:  # Close
                    if not self._closing:
                        try:
                            self._send_frame(0x8, payload[:2])
                        except OSError:
                            pass
                    break

                if opcode == 0x0:  # Continuation
                    if frag_opcode is None:
                        continue
                    frag_chunks.append(payload)
                    if not fin:
                        continue
                    full_payload = b"".join(frag_chunks)
                    msg_opcode = frag_opcode
                    frag_opcode = None
                    frag_chunks = []
                elif opcode in (0x1, 0x2):
                    if not fin:
                        frag_opcode = opcode
                        frag_chunks = [payload]
                        continue
                    full_payload = payload
                    msg_opcode = opcode
                else:
                    continue

                if msg_opcode == 0x1:
                    text = full_payload.decode("utf-8", errors="replace")
                    try:
                        obj = json.loads(text)
                    except json.JSONDecodeError:
                        continue
                    if isinstance(obj, dict):
                        self._record_event(obj)
        except EOFError:
            pass
        except OSError as exc:
            if not self._closing:
                self.error = str(exc)
        except Exception as exc:
            if not self._closing:
                self.error = str(exc)
        finally:
            with self._cond:
                self.closed = True
                self._cond.notify_all()

    def _record_event(self, frame: dict[str, Any]) -> None:
        now = time.monotonic()
        ftype = frame.get("type")
        data = frame.get("data")
        is_lagged = frame.get("lagged") is True or (
            isinstance(data, dict) and data.get("lagged") is True
        )
        with self._cond:
            if ftype == "connected" and self.connected_frame is None:
                self.connected_frame = frame
            if ftype == "kv:changed":
                self.kv_changed_count += 1
            if ftype == "resync" or is_lagged:
                self.resync_count += 1
            self._events.append((now, frame))
            self._cond.notify_all()

    def mark(self) -> int:
        with self._cond:
            return len(self._events)

    @staticmethod
    def _matches_kv_or_resync(frame: dict[str, Any], store_ids: set[str]) -> str | None:
        ftype = frame.get("type")
        data = frame.get("data")
        if ftype == "kv:changed":
            sid = None
            if isinstance(data, dict) and isinstance(data.get("store_id"), str):
                sid = data["store_id"]
            elif isinstance(frame.get("store_id"), str):
                sid = frame["store_id"]
            if sid in store_ids:
                return "kv:changed"
        if ftype == "resync" or frame.get("lagged") is True or (
            isinstance(data, dict) and data.get("lagged") is True
        ):
            return "resync/lagged"
        return None

    def wait_for_kv_changed(
        self,
        store_ids: set[str],
        since: int = 0,
        timeout: float = WS_TIMEOUT_S,
    ) -> tuple[bool, str, dict[str, Any] | None]:
        """Waits for a `kv:changed` matching `store_ids` (or a `resync`/`lagged` frame)."""
        deadline = time.monotonic() + max(0.0, timeout)
        scan_idx = since
        with self._cond:
            while True:
                while scan_idx < len(self._events):
                    _, frame = self._events[scan_idx]
                    scan_idx += 1
                    kind = self._matches_kv_or_resync(frame, store_ids)
                    if kind is not None:
                        return True, kind, frame
                if self.closed:
                    return False, f"closed({self.error or 'eof'})", None
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    return False, "timeout", None
                self._cond.wait(timeout=remaining)

    def close(self) -> None:
        self._closing = True
        sock = self._sock
        if sock is not None:
            try:
                self._send_frame(0x8, struct.pack("!H", 1000))
            except OSError:
                pass
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                sock.close()
            except OSError:
                pass
            self._sock = None
        if self._thread is not None and self._thread.is_alive():
            self._thread.join(timeout=2.0)


def extract_kv_origins(frame: dict[str, Any] | None) -> tuple[list[str] | None, bool]:
    """Extracts `origins` from a `kv:changed` frame and reports whether `"local"` is included."""
    if not isinstance(frame, dict):
        return None, False
    raw_origins: Any = None
    data = frame.get("data")
    if isinstance(data, dict) and data.get("origins") is not None:
        raw_origins = data.get("origins")
    elif frame.get("origins") is not None:
        raw_origins = frame.get("origins")
    if isinstance(raw_origins, list):
        origins = [str(o) for o in raw_origins]
        return origins, ("local" in origins)
    if isinstance(raw_origins, str):
        return [raw_origins], (raw_origins == "local")
    return None, False


def wait_and_record_alice_local_kv(
    alice_ws: WsWatcher,
    observations: list[dict[str, Any]],
    label: str,
    store_ids: set[str],
    since: int,
    timeout: float = LOCAL_WS_TIMEOUT_S,
) -> tuple[dict[str, Any], str]:
    """Waits briefly for Alice's `/ws` `kv:changed`, records it without failing, and formats detail."""
    arrived, kind, frame = alice_ws.wait_for_kv_changed(store_ids, since=since, timeout=timeout)
    received_kv = arrived and kind == "kv:changed"
    origins, has_local = extract_kv_origins(frame) if received_kv else (None, False)
    record: dict[str, Any] = {
        "label": label,
        "arrived": arrived,
        "kind": kind,
        "received_kv_changed": received_kv,
        "origins": origins,
        "has_local": has_local,
    }
    observations.append(record)
    if received_kv:
        detail = f"alice_ws=kv:changed(origins={origins!r}, has_local={has_local})"
    else:
        detail = f"alice_ws={kind}(has_local=False)"
    return record, detail


def format_ws_outcome(arrived: bool, kind: str, frame: dict[str, Any] | None) -> str:
    if not arrived:
        return f"ws={kind}"
    if kind == "kv:changed" and isinstance(frame, dict):
        data = frame.get("data") if isinstance(frame.get("data"), dict) else {}
        sid = data.get("store_id") or frame.get("store_id") or "?"
        origins, _ = extract_kv_origins(frame)
        short_sid = sid if len(str(sid)) <= 28 else f"{str(sid)[:25]}..."
        return f"ws=kv:changed(store_id={short_sid}, origins={origins})"
    return f"ws={kind}"


def run_step(results: list[tuple[str, str, str]], name: str, fn) -> bool:
    try:
        detail = fn()
        results.append((name, "PASS", str(detail)))
        print(f"  [PASS] {name}: {detail}")
        return True
    except Exception as e:
        results.append((name, "FAIL", str(e)))
        print(f"  [FAIL] {name}: {e}")
        return False


def write_node_config(
    cfg_path: Path,
    network_id: str,
    instance_name: str,
    api_port: int,
    p2p_port: int,
    data_dir: Path,
    bootstrap_peers: list[str],
) -> None:
    peers_toml = ", ".join(json.dumps(p) for p in bootstrap_peers)
    content = "\n".join(
        [
            f"network_id = {json.dumps(network_id)}",
            f"instance_name = {json.dumps(instance_name)}",
            "mdns_enabled = false",
            "port_mapping_enabled = false",
            f'bind_address = "127.0.0.1:{p2p_port}"',
            f'api_address = "127.0.0.1:{api_port}"',
            f"data_dir = {json.dumps(str(data_dir))}",
            f"identity_dir = {json.dumps(str(data_dir / 'identity'))}",
            'log_level = "info"',
            f"bootstrap_peers = [{peers_toml}]",
            "",
        ]
    )
    cfg_path.write_text(content, encoding="utf-8")


def main() -> int:
    x0xd = find_x0xd()
    assert_port_free(ALICE_PORT)
    assert_port_free(BOB_PORT)
    assert_port_free(ALICE_P2P_PORT, check_udp=True)
    assert_port_free(BOB_P2P_PORT, check_udp=True)

    root = Path(tempfile.mkdtemp(prefix="tight-pub-stores-e2e-"))
    alice_home = root / "alice"
    bob_home = root / "bob"
    alice_data = alice_home / "data"
    bob_data = bob_home / "data"
    logs_dir = root / "logs"
    for d in (alice_home, bob_home, alice_data, bob_data, logs_dir):
        d.mkdir(parents=True, exist_ok=True)

    net_id = f"tight-pub-stores-e2e-{os.getpid()}-{int(time.time())}"
    alice_cfg = root / "x0x-alice.toml"
    bob_cfg = root / "x0x-bob.toml"
    write_node_config(
        alice_cfg,
        network_id=net_id,
        instance_name="tight-alice",
        api_port=ALICE_PORT,
        p2p_port=ALICE_P2P_PORT,
        data_dir=alice_data,
        bootstrap_peers=[],
    )
    write_node_config(
        bob_cfg,
        network_id=net_id,
        instance_name="tight-bob",
        api_port=BOB_PORT,
        p2p_port=BOB_P2P_PORT,
        data_dir=bob_data,
        bootstrap_peers=[f"127.0.0.1:{ALICE_P2P_PORT}"],
    )

    procs: list[subprocess.Popen[bytes]] = []
    log_files: list[Any] = []
    created_groups: list[tuple[int, str, str]] = []
    results: list[tuple[str, str, str]] = []
    alice_local_observations: list[dict[str, Any]] = []
    alice_ws: WsWatcher | None = None
    bob_ws: WsWatcher | None = None

    def spawn_daemon(name: str, home: Path, cfg_path: Path) -> subprocess.Popen[bytes]:
        env = os.environ.copy()
        env["HOME"] = str(home)
        env["XDG_DATA_HOME"] = str(home / ".local/share")
        env["XDG_CONFIG_HOME"] = str(home / ".config")
        env["X0X_HOME"] = str(home / ".x0x")
        log_f = open(logs_dir / f"{name}.log", "wb")
        log_files.append(log_f)
        p = subprocess.Popen(
            [
                x0xd,
                "--config",
                str(cfg_path),
                "--no-hard-coded-bootstrap",
                "--disable-peer-cache",
                "--skip-update-check",
            ],
            env=env,
            stdout=log_f,
            stderr=subprocess.STDOUT,
        )
        procs.append(p)
        return p

    try:
        print(f"Using x0xd: {x0xd}")
        spawn_daemon("tight-alice", alice_home, alice_cfg)
        ah = wait_health(ALICE_PORT)
        spawn_daemon("tight-bob", bob_home, bob_cfg)
        bh = wait_health(BOB_PORT)

        a_tok = find_token(alice_home, alice_data, "tight-alice")
        b_tok = find_token(bob_home, bob_data, "tight-bob")
        print(
            f"Alice healthy (port {ALICE_PORT}): v{ah.get('version')} | "
            f"Bob healthy (port {BOB_PORT}): v{bh.get('version')}"
        )

        code, a_me = http_req(ALICE_PORT, "GET", "/agent", a_tok)
        assert code == 200 and isinstance(a_me, dict), (code, a_me)
        code, b_me = http_req(BOB_PORT, "GET", "/agent", b_tok)
        assert code == 200 and isinstance(b_me, dict), (code, b_me)
        a_id = str(a_me["agent_id"])
        b_id = str(b_me["agent_id"])
        assert len(a_id) == 64 and len(b_id) == 64 and a_id != b_id, (a_id, b_id)

        # 1. Connect Bob to Alice via loopback bootstrap + signed card import
        def test_connect_peers() -> str:
            c_ac, a_card = http_req(
                ALICE_PORT, "GET", "/agent/card?include_local_addresses=true", a_tok
            )
            c_bc, b_card = http_req(
                BOB_PORT, "GET", "/agent/card?include_local_addresses=true", b_tok
            )
            if c_ac == 200 and isinstance(a_card, dict) and isinstance(a_card.get("link"), str):
                http_req(
                    BOB_PORT,
                    "POST",
                    "/agent/card/import",
                    b_tok,
                    {"card": a_card["link"], "trust_level": "trusted"},
                )
            if c_bc == 200 and isinstance(b_card, dict) and isinstance(b_card.get("link"), str):
                http_req(
                    ALICE_PORT,
                    "POST",
                    "/agent/card/import",
                    a_tok,
                    {"card": b_card["link"], "trust_level": "trusted"},
                )

            # Ensure mutual trust on contacts for clean mesh interaction.
            http_req(ALICE_PORT, "PATCH", f"/contacts/{b_id}", a_tok, {"trust_level": "trusted"})
            http_req(BOB_PORT, "PATCH", f"/contacts/{a_id}", b_tok, {"trust_level": "trusted"})

            deadline = time.monotonic() + 30.0
            a_peers = 0
            b_peers = 0
            while time.monotonic() < deadline:
                ca, pa = http_req(ALICE_PORT, "GET", "/peers", a_tok, timeout=3.0)
                cb, pb = http_req(BOB_PORT, "GET", "/peers", b_tok, timeout=3.0)
                a_peers = len(pa.get("peers", [])) if ca == 200 and isinstance(pa, dict) else 0
                b_peers = len(pb.get("peers", [])) if cb == 200 and isinstance(pb, dict) else 0
                if a_peers >= 1 and b_peers >= 1:
                    return f"alice_peers={a_peers}, bob_peers={b_peers}"
                time.sleep(0.4)
            raise AssertionError(
                f"Alice and Bob did not connect within 30s (alice_peers={a_peers}, bob_peers={b_peers})"
            )

        run_step(results, "mesh.connect_bob_to_alice", test_connect_peers)

        # 2. Alice creates public Space, adds Bob, verifies signed_public on both nodes
        pub_gid = ""

        def test_public_space_and_policy() -> str:
            nonlocal pub_gid
            c, g = http_req(
                ALICE_PORT,
                "POST",
                "/groups",
                a_tok,
                {
                    "name": "tight-e2e-public-stores-98",
                    "description": "Issue #98 two-node public Space Docs & Board E2E",
                    "preset": "public_open",
                },
            )
            assert c in (200, 201) and isinstance(g, dict), (c, g)
            pub_gid = str(g.get("group_id") or g.get("id") or "")
            assert len(pub_gid) == 64, f"invalid group_id: {g}"
            created_groups.append((ALICE_PORT, a_tok, pub_gid))

            c_a, conf_a, raw_a = get_group_confidentiality(ALICE_PORT, a_tok, pub_gid)
            assert c_a == 200 and conf_a == "signed_public", (
                f"Alice GET /groups/{pub_gid} expected signed_public, got HTTP {c_a} conf={conf_a!r} body={raw_a}"
            )

            c_add, r_add = http_req(
                ALICE_PORT,
                "POST",
                f"/groups/{pub_gid}/members",
                a_tok,
                {"agent_id": b_id},
            )
            assert c_add in (200, 201), f"Alice POST /groups/{pub_gid}/members failed: {c_add} {r_add}"

            join_path = "add_member"
            deadline = time.monotonic() + 8.0
            conf_b: str | None = None
            last_b: Any = None
            while time.monotonic() < deadline:
                c_b, conf_b, last_b = get_group_confidentiality(BOB_PORT, b_tok, pub_gid)
                if c_b == 200 and conf_b == "signed_public":
                    break
                time.sleep(0.35)

            if conf_b != "signed_public":
                # Fallback: mint an invite on Alice and join on Bob so Bob imports the group card.
                c_inv, inv_r = http_req(
                    ALICE_PORT,
                    "POST",
                    f"/groups/{pub_gid}/invite",
                    a_tok,
                    {"expiry_secs": 3600},
                )
                assert c_inv in (200, 201) and isinstance(inv_r, dict), (c_inv, inv_r)
                link = str(inv_r.get("invite_link") or inv_r.get("invite") or "").strip()
                assert link.startswith("x0x://invite/"), f"unexpected invite reply: {inv_r}"
                c_join, join_r = http_req(
                    BOB_PORT,
                    "POST",
                    "/groups/join",
                    b_tok,
                    {"invite": link},
                )
                assert c_join in (200, 201, 202), f"Bob POST /groups/join failed: {c_join} {join_r}"
                join_path = "add_member+invite_join"
                deadline = time.monotonic() + 15.0
                while time.monotonic() < deadline:
                    c_b, conf_b, last_b = get_group_confidentiality(BOB_PORT, b_tok, pub_gid)
                    if c_b == 200 and conf_b == "signed_public":
                        break
                    time.sleep(0.35)

            assert conf_b == "signed_public", (
                f"Bob GET /groups/{pub_gid} expected signed_public, got conf={conf_b!r} body={last_b}"
            )
            created_groups.append((BOB_PORT, b_tok, pub_gid))
            return f"group={pub_gid[:8]} alice=signed_public bob=signed_public via={join_path}"

        run_step(results, "space.create_public_and_verify_policy", test_public_space_and_policy)

        # 3. Start watching Bob's and Alice's /ws FIRST (before opening stores, matching Tight's WS-first design)
        def test_bob_ws_connect_first() -> str:
            nonlocal bob_ws
            bob_ws = WsWatcher(BOB_PORT, b_tok, path="/ws", name="bob-ws-watcher")
            conn = bob_ws.connect(timeout=10.0)
            assert not bob_ws.closed, f"Bob /ws closed immediately: {bob_ws.error}"
            sess = conn.get("session_id") if isinstance(conn, dict) else None
            return f"connected via Authorization: Bearer (session_id={sess!r})"

        run_step(results, "ws.bob_connect_before_stores", test_bob_ws_connect_first)

        def test_alice_ws_connect_first() -> str:
            nonlocal alice_ws
            alice_ws = WsWatcher(ALICE_PORT, a_tok, path="/ws", name="alice-ws-watcher")
            conn = alice_ws.connect(timeout=10.0)
            assert not alice_ws.closed, f"Alice /ws closed immediately: {alice_ws.error}"
            sess = conn.get("session_id") if isinstance(conn, dict) else None
            return f"connected via Authorization: Bearer (session_id={sess!r})"

        run_step(results, "ws.alice_connect_before_stores", test_alice_ws_connect_first)

        # 4. Bob opens tight-docs & tight-kanban, asserts policy == group_signed and HTTP 200 idempotency
        bob_docs_topic = ""
        bob_docs_store_id = ""
        bob_board_topic = ""
        bob_board_store_id = ""

        def test_bob_open_stores_idempotent() -> str:
            nonlocal bob_docs_topic, bob_docs_store_id, bob_board_topic, bob_board_store_id
            assert pub_gid, "public group not created"

            c1, d1 = http_req(
                BOB_PORT, "POST", f"/groups/{pub_gid}/stores", b_tok, {"name": "tight-docs"}
            )
            assert c1 in (200, 201) and isinstance(d1, dict), (c1, d1)
            bob_docs_topic = str(d1.get("id") or d1.get("topic") or "")
            bob_docs_store_id = str(d1.get("store_id") or "")
            assert bob_docs_topic, f"missing store id in Bob tight-docs reply: {d1}"
            assert d1.get("policy") == "group_signed", f"expected group_signed, got {d1}"

            # Idempotency check: second POST must return HTTP 200 with the exact same id.
            c1_dup, d1_dup = http_req(
                BOB_PORT, "POST", f"/groups/{pub_gid}/stores", b_tok, {"name": "tight-docs"}
            )
            assert c1_dup == 200 and isinstance(d1_dup, dict), (
                f"expected HTTP 200 on idempotent tight-docs open, got {c1_dup} {d1_dup}"
            )
            d1_dup_id = str(d1_dup.get("id") or d1_dup.get("topic") or "")
            assert d1_dup_id == bob_docs_topic, f"id mismatch: {d1_dup_id!r} != {bob_docs_topic!r}"
            assert d1_dup.get("policy") == "group_signed", d1_dup

            c2, k1 = http_req(
                BOB_PORT, "POST", f"/groups/{pub_gid}/stores", b_tok, {"name": "tight-kanban"}
            )
            assert c2 in (200, 201) and isinstance(k1, dict), (c2, k1)
            bob_board_topic = str(k1.get("id") or k1.get("topic") or "")
            bob_board_store_id = str(k1.get("store_id") or "")
            assert bob_board_topic, f"missing store id in Bob tight-kanban reply: {k1}"
            assert k1.get("policy") == "group_signed", f"expected group_signed, got {k1}"

            c2_dup, k1_dup = http_req(
                BOB_PORT, "POST", f"/groups/{pub_gid}/stores", b_tok, {"name": "tight-kanban"}
            )
            assert c2_dup == 200 and isinstance(k1_dup, dict), (
                f"expected HTTP 200 on idempotent tight-kanban open, got {c2_dup} {k1_dup}"
            )
            k1_dup_id = str(k1_dup.get("id") or k1_dup.get("topic") or "")
            assert k1_dup_id == bob_board_topic, f"id mismatch: {k1_dup_id!r} != {bob_board_topic!r}"
            assert k1_dup.get("policy") == "group_signed", k1_dup

            return (
                f"docs={bob_docs_topic[:28]}... board={bob_board_topic[:28]}... "
                f"policy=group_signed idempotent=200"
            )

        run_step(results, "stores.bob_open_and_idempotency", test_bob_open_stores_idempotent)

        # 5. Alice opens tight-docs & tight-kanban and asserts derived store IDs match Bob's
        alice_docs_topic = ""
        alice_docs_store_id = ""
        alice_board_topic = ""
        alice_board_store_id = ""

        def test_alice_open_stores_match() -> str:
            nonlocal alice_docs_topic, alice_docs_store_id, alice_board_topic, alice_board_store_id
            assert pub_gid and bob_docs_topic and bob_board_topic

            ca_d, ad = http_req(
                ALICE_PORT, "POST", f"/groups/{pub_gid}/stores", a_tok, {"name": "tight-docs"}
            )
            assert ca_d in (200, 201) and isinstance(ad, dict), (ca_d, ad)
            alice_docs_topic = str(ad.get("id") or ad.get("topic") or "")
            alice_docs_store_id = str(ad.get("store_id") or "")
            assert ad.get("policy") == "group_signed", ad
            assert alice_docs_topic == bob_docs_topic, (
                f"tight-docs store id mismatch: alice={alice_docs_topic!r} bob={bob_docs_topic!r}"
            )

            ca_b, ab = http_req(
                ALICE_PORT, "POST", f"/groups/{pub_gid}/stores", a_tok, {"name": "tight-kanban"}
            )
            assert ca_b in (200, 201) and isinstance(ab, dict), (ca_b, ab)
            alice_board_topic = str(ab.get("id") or ab.get("topic") or "")
            alice_board_store_id = str(ab.get("store_id") or "")
            assert ab.get("policy") == "group_signed", ab
            assert alice_board_topic == bob_board_topic, (
                f"tight-kanban store id mismatch: alice={alice_board_topic!r} bob={bob_board_topic!r}"
            )

            return "Alice and Bob derived identical store IDs for tight-docs & tight-kanban"

        run_step(results, "stores.alice_open_and_match_ids", test_alice_open_stores_match)

        docs_ws_ids = {
            s for s in (bob_docs_topic, bob_docs_store_id, alice_docs_topic, alice_docs_store_id) if s
        }
        board_ws_ids = {
            s for s in (bob_board_topic, bob_board_store_id, alice_board_topic, alice_board_store_id) if s
        }
        enc_docs = urllib.parse.quote(bob_docs_topic, safe="")
        enc_board = urllib.parse.quote(bob_board_topic, safe="")

        doc_key = "doc-e2e-98"
        card_id = "k98"
        card_key = f"card-{card_id}"

        # 6. Doc create & push sync
        def test_doc_create_push_sync() -> str:
            assert bob_ws is not None and alice_ws is not None and bob_docs_topic
            ws_mark = bob_ws.mark()
            alice_mark = alice_ws.mark()
            now_ms = int(time.time() * 1000)
            doc_obj = {
                "id": doc_key,
                "title": "Issue 98 Public Space Runbook",
                "body": "Verified signed public Space doc synced from Alice to Bob.",
                "updated_ms": now_ms,
            }
            val_b64 = base64.b64encode(json.dumps(doc_obj).encode("utf-8")).decode("ascii")
            c_put, r_put = http_req(
                ALICE_PORT,
                "PUT",
                f"/stores/{enc_docs}/{urllib.parse.quote(doc_key, safe='')}",
                a_tok,
                {"value": val_b64},
            )
            assert c_put in (200, 201, 202), f"Alice PUT doc failed: {c_put} {r_put}"

            ws_ok, ws_kind, ws_frame = bob_ws.wait_for_kv_changed(
                docs_ws_ids, since=ws_mark, timeout=WS_TIMEOUT_S
            )
            ws_note = format_ws_outcome(ws_ok, ws_kind, ws_frame)
            _, alice_note = wait_and_record_alice_local_kv(
                alice_ws,
                alice_local_observations,
                "doc_put",
                docs_ws_ids,
                since=alice_mark,
                timeout=LOCAL_WS_TIMEOUT_S,
            )

            # Read keys on Bob (handling `keys` as list of objects `{"key": ...}`).
            keys: list[str] = []
            settle_deadline = time.monotonic() + SYNC_SETTLE_S
            while time.monotonic() < settle_deadline:
                c_k, r_k = http_req(BOB_PORT, "GET", f"/stores/{enc_docs}/keys", b_tok)
                assert c_k == 200, f"Bob GET doc keys failed: {c_k} {r_k}"
                keys = extract_store_keys(r_k)
                if doc_key in keys:
                    break
                time.sleep(0.3)
            assert doc_key in keys, f"{doc_key!r} missing from Bob's tight-docs keys={keys} ({ws_note})"

            c_g, r_g = http_req(
                BOB_PORT,
                "GET",
                f"/stores/{enc_docs}/{urllib.parse.quote(doc_key, safe='')}",
                b_tok,
            )
            assert c_g == 200 and isinstance(r_g, dict), f"Bob GET doc failed: {c_g} {r_g}"
            raw_b64 = r_g.get("value")
            assert isinstance(raw_b64, str) and raw_b64, f"missing value in Bob doc GET: {r_g}"
            decoded = json.loads(base64.b64decode(raw_b64).decode("utf-8"))
            assert decoded.get("title") == doc_obj["title"], (decoded, doc_obj)
            assert decoded.get("body") == doc_obj["body"], (decoded, doc_obj)

            writer = r_g.get("writer")
            assert isinstance(writer, dict), f"missing writer object in Bob doc GET: {r_g}"
            assert writer.get("verified") is True, f"expected writer.verified == True, got {writer}"
            assert writer.get("agent") == a_id, (
                f"expected writer.agent == {a_id}, got {writer.get('agent')!r}"
            )

            return (
                f"{ws_note}; {alice_note}; key={doc_key} title/body matched; "
                f"writer.verified=True agent={a_id[:8]}"
            )

        run_step(results, "docs.create_push_sync_and_writer_verify", test_doc_create_push_sync)

        # 7. Card create & push sync
        def test_card_create_push_sync() -> str:
            assert bob_ws is not None and alice_ws is not None and bob_board_topic
            ws_mark = bob_ws.mark()
            alice_mark = alice_ws.mark()
            now_ms = int(time.time() * 1000)
            card_obj = {
                "id": card_id,
                "title": "Ship public Space push sync (#98)",
                "body": "Card written by Alice and verified on Bob.",
                "col": "backlog",
                "assignee": "",
                "priority_high": False,
                "rev": 1,
                "updated_at_ms": now_ms,
                "deleted": False,
            }
            val_b64 = base64.b64encode(json.dumps(card_obj).encode("utf-8")).decode("ascii")
            c_put, r_put = http_req(
                ALICE_PORT,
                "PUT",
                f"/stores/{enc_board}/{urllib.parse.quote(card_key, safe='')}",
                a_tok,
                {"value": val_b64},
            )
            assert c_put in (200, 201, 202), f"Alice PUT card failed: {c_put} {r_put}"

            ws_ok, ws_kind, ws_frame = bob_ws.wait_for_kv_changed(
                board_ws_ids, since=ws_mark, timeout=WS_TIMEOUT_S
            )
            ws_note = format_ws_outcome(ws_ok, ws_kind, ws_frame)
            _, alice_note = wait_and_record_alice_local_kv(
                alice_ws,
                alice_local_observations,
                "card_put",
                board_ws_ids,
                since=alice_mark,
                timeout=LOCAL_WS_TIMEOUT_S,
            )

            keys: list[str] = []
            settle_deadline = time.monotonic() + SYNC_SETTLE_S
            while time.monotonic() < settle_deadline:
                c_k, r_k = http_req(BOB_PORT, "GET", f"/stores/{enc_board}/keys", b_tok)
                assert c_k == 200, f"Bob GET board keys failed: {c_k} {r_k}"
                keys = extract_store_keys(r_k)
                if card_key in keys:
                    break
                time.sleep(0.3)
            assert card_key in keys, (
                f"{card_key!r} missing from Bob's tight-kanban keys={keys} ({ws_note})"
            )

            c_g, r_g = http_req(
                BOB_PORT,
                "GET",
                f"/stores/{enc_board}/{urllib.parse.quote(card_key, safe='')}",
                b_tok,
            )
            assert c_g == 200 and isinstance(r_g, dict), f"Bob GET card failed: {c_g} {r_g}"
            raw_b64 = r_g.get("value")
            assert isinstance(raw_b64, str) and raw_b64, f"missing value in Bob card GET: {r_g}"
            decoded = json.loads(base64.b64decode(raw_b64).decode("utf-8"))
            assert decoded.get("title") == card_obj["title"], (decoded, card_obj)
            assert decoded.get("col") == "backlog", (decoded, card_obj)
            assert decoded.get("rev") == 1 and decoded.get("deleted") is False, decoded

            writer = r_g.get("writer")
            assert isinstance(writer, dict), f"missing writer object in Bob card GET: {r_g}"
            assert writer.get("verified") is True, f"expected writer.verified == True, got {writer}"
            assert writer.get("agent") == a_id, (
                f"expected writer.agent == {a_id}, got {writer.get('agent')!r}"
            )

            return (
                f"{ws_note}; {alice_note}; key={card_key} title/col=backlog matched; "
                f"writer.verified=True agent={a_id[:8]}"
            )

        run_step(results, "board.create_push_sync_and_writer_verify", test_card_create_push_sync)

        # 8. Delete propagation (doc + card)
        def test_delete_propagation() -> str:
            assert bob_ws is not None and alice_ws is not None and bob_docs_topic and bob_board_topic
            ws_mark = bob_ws.mark()
            alice_mark = alice_ws.mark()

            c_dd, r_dd = http_req(
                ALICE_PORT,
                "DELETE",
                f"/stores/{enc_docs}/{urllib.parse.quote(doc_key, safe='')}",
                a_tok,
            )
            assert c_dd in (200, 202, 204), f"Alice DELETE doc failed: {c_dd} {r_dd}"

            c_dc, r_dc = http_req(
                ALICE_PORT,
                "DELETE",
                f"/stores/{enc_board}/{urllib.parse.quote(card_key, safe='')}",
                a_tok,
            )
            assert c_dc in (200, 202, 204), f"Alice DELETE card failed: {c_dc} {r_dc}"

            ws_deadline = time.monotonic() + WS_TIMEOUT_S
            d_ok, d_kind, d_frame = bob_ws.wait_for_kv_changed(
                docs_ws_ids, since=ws_mark, timeout=max(0.5, ws_deadline - time.monotonic())
            )
            b_ok, b_kind, b_frame = bob_ws.wait_for_kv_changed(
                board_ws_ids, since=ws_mark, timeout=max(0.5, ws_deadline - time.monotonic())
            )
            d_note = format_ws_outcome(d_ok, d_kind, d_frame)
            b_note = format_ws_outcome(b_ok, b_kind, b_frame)

            alice_deadline = time.monotonic() + LOCAL_WS_TIMEOUT_S
            _, alice_d_note = wait_and_record_alice_local_kv(
                alice_ws,
                alice_local_observations,
                "doc_delete",
                docs_ws_ids,
                since=alice_mark,
                timeout=max(0.5, alice_deadline - time.monotonic()),
            )
            _, alice_b_note = wait_and_record_alice_local_kv(
                alice_ws,
                alice_local_observations,
                "card_delete",
                board_ws_ids,
                since=alice_mark,
                timeout=max(0.5, alice_deadline - time.monotonic()),
            )

            docs_keys: list[str] = [doc_key]
            board_keys: list[str] = [card_key]
            settle_deadline = time.monotonic() + SYNC_SETTLE_S
            while time.monotonic() < settle_deadline:
                cd_k, rd_k = http_req(BOB_PORT, "GET", f"/stores/{enc_docs}/keys", b_tok)
                cb_k, rb_k = http_req(BOB_PORT, "GET", f"/stores/{enc_board}/keys", b_tok)
                assert cd_k == 200, f"Bob GET doc keys failed: {cd_k} {rd_k}"
                assert cb_k == 200, f"Bob GET board keys failed: {cb_k} {rb_k}"
                docs_keys = extract_store_keys(rd_k)
                board_keys = extract_store_keys(rb_k)
                if doc_key not in docs_keys and card_key not in board_keys:
                    break
                time.sleep(0.3)

            assert doc_key not in docs_keys, (
                f"deleted {doc_key!r} still present in Bob's tight-docs keys={docs_keys} ({d_note})"
            )
            assert card_key not in board_keys, (
                f"deleted {card_key!r} still present in Bob's tight-kanban keys={board_keys} ({b_note})"
            )

            return (
                f"docs({d_note}; {alice_d_note}) gone; "
                f"board({b_note}; {alice_b_note}) gone"
            )

        run_step(results, "stores.delete_propagation", test_delete_propagation)

        # 9. Cleanly withdraw / delete created test Space
        def test_withdraw_spaces() -> str:
            while created_groups:
                port, tok, gid = created_groups.pop()
                c, _ = http_req(port, "POST", f"/groups/{gid}/state/withdraw", tok)
                if c not in (200, 204):
                    c2, _ = http_req(port, "DELETE", f"/groups/{gid}", tok)
                    assert c2 in (200, 204, 404), f"withdraw={c} delete={c2} gid={gid}"
            return "all test spaces withdrawn/deleted"

        run_step(results, "space.withdraw_cleanup", test_withdraw_spaces)

    finally:
        if alice_ws is not None:
            print(
                f"Alice WS watcher stats ({alice_ws.name}): kv:changed={alice_ws.kv_changed_count}, "
                f"resync/lagged={alice_ws.resync_count}, pings_ponged={alice_ws.ping_count}"
            )
            alice_ws.close()
        if bob_ws is not None:
            print(
                f"Bob WS watcher stats ({bob_ws.name}): kv:changed={bob_ws.kv_changed_count}, "
                f"resync/lagged={bob_ws.resync_count}, pings_ponged={bob_ws.ping_count}"
            )
            bob_ws.close()
        for port, tok, gid in list(created_groups):
            try:
                c, _ = http_req(port, "POST", f"/groups/{gid}/state/withdraw", tok, timeout=2.0)
                if c not in (200, 204):
                    http_req(port, "DELETE", f"/groups/{gid}", tok, timeout=2.0)
            except Exception:
                pass
        for p in procs:
            try:
                p.terminate()
                p.wait(timeout=5)
            except Exception:
                try:
                    p.kill()
                except Exception:
                    pass
        for f in log_files:
            try:
                f.close()
            except Exception:
                pass
        shutil.rmtree(root, ignore_errors=True)

    if alice_local_observations:
        obs_parts = [
            (
                f"{o['label']}=kv:changed(origins={o['origins']!r}, has_local={o['has_local']})"
                if o["received_kv_changed"]
                else f"{o['label']}={o['kind']}(has_local=False)"
            )
            for o in alice_local_observations
        ]
        received_cnt = sum(1 for o in alice_local_observations if o["received_kv_changed"])
        local_cnt = sum(1 for o in alice_local_observations if o["has_local"])
        print(
            f"Alice local kv:changed summary: received={received_cnt}/{len(alice_local_observations)}, "
            f"has_local={local_cnt}/{len(alice_local_observations)} | " + "; ".join(obs_parts)
        )
    else:
        print("Alice local kv:changed summary: no observations recorded")

    failed = [r for r in results if r[1] == "FAIL"]
    print(f"\nSummary: {len(results) - len(failed)} passed, {len(failed)} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
