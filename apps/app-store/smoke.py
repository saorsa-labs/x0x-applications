"""Runs the packaged App Store against a fake loopback x0xd and saves a screenshot.

Usage: smoke.py PROGRAM OUT_DIR. Fails if the app does not start, sends anything but GET,
sends a bearer token on /health, skips the bearer token on authenticated endpoints, fails
to probe /health and /agent, saves a missing/blank PNG, or fails the packaged
--wasm-serve-helper / --wasm-host-helper / unwritable-HOME early-dispatch checks.
Every name, id, and figure here is invented.
"""

import hashlib
import http.server
import json
import os
import pathlib
import plistlib
import re
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import zipfile
import zlib

import window_picture

TOKEN = "app-store-smoke-token"
AGENT_ID = "a1" * 32
MACHINE_ID = "b1" * 32
WASM_SMOKE_ANT_ID = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
WASM_SMOKE_HOST = "xj4bnp4pahh6uqkbidpf3lrceoyagyndsylxvhfucd7wd4qacwwq.localhost"
WASM_SMOKE_UUID = "ed2c3645-6278-5443-a6b1-05f45a9820a3"
WASM_SMOKE_ANT_ID_B = "0202020202020202020202020202020202020202020202020202020202020202"
WASM_SMOKE_HOST_B = "aibaeaqcaibaeaqcaibaeaqcaibaeaqcaibaeaqcaibaeaqcaiba.localhost"
WASM_SMOKE_UUID_B = "69009000-4ad1-5954-b258-b06433e3a72d"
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


def make_isolated_helper_env(home_path):
    env = {
        "HOME": str(home_path),
        "USERPROFILE": str(home_path),
        "XDG_DATA_HOME": str(home_path),
        "APPDATA": str(home_path),
        "LOCALAPPDATA": str(home_path),
        "X0X_API_TOKEN": WASM_SMOKE_SECRET,
        "X0X_WALLET_SECRET": WASM_SMOKE_SECRET,
    }
    for key in ("PATH", "SystemRoot", "SYSTEMROOT", "WINDIR", "windir", "LD_LIBRARY_PATH"):
        if key in os.environ:
            env[key] = os.environ[key]
    return env


def read_line_with_timeout(stream, timeout_s=5.0):
    line_box = []

    def _read():
        if stream is not None:
            line_box.append(stream.readline().decode("utf-8", errors="replace"))

    t = threading.Thread(target=_read, daemon=True)
    t.start()
    t.join(timeout=timeout_s)
    return line_box[0] if line_box else ""


def build_toy_ustar_gz(toy_dir, archive_path):
    """Builds a deterministic plain-ustar .tar.gz matching x0x_base.archive rules."""
    with tarfile.open(archive_path, mode="w:gz", format=tarfile.USTAR_FORMAT) as tf:
        for entry in sorted(toy_dir.iterdir(), key=lambda p: p.name):
            if not entry.is_file():
                continue
            info = tarfile.TarInfo(name=entry.name)
            data = entry.read_bytes()
            info.size = len(data)
            info.mode = 0o644
            info.uid = 0
            info.gid = 0
            info.uname = ""
            info.gname = ""
            info.mtime = 0
            with entry.open("rb") as fh:
                tf.addfile(info, fh)
    return hashlib.sha256(archive_path.read_bytes()).hexdigest()


def start_serve_helper(program, toy_dir, ant_id, cwd, env, extra_args=None):
    args = [
        program,
        "--wasm-serve-helper",
        "--bundle-dir",
        str(toy_dir),
        "--ant-id",
        ant_id,
        "--port",
        "0",
    ]
    if extra_args:
        args.extend(extra_args)
    return subprocess.Popen(
        args,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=cwd,
        env=env,
    )


