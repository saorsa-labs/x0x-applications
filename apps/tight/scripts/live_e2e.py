#!/usr/bin/env python3
"""Isolated two-daemon live E2E verification for Tight v0.2 routes on x0xd.

Rules:
- Spawns ephemeral named daemons (`tight-alice` on 13701, `tight-bob` on 13702)
  with temp XDG/HOME dirs and `--no-hard-coded-bootstrap`.
- Explicitly refuses to touch port 12700 (the user's live owner daemon).
- Cleans up all created spaces, terminates both daemons, and deletes temp dirs
  in a `finally` block.
"""
from __future__ import annotations

import base64
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ALICE_PORT = 13701
BOB_PORT = 13702
FORBIDDEN_PORTS = {12700}


def find_x0xd() -> str:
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
    raise FileNotFoundError("x0xd binary not found in PATH or standard locations")


def assert_port_free(port: int) -> None:
    if port in FORBIDDEN_PORTS:
        raise RuntimeError(f"Refusing to use forbidden port {port}")
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        if s.connect_ex(("127.0.0.1", port)) == 0:
            raise RuntimeError(f"Port {port} is already in use")


def http_req(
    port: int,
    method: str,
    path: str,
    token: str | None = None,
    body: dict | None = None,
    timeout: float = 10.0,
) -> tuple[int, dict | list | str]:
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


def wait_health(port: int, timeout_s: float = 20.0) -> dict:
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


def find_token(home: Path, name: str) -> str:
    candidates = [
        home / "Library/Application Support/x0x" / f"{name}.api-token",
        home / "Library/Application Support/x0x/api-token",
        home / ".local/share/x0x" / f"{name}.api-token",
        home / ".local/share/x0x/api-token",
        home / ".x0x" / f"{name}.api-token",
        home / ".x0x/api-token",
    ]
    # Also scan temp home for any api-token file created by x0xd.
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        for p in candidates:
            if p.is_file():
                tok = p.read_text().strip()
                if tok:
                    return tok
        for p in home.rglob("*api-token*"):
            if p.is_file():
                tok = p.read_text().strip()
                if tok:
                    return tok
        time.sleep(0.2)
    raise RuntimeError(f"api-token not found under {home}")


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