def stop_helper_cleanly(proc, name, errs, send_quit=False):
    stderr_txt = ""
    try:
        if proc.stdin is not None:
            if send_quit:
                try:
                    proc.stdin.write(b"QUIT\n")
                    proc.stdin.flush()
                except OSError:
                    pass
            try:
                proc.stdin.close()
            except OSError:
                pass
        try:
            code = proc.wait(timeout=5.0)
            if code != 0:
                errs.append(f"{name} exited with code {code}")
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3.0)
            errs.append(f"{name} did not exit within 5s")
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
    return stderr_txt


def find_app_bundle(program):
    """If program lives inside a macOS .app bundle, returns the .app directory path."""
    p = pathlib.Path(program).resolve()
    for parent in p.parents:
        if parent.suffix == ".app":
            return parent
    return None


def check_macos_bundle_plist(program, errs):
    """On macOS, asserts program lives inside a .app bundle whose Info.plist
    carries ONLY the narrow localhost ATS exception (without broad ATS
    overrides) and the camera/microphone usage strings."""
    app_bundle = find_app_bundle(program)
    if app_bundle is None:
        errs.append(f"macOS smoke expected a .app bundle binary, got {program}")
        return
    plist_path = app_bundle / "Contents" / "Info.plist"
    if not plist_path.is_file():
        errs.append(f"macOS .app bundle missing Info.plist at {plist_path}")
        return
    try:
        with plist_path.open("rb") as fh:
            pl = plistlib.load(fh)
    except Exception as exc:
        errs.append(f"failed to parse {plist_path}: {exc}")
        return
    ats = pl.get("NSAppTransportSecurity")
    if not isinstance(ats, dict):
        errs.append("Info.plist missing NSAppTransportSecurity dict")
    else:
        if set(ats.keys()) != {"NSExceptionDomains"}:
            errs.append(
                f"Info.plist NSAppTransportSecurity must have exact keys {{'NSExceptionDomains'}}, "
                f"got {sorted(ats.keys())!r}"
            )
        domains = ats.get("NSExceptionDomains")
        if not isinstance(domains, dict) or set(domains.keys()) != {"localhost"}:
            got_keys = sorted(domains.keys()) if isinstance(domains, dict) else type(domains).__name__
            errs.append(
                f"Info.plist NSAppTransportSecurity.NSExceptionDomains must have exact key {{'localhost'}}, got {got_keys!r}"
            )
        else:
            loc = domains.get("localhost")
            expected_loc_keys = {"NSIncludesSubdomains", "NSExceptionAllowsInsecureHTTPLoads"}
            if not (
                isinstance(loc, dict)
                and set(loc.keys()) == expected_loc_keys
                and loc.get("NSIncludesSubdomains") is True
                and loc.get("NSExceptionAllowsInsecureHTTPLoads") is True
            ):
                got_loc = sorted(loc.keys()) if isinstance(loc, dict) else type(loc).__name__
                errs.append(
                    "Info.plist NSAppTransportSecurity.NSExceptionDomains.localhost must have exact keys "
                    f"{sorted(expected_loc_keys)!r} both true, got {got_loc!r}"
                )
    for key in ("NSCameraUsageDescription", "NSMicrophoneUsageDescription"):
        val = pl.get(key)
        if not isinstance(val, str) or not val.strip():
            errs.append(f"Info.plist missing non-empty {key}")
    check_macos_bundle_entitlements(app_bundle, errs)


def check_macos_bundle_entitlements(app_bundle, errs):
    """On macOS, asserts the signed .app bundle carries hardened-runtime camera and
    audio-input entitlements via `codesign -d --entitlements - --xml`."""
    res = subprocess.run(
        ["codesign", "-d", "--entitlements", "-", "--xml", str(app_bundle)],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=10.0,
    )
    if res.returncode != 0:
        errs.append(
            f"codesign -d --entitlements failed for {app_bundle} (rc={res.returncode}): "
            f"{res.stderr.decode('utf-8', errors='replace').strip()}"
        )
        return
    raw = res.stdout.strip()
    xml_pos = raw.find(b"<?xml")
    if xml_pos >= 0:
        raw = raw[xml_pos:]
    if not raw:
        errs.append(f"macOS .app bundle {app_bundle} has no embedded entitlements")
        return
    try:
        ent = plistlib.loads(raw)
    except Exception as exc:
        errs.append(f"failed to parse codesign entitlements XML for {app_bundle}: {exc}")
        return
    if not isinstance(ent, dict):
        errs.append(f"codesign entitlements for {app_bundle} did not parse to a dict")
        return
    for key in ("com.apple.security.device.camera", "com.apple.security.device.audio-input"):
        if ent.get(key) is not True:
            errs.append(f"macOS .app bundle missing hardened-runtime entitlement {key}=true")


def selftest_display_err_ok(out, field_name):
    """Matches wasm_host_mac.c verdict: field must be Unavailable, or
    UnavailableHeadless ONLY when secure_context=1, display_native_deny=1,
    and camera_err=Unavailable."""
    if re.search(rf"\b{field_name}=Unavailable\b", out):
        return True
    if re.search(rf"\b{field_name}=UnavailableHeadless\b", out):
        return (
            bool(re.search(r"\bsecure_context=1\b", out))
            and bool(re.search(r"\bdisplay_native_deny=1\b", out))
            and bool(re.search(r"\bcamera_err=Unavailable\b", out))
        )
    return False


def inspect_pe_imports(exe_path):
    """Pure-Python PE32/PE32+ import and delay-load import DLL name parser.
    Returns (dll_names, error_or_None) without invoking any external tool."""
    try:
        data = pathlib.Path(exe_path).read_bytes()
    except OSError as exc:
        return [], f"failed to read PE binary {exe_path}: {exc}"
    if len(data) < 0x40 or data[:2] != b"MZ":
        return [], f"{exe_path} does not start with MZ header"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        return [], f"{exe_path} missing valid PE signature"
    coff_off = pe_off + 4
    num_sections = struct.unpack_from("<H", data, coff_off + 2)[0]
    size_opt_hdr = struct.unpack_from("<H", data, coff_off + 16)[0]
    opt_off = coff_off + 20
    if opt_off + size_opt_hdr > len(data) or size_opt_hdr < 96:
        return [], f"{exe_path} has truncated PE optional header"
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x20B:  # PE32+
        if size_opt_hdr < 112:
            return [], f"{exe_path} PE32+ optional header too small"
        image_base = struct.unpack_from("<Q", data, opt_off + 24)[0]
        num_rva = struct.unpack_from("<I", data, opt_off + 108)[0]
        dd_off = opt_off + 112
    elif magic == 0x10B:  # PE32
        image_base = struct.unpack_from("<I", data, opt_off + 28)[0]
        num_rva = struct.unpack_from("<I", data, opt_off + 92)[0]
        dd_off = opt_off + 96
    else:
        return [], f"{exe_path} unknown PE optional header magic 0x{magic:x}"

    sec_off = opt_off + size_opt_hdr
    if sec_off + num_sections * 40 > len(data):
        return [], f"{exe_path} truncated PE section table"
    sections = []
    for i in range(num_sections):
        s_off = sec_off + i * 40
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, s_off + 8)
        sections.append((vaddr, max(vsize, rsize), rptr, rsize))

    def rva_to_off(rva):
        for vaddr, span, rptr, rsize in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta < rsize and rptr + delta < len(data):
                    return rptr + delta
        return None

    def read_cstr(rva):
        off = rva_to_off(rva)
        if off is None:
            return None
        end = data.find(b"\x00", off, min(len(data), off + 512))
        if end < 0:
            return None
        return data[off:end].decode("ascii", errors="replace")

    dlls = []

    # IMAGE_DIRECTORY_ENTRY_IMPORT (index 1)
    if num_rva > 1 and dd_off + 16 <= opt_off + size_opt_hdr:
        imp_rva, imp_size = struct.unpack_from("<II", data, dd_off + 8)
        if imp_rva and imp_size:
            off = rva_to_off(imp_rva)
            if off is None:
                return [], f"{exe_path} invalid PE import directory RVA 0x{imp_rva:x}"
            while off + 20 <= len(data):
                ilt, ts, fwd, name_rva, iat = struct.unpack_from("<IIIII", data, off)
                if ilt == 0 and ts == 0 and fwd == 0 and name_rva == 0 and iat == 0:
                    break
                name = read_cstr(name_rva)
                if name:
                    dlls.append(name)
                off += 20

    # IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT (index 13)
    if num_rva > 13 and dd_off + 14 * 8 <= opt_off + size_opt_hdr:
        dimp_rva, dimp_size = struct.unpack_from("<II", data, dd_off + 13 * 8)
        if dimp_rva and dimp_size:
            off = rva_to_off(dimp_rva)
            if off is not None:
                while off + 32 <= len(data):
                    fields = struct.unpack_from("<IIIIIIII", data, off)
                    if all(v == 0 for v in fields):
                        break
                    attrs, name_val = fields[0], fields[1]
                    name_rva = name_val if (attrs & 1) else (name_val - image_base)
                    if 0 < name_rva < 0xFFFFFFFF:
                        name = read_cstr(name_rva)
                        if name:
                            dlls.append(name)
                    off += 32

    return dlls, None