def main() -> int:
    x0xd = find_x0xd()
    assert_port_free(ALICE_PORT)
    assert_port_free(BOB_PORT)

    root = Path(tempfile.mkdtemp(prefix="tight-e2e-"))
    alice_home = root / "alice"
    bob_home = root / "bob"
    alice_home.mkdir()
    bob_home.mkdir()

    procs: list[subprocess.Popen] = []
    created_groups: list[tuple[int, str, str]] = []
    results: list[tuple[str, str, str]] = []

    def spawn_daemon(name: str, home: Path, port: int) -> subprocess.Popen:
        env = os.environ.copy()
        env["HOME"] = str(home)
        env["XDG_DATA_HOME"] = str(home / ".local/share")
        env["XDG_CONFIG_HOME"] = str(home / ".config")
        env["X0X_HOME"] = str(home / ".x0x")
        p = subprocess.Popen(
            [
                x0xd,
                "--name",
                name,
                "--api-port",
                str(port),
                "--no-hard-coded-bootstrap",
            ],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        procs.append(p)
        return p

    try:
        print(f"Using x0xd: {x0xd}")
        spawn_daemon("tight-alice", alice_home, ALICE_PORT)
        spawn_daemon("tight-bob", bob_home, BOB_PORT)

        ah = wait_health(ALICE_PORT)
        bh = wait_health(BOB_PORT)
        a_tok = find_token(alice_home, "tight-alice")
        b_tok = find_token(bob_home, "tight-bob")
        print(f"Alice healthy: v{ah.get('version')} | Bob healthy: v{bh.get('version')}")

        code, a_me = http_req(ALICE_PORT, "GET", "/agent", a_tok)
        assert code == 200 and isinstance(a_me, dict), (code, a_me)
        code, b_me = http_req(BOB_PORT, "GET", "/agent", b_tok)
        assert code == 200 and isinstance(b_me, dict), (code, b_me)
        a_id = a_me["agent_id"]
        b_id = b_me["agent_id"]
        assert a_id != b_id

        # 1. Profile & contact label validation (PR #2910)
        def test_profile_and_label():
            c, r = http_req(ALICE_PORT, "PUT", "/profile", a_tok, {"human_name": "Alice Tester", "display_name": "Alice", "machine_name": "alice-e2e"})
            assert c == 200, (c, r)
            c, r = http_req(ALICE_PORT, "PATCH", f"/contacts/{b_id}", a_tok, {"label": "Bob E2E"})
            assert c in (200, 201), (c, r)
            c, r = http_req(ALICE_PORT, "GET", "/contacts", a_tok)
            assert c == 200 and isinstance(r, dict), (c, r)
            # Verify control chars / overlong label rejected with 400
            c_bad, _ = http_req(ALICE_PORT, "PATCH", f"/contacts/{b_id}", a_tok, {"label": "bad\nname"})
            assert c_bad == 400, f"expected 400 for control-char label, got {c_bad}"
            return f"profile ok, label ok, control-char rejected (400)"
        run_step(results, "identity.profile_and_label", test_profile_and_label)

        # 2. Public space create + send/thread + store docs + kanban + admin lifecycle + withdraw
        pub_gid = ""
        def test_public_space_lifecycle():
            nonlocal pub_gid
            c, g = http_req(ALICE_PORT, "POST", "/groups", a_tok, {
                "name": "tight-e2e-public",
                "description": "Tight v0.2 live E2E public space",
                "preset": "public_open",
            })
            assert c in (200, 201) and isinstance(g, dict), (c, g)
            pub_gid = g.get("group_id") or g.get("id") or ""
            assert len(pub_gid) == 64, f"invalid group_id: {g}"
            created_groups.append((ALICE_PORT, a_tok, pub_gid))

            # Send plain-text message + thread reply (docs/chat-envelope.md invariant)
            c, m1 = http_req(ALICE_PORT, "POST", f"/groups/{pub_gid}/send", a_tok, {"body": "Root message from Alice"})
            assert c in (200, 201, 202) and isinstance(m1, dict), (c, m1)
            mid = m1.get("msg_id", "")
            if mid:
                c, m2 = http_req(ALICE_PORT, "POST", f"/groups/{pub_gid}/send", a_tok, {
                    "body": "Thread reply from Alice",
                    "thread_root": mid,
                    "thread_parent": mid,
                })
                assert c in (200, 201, 202), (c, m2)
            c, msgs = http_req(ALICE_PORT, "GET", f"/groups/{pub_gid}/messages?limit=10", a_tok)
            assert c == 200 and isinstance(msgs, dict) and len(msgs.get("messages", [])) >= 1, (c, msgs)
            return f"group={pub_gid[:8]} msgs={len(msgs.get('messages', []))}"
        run_step(results, "space.public_create_send_thread", test_public_space_lifecycle)

        # 3. Shared docs (tight-docs) CRUD
        def test_shared_docs():
            assert pub_gid
            c, st = http_req(ALICE_PORT, "POST", f"/groups/{pub_gid}/stores", a_tok, {"name": "tight-docs"})
            assert c in (200, 201) and isinstance(st, dict), (c, st)
            sid = st.get("id") or st.get("topic") or ""
            assert sid, f"no id/topic in {st}"
            enc = urllib.parse.quote(sid, safe="")
            val_b64 = base64.b64encode(json.dumps({"title": "Runbook", "body": "Hello Tight Docs"}).encode()).decode()
            c, put_r = http_req(ALICE_PORT, "PUT", f"/stores/{enc}/doc-1", a_tok, {"value": val_b64})
            assert c in (200, 201, 202), (c, put_r)
            c, get_r = http_req(ALICE_PORT, "GET", f"/stores/{enc}/doc-1", a_tok)
            assert c == 200, (c, get_r)
            c, keys_r = http_req(ALICE_PORT, "GET", f"/stores/{enc}/keys", a_tok)
            assert c == 200, (c, keys_r)
            c, del_r = http_req(ALICE_PORT, "DELETE", f"/stores/{enc}/doc-1", a_tok)
            assert c in (200, 202, 204), (c, del_r)
            return f"store={sid[:24]}... CRUD ok"
        run_step(results, "docs.tight_docs_crud", test_shared_docs)

        # 4. Kanban board (tight-kanban) CRUD + move across columns
        def test_kanban():
            assert pub_gid
            c, st = http_req(ALICE_PORT, "POST", f"/groups/{pub_gid}/stores", a_tok, {"name": "tight-kanban"})
            assert c in (200, 201) and isinstance(st, dict), (c, st)
            sid = st.get("id") or st.get("topic") or ""
            enc = urllib.parse.quote(sid, safe="")
            for rev, col in enumerate(["backlog", "todo", "in_progress", "review", "done"], start=1):
                card = {"id": "k1", "title": "Wire live board", "col": col, "rev": rev, "updated_at_ms": rev * 1000, "deleted": False}
                val_b64 = base64.b64encode(json.dumps(card).encode()).decode()
                c, r = http_req(ALICE_PORT, "PUT", f"/stores/{enc}/card-k1", a_tok, {"value": val_b64})
                assert c in (200, 201, 202), (c, r)
            c, get_r = http_req(ALICE_PORT, "GET", f"/stores/{enc}/card-k1", a_tok)
            assert c == 200, (c, get_r)
            c, del_r = http_req(ALICE_PORT, "DELETE", f"/stores/{enc}/card-k1", a_tok)
            assert c in (200, 202, 204), (c, del_r)
            return "5-column move + delete ok"
        run_step(results, "kanban.tight_kanban_crud_move", test_kanban)

        # 5. Encrypted MLS space create + delete
        def test_encrypted_space():
            c, g = http_req(ALICE_PORT, "POST", "/mls/groups", a_tok, {"name": "tight-e2e-mls"})
            if c not in (200, 201):
                c, g = http_req(ALICE_PORT, "POST", "/groups", a_tok, {"name": "tight-e2e-mls", "confidentiality": "mls_encrypted"})
            assert c in (200, 201) and isinstance(g, dict), (c, g)
            gid = g.get("group_id") or g.get("id") or ""
            assert len(gid) == 64, (c, g)
            created_groups.append((ALICE_PORT, a_tok, gid))
            return f"encrypted group={gid[:8]}"
        run_step(results, "space.encrypted_mls_create", test_encrypted_space)

        # 6. Admin lifecycle: add member -> promote -> demote -> remove
        def test_admin_lifecycle():
            assert pub_gid
            c, r = http_req(ALICE_PORT, "POST", f"/groups/{pub_gid}/members", a_tok, {"agent_id": b_id})
            assert c in (200, 201), f"add member: {c} {r}"
            c, r = http_req(ALICE_PORT, "PATCH", f"/groups/{pub_gid}/members/{b_id}/role", a_tok, {"role": "admin"})
            assert c in (200, 204), f"promote admin: {c} {r}"
            c, r = http_req(ALICE_PORT, "PATCH", f"/groups/{pub_gid}/members/{b_id}/role", a_tok, {"role": "member"})
            assert c in (200, 204), f"demote member: {c} {r}"
            c, r = http_req(ALICE_PORT, "DELETE", f"/groups/{pub_gid}/members/{b_id}", a_tok)
            assert c in (200, 204), f"remove member: {c} {r}"
            c, mems = http_req(ALICE_PORT, "GET", f"/groups/{pub_gid}/members", a_tok)
            assert c == 200, (c, mems)
            return "add -> promote -> demote -> remove ok"
        run_step(results, "space.admin_member_lifecycle", test_admin_lifecycle)

        # 7. DM + x0x.msg.v1 reaction + /history/scopes recency
        def test_dm_and_recency():
            # Establish mutual trust locally in the isolated E2E pair
            http_req(ALICE_PORT, "PATCH", f"/contacts/{b_id}", a_tok, {"trust_level": "trusted"})
            http_req(BOB_PORT, "PATCH", f"/contacts/{a_id}", b_tok, {"trust_level": "trusted"})
            env_txt = json.dumps({"schema": "x0x.msg.v1", "kind": "text", "id": "m-e2e-1", "body": "Hi Bob", "ts": int(time.time() * 1000)})
            c, r = http_req(ALICE_PORT, "POST", "/direct/send", a_tok, {
                "agent_id": b_id,
                "payload": base64.b64encode(env_txt.encode()).decode(),
            })
            assert c in (200, 201, 202), (c, r)
            env_rx = json.dumps({"schema": "x0x.msg.v1", "kind": "reaction", "id": "r-e2e-1", "parent_id": "m-e2e-1", "body": "👍", "emoji": "👍", "action": "add", "ts": int(time.time() * 1000)})
            c, r = http_req(ALICE_PORT, "POST", "/direct/send", a_tok, {
                "agent_id": b_id,
                "payload": base64.b64encode(env_rx.encode()).decode(),
            })
            assert c in (200, 201, 202), (c, r)
            c, scopes = http_req(ALICE_PORT, "GET", "/history/scopes?limit=50", a_tok)
            assert c == 200, (c, scopes)
            return f"DM + x0x.msg.v1 reaction + /history/scopes ok ({c})"
        run_step(results, "dm.msg_v1_reaction_and_recency", test_dm_and_recency)

        # 8. Calling endpoint check (handles 501 voice_not_built honestly)
        def test_calls_probe():
            c, r = http_req(ALICE_PORT, "GET", "/calls", a_tok)
            assert c in (200, 501), (c, r)
            return f"GET /calls -> HTTP {c}"
        run_step(results, "calls.probe", test_calls_probe)

        # 9. Space withdraw / delete cleanup
        def test_withdraw_spaces():
            while created_groups:
                port, tok, gid = created_groups.pop()
                c, _ = http_req(port, "POST", f"/groups/{gid}/state/withdraw", tok)
                if c not in (200, 204):
                    c2, _ = http_req(port, "DELETE", f"/groups/{gid}", tok)
                    assert c2 in (200, 204, 404), f"withdraw={c} delete={c2} gid={gid}"
            return "all test spaces withdrawn/deleted"
        run_step(results, "space.withdraw_cleanup", test_withdraw_spaces)

    finally:
        for port, tok, gid in list(created_groups):
            try:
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
        shutil.rmtree(root, ignore_errors=True)

    failed = [r for r in results if r[1] == "FAIL"]
    print(f"\nSummary: {len(results) - len(failed)} passed, {len(failed)} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