def check_windows_package(program, errs):
    """On Windows, verifies WebView2Loader.dll and LICENSE-WebView2.txt are shipped
    in the packaged app-store dir and zip, and proves zero link-time WebView2
    dependency via PE import table inspection."""
    exe = pathlib.Path(program).resolve()
    pkg_dir = exe.parent
    for required_name in ("WebView2Loader.dll", "LICENSE-WebView2.txt"):
        p = pkg_dir / required_name
        if not p.is_file() or p.stat().st_size == 0:
            errs.append(f"Windows package dir {pkg_dir} missing non-empty {required_name}")

    pkg_zip = pkg_dir.parent / f"{pkg_dir.name}.zip"
    if not pkg_zip.is_file():
        errs.append(f"Windows package zip missing at {pkg_zip}")
    else:
        try:
            with zipfile.ZipFile(pkg_zip, "r") as zf:
                members = {
                    pathlib.PurePosixPath(info.filename.replace("\\", "/")).name.lower(): info.file_size
                    for info in zf.infolist()
                    if not info.is_dir()
                }
            for required_name in ("WebView2Loader.dll", "LICENSE-WebView2.txt"):
                if members.get(required_name.lower(), 0) <= 0:
                    errs.append(f"Windows package zip {pkg_zip} missing non-empty {required_name}")
        except (OSError, zipfile.BadZipFile) as exc:
            errs.append(f"failed to inspect Windows package zip {pkg_zip}: {exc}")

    dlls, parse_err = inspect_pe_imports(exe)
    if parse_err is not None:
        errs.append(f"Windows PE import inspection failed: {parse_err}")
    elif not dlls:
        errs.append(f"Windows PE import inspection found zero imported DLLs in {exe}")
    else:
        wv2_imports = [d for d in dlls if "webview2" in d.lower()]
        if wv2_imports:
            errs.append(
                f"Windows binary {exe} has forbidden link-time WebView2 import(s): {wv2_imports!r}"
            )
        else:
            print(
                f"smoke windows PE imports ({len(dlls)} DLLs): zero link-time WebView2 dependency verified",
                flush=True,
            )


def check_wasm_helpers(program):
    """Proves packaged --wasm-serve-helper (including --archive/--expected-sha256),
    --wasm-host-helper (real macOS WKWebView self-test + two-ant_id isolation +
    stdin EOF/QUIT; Windows package/PE-import check + --probe; Linux clean
    unsupported refusal), and unwritable-HOME early-dispatch guards."""
    repo_root = pathlib.Path(__file__).resolve().parents[2]
    toy_dir = repo_root / "fixtures" / "wasm-web-toy"
    if not toy_dir.is_dir():
        return [f"missing wasm-web-toy fixture at {toy_dir}"]

    errs = []
    if sys.platform == "darwin":
        check_macos_bundle_plist(program, errs)
    elif sys.platform == "win32":
        check_windows_package(program, errs)
    with tempfile.TemporaryDirectory() as tmp:
        fake_home = pathlib.Path(tmp, "fake-home")
        fake_home.mkdir()
        env = make_isolated_helper_env(fake_home)

        # Build matching ustar .tar.gz for --archive / --expected-sha256 verification
        archive_path = pathlib.Path(tmp, "wasm-web-toy.tar.gz")
        archive_sha = build_toy_ustar_gz(toy_dir, archive_path)

        # 1. Serve helper A with real --archive / --expected-sha256 check
        proc = start_serve_helper(
            program,
            toy_dir,
            WASM_SMOKE_ANT_ID,
            tmp,
            env,
            extra_args=["--archive", str(archive_path), "--expected-sha256", archive_sha],
        )
        origin_a = ""
        try:
            ready_line = read_line_with_timeout(proc.stdout, 5.0).strip()
            prefix = f"WASM_SERVE_READY http://{WASM_SMOKE_HOST}:"
            if not ready_line:
                errs.append("wasm-serve-helper did not emit WASM_SERVE_READY within 5s")
            elif not ready_line.startswith(prefix) or not ready_line.endswith("/"):
                errs.append(f"unexpected readiness line: {ready_line!r}")
            elif "127.0.0.1" in ready_line or WASM_SMOKE_SECRET in ready_line:
                errs.append("readiness line leaked 127.0.0.1 or secret")
            else:
                origin_a = ready_line[len("WASM_SERVE_READY ") :]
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

                # 2. Packaged --wasm-host-helper checks while serve helper A is live
                if sys.platform == "darwin":
                    # Self-test A1 directly on the given (packaged) program
                    res_a1 = subprocess.run(
                        [program, "--wasm-host-helper", "--origin", origin_a, "--self-test", "--timeout-ms", "15000"],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        timeout=20.0,
                        cwd=tmp,
                        env=env,
                    )
                    out_a1 = res_a1.stdout.strip()
                    err_a1 = res_a1.stderr.strip()
                    print(f"smoke wasm-host A1 (rc={res_a1.returncode}): {out_a1 or err_a1}", flush=True)
                    if res_a1.returncode != 0:
                        errs.append(
                            f"wasm-host-helper A1 failed (rc={res_a1.returncode}): stdout={out_a1!r} stderr={err_a1!r}"
                        )
                    else:
                        for required in (
                            "WASM_HOST_SELFTEST ok=1",
                            "probe=supported",
                            f"store_uuid={WASM_SMOKE_UUID}",
                            "store_id_match=1",
                            "host_match=1",
                            "secure_context=1",
                            "cross_origin_isolated=1",
                            "wasm_ready=1",
                            "storage_rw=1",
                            "ext_nav_blocked=1",
                            "popup_blocked=1",
                            "camera_denied=1",
                            "camera_delegate_denied=1",
                            "display_native_deny=1",
                            "display_denied=1",
                            "display_denied_iframe=1",
                        ):
                            if required not in out_a1:
                                errs.append(
                                    f"wasm-host-helper A1 missing {required!r}: stdout={out_a1!r} stderr={err_a1!r}"
                                )
                        if not selftest_display_err_ok(out_a1, "display_err"):
                            errs.append(
                                f"wasm-host-helper A1 missing native display_err=Unavailable (or UnavailableHeadless with camera_err=Unavailable): stdout={out_a1!r}"
                            )
                        if not selftest_display_err_ok(out_a1, "display_iframe_err"):
                            errs.append(
                                f"wasm-host-helper A1 missing native display_iframe_err=Unavailable (or UnavailableHeadless with camera_err=Unavailable): stdout={out_a1!r}"
                            )
                        if not re.search(r"\bdisplay_delegate_denied_count=[0-9]+\b", out_a1):
                            errs.append(
                                f"wasm-host-helper A1 missing display_delegate_denied_count: stdout={out_a1!r}"
                            )
                        if not re.search(r"\bproxy_hits=[1-9][0-9]*\b", out_a1):
                            errs.append(
                                f"wasm-host-helper A1 did not route via process-local loopback SOCKS5 mapper: stdout={out_a1!r}"
                            )
                    if WASM_SMOKE_SECRET in out_a1 or WASM_SMOKE_SECRET in err_a1:
                        errs.append("wasm-host-helper A1 leaked decoy secret")

                    # Self-test A2 on same origin A proves persistent isolated store
                    res_a2 = subprocess.run(
                        [program, "--wasm-host-helper", "--origin", origin_a, "--self-test", "--timeout-ms", "15000"],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        timeout=20.0,
                        cwd=tmp,
                        env=env,
                    )
                    out_a2 = res_a2.stdout.strip()
                    err_a2 = res_a2.stderr.strip()
                    print(f"smoke wasm-host A2 (rc={res_a2.returncode}): {out_a2 or err_a2}", flush=True)
                    if (
                        res_a2.returncode != 0
                        or "secure_context=1" not in out_a2
                        or "display_native_deny=1" not in out_a2
                        or f"storage_prev=store:{WASM_SMOKE_UUID}" not in out_a2
                        or not selftest_display_err_ok(out_a2, "display_err")
                        or not selftest_display_err_ok(out_a2, "display_iframe_err")
                        or not re.search(r"\bproxy_hits=[1-9][0-9]*\b", out_a2)
                    ):
                        errs.append(
                            f"wasm-host-helper A2 persistence/native-deny/proxy check failed (rc={res_a2.returncode}): "
                            f"stdout={out_a2!r} stderr={err_a2!r}"
                        )

                    # Normal-mode lifecycle check directly on the packaged binary: WASM_HOST_READY + clean QUIT exit
                    hproc = subprocess.Popen(
                        [program, "--wasm-host-helper", "--origin", origin_a, "--headless", "--timeout-ms", "10000"],
                        stdin=subprocess.PIPE,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE,
                        cwd=tmp,
                        env=env,
                    )
                    hready = read_line_with_timeout(hproc.stdout, 5.0).strip()
                    if f"WASM_HOST_READY uuid={WASM_SMOKE_UUID} origin={origin_a}" not in hready:
                        errs.append(f"wasm-host-helper normal readiness mismatch: {hready!r}")
                    h_err = stop_helper_cleanly(hproc, "wasm-host-helper(QUIT)", errs, send_quit=True)
                    if WASM_SMOKE_SECRET in h_err or WASM_SMOKE_SECRET in hready:
                        errs.append("wasm-host-helper(QUIT) leaked decoy secret")
                elif sys.platform == "win32":
                    # Windows: exercise packaged --wasm-host-helper --probe (runtime-probed WebView2)
                    res_probe = subprocess.run(
                        [program, "--wasm-host-helper", "--probe"],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        timeout=10.0,
                        cwd=tmp,
                        env=env,
                    )
                    out_probe = res_probe.stdout.strip()
                    err_probe = res_probe.stderr.strip()
                    print(
                        f"smoke wasm-host win probe (rc={res_probe.returncode}): {out_probe or err_probe}",
                        flush=True,
                    )
                    if res_probe.returncode != 0:
                        errs.append(
                            f"Windows wasm-host-helper --probe failed (rc={res_probe.returncode}): "
                            f"stdout={out_probe!r} stderr={err_probe!r}"
                        )
                    elif out_probe.startswith("WASM_HOST_PROBE status=supported"):
                        if not re.search(
                            r"^WASM_HOST_PROBE status=supported major=[1-9][0-9]* minor=[0-9]+ patch=[0-9]+(\s+reason=.*)?$",
                            out_probe,
                        ):
                            errs.append(
                                f"Windows wasm-host-helper --probe supported line missing major/minor/patch: {out_probe!r}"
                            )
                    elif out_probe.startswith("WASM_HOST_PROBE status=unsupported"):
                        ci_loader = os.environ.get("X0X_WEBVIEW2_LOADER_DLL", "").strip()
                        if ci_loader:
                            errs.append(
                                f"Windows wasm-host-helper --probe returned unsupported while "
                                f"X0X_WEBVIEW2_LOADER_DLL={ci_loader!r} is set: {out_probe!r}"
                            )
                        else:
                            print(
                                "smoke wasm-host win: SKIPPED live WebView2 self-test (runtime absent)",
                                flush=True,
                            )
                            res_unsup = subprocess.run(
                                [program, "--wasm-host-helper", "--origin", origin_a, "--self-test"],
                                stdin=subprocess.DEVNULL,
                                capture_output=True,
                                text=True,
                                timeout=10.0,
                                cwd=tmp,
                                env=env,
                            )
                            if res_unsup.returncode == 0 or "unsupported" not in res_unsup.stderr.lower():
                                errs.append(
                                    f"Windows runtime-absent wasm-host-helper did not fail closed unsupported: "
                                    f"rc={res_unsup.returncode} stderr={res_unsup.stderr.strip()!r}"
                                )
                            if WASM_SMOKE_SECRET in res_unsup.stdout or WASM_SMOKE_SECRET in res_unsup.stderr:
                                errs.append("Windows runtime-absent wasm-host-helper leaked decoy secret")
                    else:
                        errs.append(
                            f"Windows wasm-host-helper --probe unexpected output: {out_probe!r}"
                        )
                    if WASM_SMOKE_SECRET in out_probe or WASM_SMOKE_SECRET in err_probe:
                        errs.append("Windows wasm-host-helper --probe leaked decoy secret")
                else:
                    # Linux: fail closed with non-zero exit and clear unsupported message
                    res_unsup = subprocess.run(
                        [program, "--wasm-host-helper", "--origin", origin_a, "--self-test"],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        timeout=10.0,
                        cwd=tmp,
                        env=env,
                    )
                    if res_unsup.returncode == 0 or "unsupported" not in res_unsup.stderr.lower():
                        errs.append(
                            f"Linux wasm-host-helper did not fail closed unsupported: "
                            f"rc={res_unsup.returncode} stderr={res_unsup.stderr.strip()!r}"
                        )
                    if WASM_SMOKE_SECRET in res_unsup.stdout or WASM_SMOKE_SECRET in res_unsup.stderr:
                        errs.append("Linux wasm-host-helper leaked decoy secret")
        finally:
            stderr_txt = stop_helper_cleanly(proc, "wasm-serve-helper(A)", errs)
            if WASM_SMOKE_SECRET in stderr_txt:
                errs.append("wasm-serve-helper(A) leaked decoy secret to stderr")

        # 3. On macOS, prove distinct ant_id B gets isolated WKWebsiteDataStore
        if sys.platform == "darwin":
            proc_b = start_serve_helper(program, toy_dir, WASM_SMOKE_ANT_ID_B, tmp, env)
            try:
                ready_b = read_line_with_timeout(proc_b.stdout, 5.0).strip()
                prefix_b = f"WASM_SERVE_READY http://{WASM_SMOKE_HOST_B}:"
                if not ready_b.startswith(prefix_b):
                    errs.append(f"wasm-serve-helper(B) unexpected readiness: {ready_b!r}")
                else:
                    origin_b = ready_b[len("WASM_SERVE_READY ") :]
                    res_b = subprocess.run(
                        [program, "--wasm-host-helper", "--origin", origin_b, "--self-test", "--timeout-ms", "15000"],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        timeout=20.0,
                        cwd=tmp,
                        env=env,
                    )
                    out_b = res_b.stdout.strip()
                    err_b = res_b.stderr.strip()
                    print(f"smoke wasm-host B (rc={res_b.returncode}): {out_b or err_b}", flush=True)
                    if res_b.returncode != 0 or "WASM_HOST_SELFTEST ok=1" not in out_b:
                        errs.append(
                            f"wasm-host-helper(B) failed (rc={res_b.returncode}): stdout={out_b!r} stderr={err_b!r}"
                        )
                    elif (
                        f"store_uuid={WASM_SMOKE_UUID_B}" not in out_b
                        or WASM_SMOKE_UUID in out_b
                        or "secure_context=1" not in out_b
                        or "display_native_deny=1" not in out_b
                        or not selftest_display_err_ok(out_b, "display_err")
                        or not selftest_display_err_ok(out_b, "display_iframe_err")
                        or not re.search(r"\bproxy_hits=[1-9][0-9]*\b", out_b)
                    ):
                        errs.append(
                            f"wasm-host-helper(B) store isolation/native-deny/proxy check failed (rc={res_b.returncode}): "
                            f"stdout={out_b!r} stderr={err_b!r}"
                        )
            finally:
                stop_helper_cleanly(proc_b, "wasm-serve-helper(B)", errs)

        if list(fake_home.iterdir()):
            errs.append(f"wasm helpers created files in isolated HOME: {list(fake_home.iterdir())}")

        # 4. Early-dispatch unwritable-HOME guard (portable across macOS, Linux/root, Windows):
        #    pointing HOME/USERPROFILE/APPDATA/XDG_DATA_HOME at an existing regular file proves
        #    helper dispatch happens before anything reads or writes a HOME directory.
        not_a_dir = pathlib.Path(tmp, "unwritable-home-file")
        not_a_dir.write_text("not-a-directory", encoding="utf-8")
        unwritable_env = make_isolated_helper_env(not_a_dir)

        proc_u = start_serve_helper(program, toy_dir, WASM_SMOKE_ANT_ID, tmp, unwritable_env)
        try:
            ready_u = read_line_with_timeout(proc_u.stdout, 5.0).strip()
            if not ready_u.startswith(f"WASM_SERVE_READY http://{WASM_SMOKE_HOST}:"):
                errs.append(f"early-dispatch unwritable-HOME serve-helper failed: {ready_u!r}")
        finally:
            stop_helper_cleanly(proc_u, "wasm-serve-helper(unwritable-HOME)", errs)

        res_bad_u = subprocess.run(
            [program, "--wasm-host-helper", "--origin", "https://example.invalid/"],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=10.0,
            cwd=tmp,
            env=unwritable_env,
        )
        if res_bad_u.returncode != 2:
            errs.append(
                f"early-dispatch unwritable-HOME host-helper refusal expected rc=2, got {res_bad_u.returncode}"
            )
        if not_a_dir.read_text(encoding="utf-8") != "not-a-directory":
            errs.append("unwritable-HOME sentinel file was modified")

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

    helper_failures = check_wasm_helpers(program)
    with state_lock:
        for required in REQUIRED_PATHS:
            if required not in seen:
                bad.append(f"never requested {required}")
        bad.extend(helper_failures)
        failures = list(dict.fromkeys(bad))
        seen_count = len(seen)
    if failures:
        sys.exit("smoke failed:\n  " + "\n  ".join(failures))
    if sys.platform == "darwin":
        host_note = "macOS WKWebView verified"
    elif sys.platform == "win32":
        host_note = "Windows WebView2 package/PE/probe verified"
    else:
        host_note = "Linux unsupported refusal verified"
    print(
        f"smoke passed: {seen_count} paths read, bare /health verified, all GET, "
        f"--wasm-serve-helper + --wasm-host-helper ({host_note}) + unwritable-HOME guard verified; "
        f"picture at {picture}"
    )


main()
