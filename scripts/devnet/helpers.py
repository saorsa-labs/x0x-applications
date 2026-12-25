#!/usr/bin/env python3
"""Helper utilities for scripts/devnet-proof.sh (studio1 local devnet E2E harness).

Provides:
- pick-ports: allocate 6 free ephemeral loopback TCP/UDP ports on 127.0.0.1
- pack-ustar: create a deterministic USTAR .tar.gz archive accepted by x0x_base.archive
- wait-x0xd: wait for /health + /agent on a local x0xd data dir (never prints api-token)
- setup-cluster: connect reviewer & consumer to developer, create self_keyed store on
  developer, join reviewer (leaving consumer fresh so devnet_runner joins via the UI path),
  and mark reviewer as trusted on consumer (all loopback, zero secrets printed)
- run-runner: read devnet wallet key from devnet-manifest.json into child env ONLY,
  invoke app-store-devnet-runner, never print/copy wallet key or api-tokens
- redact-file: redact known secrets (wallet key, api-tokens, bearer headers) from a log or report
- verify-report: assert all required Slice 5b boolean fields in runner-report.json are True
- check-ports-closed: assert all allocated ports have no listener
- spawn-pgrp: start a command in its own POSIX session/process-group and print its PID
"""

from __future__ import annotations

import gzip
import hashlib
import json
import os
import re
import socket
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.parse
import urllib.request


def cmd_pick_ports(count_str: str) -> int:
    count = int(count_str)
    sockets = []
    ports = []
    seen = set()
    try:
        attempts = 0
        while len(ports) < count:
            attempts += 1
            if attempts > count * 50:
                print("failed to allocate free TCP+UDP loopback ports", file=sys.stderr)
                return 1
            tcp_s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            try:
                tcp_s.bind(("127.0.0.1", 0))
                port = tcp_s.getsockname()[1]
                if port in seen:
                    tcp_s.close()
                    continue
                udp_s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                try:
                    udp_s.bind(("127.0.0.1", port))
                except OSError:
                    udp_s.close()
                    tcp_s.close()
                    continue
                seen.add(port)
                ports.append(port)
                sockets.append(tcp_s)
                sockets.append(udp_s)
            except OSError:
                tcp_s.close()
    finally:
        for s in sockets:
            s.close()
    print(" ".join(str(p) for p in ports))
    return 0


def cmd_pack_ustar(src_path: str, arcname: str, out_path: str, mode_oct: str = "0755") -> int:
    with open(src_path, "rb") as src_f:
        data = src_f.read()
    mode = int(mode_oct, 8)
    with open(out_path, "wb") as raw_f:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_f, compresslevel=9, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tf:
                info = tarfile.TarInfo(name=arcname)
                info.size = len(data)
                info.mtime = 0
                info.uid = 0
                info.gid = 0
                info.uname = ""
                info.gname = ""
                info.mode = mode
                info.type = tarfile.REGTYPE
                import io
                tf.addfile(info, io.BytesIO(data))
    with open(out_path, "rb") as out_f:
        sha = hashlib.sha256(out_f.read()).hexdigest()
    size = os.path.getsize(out_path)
    print(json.dumps({"path": out_path, "sha256": sha, "byte_size": size}))
    return 0


def cmd_pack_dir_ustar(src_dir: str, root_name: str, out_path: str) -> int:
    """Packs a directory tree (e.g. a codesigned macOS .app bundle) into a deterministic
    plain USTAR .tar.gz archive (no PAX headers, no AppleDouble ._* entries)."""
    import io
    src_dir = os.path.abspath(src_dir)
    if not os.path.isdir(src_dir):
        print(f"pack-dir-ustar: not a directory: {src_dir}", file=sys.stderr)
        return 1
    root_name = root_name.strip("/")
    with open(out_path, "wb") as raw_f:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_f, compresslevel=9, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tf:
                root_info = tarfile.TarInfo(name=f"{root_name}/")
                root_info.type = tarfile.DIRTYPE
                root_info.mode = 0o755
                root_info.mtime = 0
                root_info.uid = 0
                root_info.gid = 0
                root_info.uname = ""
                root_info.gname = ""
                tf.addfile(root_info)
                for dirpath, dirnames, filenames in os.walk(src_dir):
                    dirnames[:] = sorted(d for d in dirnames if not d.startswith("._"))
                    filenames = sorted(f for f in filenames if not f.startswith("._") and f != ".DS_Store")
                    rel_dir = os.path.relpath(dirpath, src_dir)
                    for d in dirnames:
                        arc_d = f"{root_name}/{d}/" if rel_dir == "." else f"{root_name}/{rel_dir}/{d}/"
                        dinfo = tarfile.TarInfo(name=arc_d)
                        dinfo.type = tarfile.DIRTYPE
                        dinfo.mode = 0o755
                        dinfo.mtime = 0
                        dinfo.uid = 0
                        dinfo.gid = 0
                        dinfo.uname = ""
                        dinfo.gname = ""
                        tf.addfile(dinfo)
                    for fname in filenames:
                        full = os.path.join(dirpath, fname)
                        if os.path.islink(full):
                            print(f"pack-dir-ustar: refusing symlink {full}", file=sys.stderr)
                            return 1
                        arc_f = f"{root_name}/{fname}" if rel_dir == "." else f"{root_name}/{rel_dir}/{fname}"
                        with open(full, "rb") as in_f:
                            data = in_f.read()
                        st = os.stat(full)
                        finfo = tarfile.TarInfo(name=arc_f)
                        finfo.type = tarfile.REGTYPE
                        finfo.size = len(data)
                        finfo.mode = 0o755 if (st.st_mode & 0o111) else 0o644
                        finfo.mtime = 0
                        finfo.uid = 0
                        finfo.gid = 0
                        finfo.uname = ""
                        finfo.gname = ""
                        tf.addfile(finfo, io.BytesIO(data))
    with open(out_path, "rb") as out_f:
        sha = hashlib.sha256(out_f.read()).hexdigest()
    size = os.path.getsize(out_path)
    print(json.dumps({"path": out_path, "sha256": sha, "byte_size": size}))
    return 0


def read_node_endpoint(data_dir: str):
    port_file = os.path.join(data_dir, "api.port")
    tok_file = os.path.join(data_dir, "api-token")
    if not os.path.isfile(port_file) or not os.path.isfile(tok_file):
        return None
    with open(port_file, "r", encoding="utf-8") as pf:
        addr = pf.read().strip()
    with open(tok_file, "r", encoding="utf-8") as tf:
        token = tf.read().strip()
    if not addr.startswith("127.0.0.1:") or not token:
        return None
    return f"http://{addr}", token


def http_json(method: str, url: str, token: str | None = None, payload=None, timeout: float = 10.0):
    headers = {}
    body = None
    if token is not None:
        headers["Authorization"] = f"Bearer {token}"
    if payload is not None:
        body = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=body, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", errors="replace")
            return resp.status, json.loads(raw) if raw.strip() else {}
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", errors="replace")
        try:
            return exc.code, json.loads(raw)
        except Exception:
            return exc.code, {"raw": raw[:200]}


def cmd_wait_x0xd(data_dir: str, timeout_s: str = "30") -> int:
    deadline = time.monotonic() + float(timeout_s)
    while time.monotonic() < deadline:
        ep = read_node_endpoint(data_dir)
        if ep is not None:
            base, token = ep
            try:
                st_h, h = http_json("GET", f"{base}/health", token=None, timeout=3.0)
                if st_h == 200 and h.get("ok") is True:
                    st_a, a = http_json("GET", f"{base}/agent", token=token, timeout=3.0)
                    if st_a == 200 and isinstance(a.get("agent_id"), str) and len(a["agent_id"]) == 64:
                        print(a["agent_id"])
                        return 0
            except Exception:
                pass
        time.sleep(0.25)
    print(f"timed out waiting for x0xd in {data_dir}", file=sys.stderr)
    return 1


def cmd_setup_cluster(dev_dir: str, rev_dir: str, con_dir: str, topic: str) -> int:
    dev_ep = read_node_endpoint(dev_dir)
    rev_ep = read_node_endpoint(rev_dir)
    con_ep = read_node_endpoint(con_dir)
    if not dev_ep or not rev_ep or not con_ep:
        print("missing node api.port or api-token", file=sys.stderr)
        return 1

    dev_base, dev_tok = dev_ep
    rev_base, rev_tok = rev_ep
    con_base, con_tok = con_ep

    # Fetch developer, reviewer, and consumer identities (public agent_ids only).
    st_d, dev_info = http_json("GET", f"{dev_base}/agent", dev_tok)
    st_r, rev_info = http_json("GET", f"{rev_base}/agent", rev_tok)
    st_c, con_info = http_json("GET", f"{con_base}/agent", con_tok)
    if st_d != 200 or st_r != 200 or st_c != 200:
        print(f"failed to fetch /agent: dev={st_d} rev={st_r} con={st_c}", file=sys.stderr)
        return 1
    dev_id = dev_info.get("agent_id", "")
    rev_id = rev_info.get("agent_id", "")
    con_id = con_info.get("agent_id", "")
    hex64 = re.compile(r"^[0-9a-f]{64}$")
    if not (hex64.match(dev_id) and hex64.match(rev_id) and hex64.match(con_id)):
        print(f"invalid agent_id(s): dev={dev_id!r} rev={rev_id!r} con={con_id!r}", file=sys.stderr)
        return 1
    if len({dev_id, rev_id, con_id}) != 3:
        print(
            f"isolated x0xd nodes MUST have 3 pairwise distinct agent_ids "
            f"(got dev={dev_id}, rev={rev_id}, con={con_id})",
            file=sys.stderr,
        )
        return 1

    # Exchange signed local cards across all 3 nodes to speed local discovery & DM fallback.
    # Consumer marks ONLY reviewer as "trusted"; developer stays "known" so listing trust
    # must come strictly from the reviewer's WoT attestation.
    cards = {}
    for role, base, tok in [("dev", dev_base, dev_tok), ("rev", rev_base, rev_tok), ("con", con_base, con_tok)]:
        st_card, card_resp = http_json("GET", f"{base}/agent/card?include_local_addresses=true", tok)
        if st_card == 200 and isinstance(card_resp.get("link"), str):
            cards[role] = card_resp["link"]

    imports = [
        (rev_base, rev_tok, cards.get("dev"), "known"),
        (rev_base, rev_tok, cards.get("con"), "known"),
        (con_base, con_tok, cards.get("dev"), "known"),
        (con_base, con_tok, cards.get("rev"), "trusted"),
        (dev_base, dev_tok, cards.get("rev"), "known"),
        (dev_base, dev_tok, cards.get("con"), "known"),
    ]
    for base, tok, link, trust in imports:
        if not link:
            continue
        try:
            st_imp, imp_body = http_json("POST", f"{base}/agent/card/import", tok, {"card": link, "trust_level": trust})
            if st_imp not in (200, 201):
                print(
                    f"warning: POST {base}/agent/card/import (trust={trust}) returned HTTP {st_imp}: {imp_body}",
                    file=sys.stderr,
                )
        except Exception as exc:
            print(
                f"warning: POST {base}/agent/card/import (trust={trust}) raised {type(exc).__name__}: {exc}",
                file=sys.stderr,
            )

    # Consumer explicitly trusts Reviewer (Web-of-Trust setup) via PATCH /contacts/:id
    # so imported machines and dm_capabilities from the card are preserved.
    st_tr, tr_body = http_json(
        "PATCH",
        f"{con_base}/contacts/{rev_id}",
        con_tok,
        {"trust_level": "trusted"},
    )
    if st_tr not in (200, 201):
        print(f"consumer failed to trust reviewer: HTTP {st_tr} {tr_body}", file=sys.stderr)
        return 1

    # Verify consumer trust table: reviewer is trusted, developer is NOT trusted.
    st_ct, ct_body = http_json("GET", f"{con_base}/contacts", con_tok)
    if st_ct != 200 or ct_body.get("ok") is not True:
        print(f"consumer GET /contacts failed: HTTP {st_ct} {ct_body}", file=sys.stderr)
        return 1
    trust_map = {c.get("agent_id"): c.get("trust_level") for c in ct_body.get("contacts", [])}
    if trust_map.get(rev_id) != "trusted":
        print(f"expected reviewer to be trusted on consumer, got {trust_map.get(rev_id)!r}", file=sys.stderr)
        return 1
    if trust_map.get(dev_id) == "trusted":
        print("developer must NOT be directly trusted on consumer", file=sys.stderr)
        return 1

    # Wait for 3-node peer mesh formation; fail loudly if the mesh never connects.
    peer_deadline = time.monotonic() + 30.0
    mesh_ok = False
    last_counts = (0, 0, 0)
    while time.monotonic() < peer_deadline:
        try:
            _, dp = http_json("GET", f"{dev_base}/peers", dev_tok, timeout=3.0)
            _, rp = http_json("GET", f"{rev_base}/peers", rev_tok, timeout=3.0)
            _, cp = http_json("GET", f"{con_base}/peers", con_tok, timeout=3.0)
            last_counts = (len(dp.get("peers", [])), len(rp.get("peers", [])), len(cp.get("peers", [])))
            if last_counts[0] >= 2 and last_counts[1] >= 1 and last_counts[2] >= 1:
                mesh_ok = True
                break
        except Exception:
            pass
        time.sleep(0.5)
    if not mesh_ok:
        print(
            f"3-node x0xd mesh failed to form within 30s (peer counts dev/rev/con={last_counts})",
            file=sys.stderr,
        )
        return 1

    # Opt-in owner identity disclosure on the 3 isolated devnet nodes so each node's
    # owner-signed AgentCertificate propagates over gossip discovery; x0xd's stranger DM
    # request queue (`queued_pending_approval` -> GET /direct/requests) requires a verified
    # sender owner certificate (otherwise non-trusted DMs receive `reject_unverified_sender`).
    for role, base, tok in [("dev", dev_base, dev_tok), ("rev", rev_base, rev_tok), ("con", con_base, con_tok)]:
        st_an, an_body = http_json(
            "POST",
            f"{base}/announce",
            tok,
            {"include_user_identity": True, "human_consent": True},
        )
        if st_an != 200 or an_body.get("ok") is not True:
            print(f"{role} POST /announce (user identity) failed: HTTP {st_an} {an_body}", file=sys.stderr)
            return 1

    cert_deadline = time.monotonic() + 30.0
    certs_converged = False
    last_announce_at = time.monotonic()
    while time.monotonic() < cert_deadline:
        st_dc, dc_body = http_json("GET", f"{dev_base}/agents/discovered/{con_id}", dev_tok, timeout=3.0)
        st_cd, cd_body = http_json("GET", f"{con_base}/agents/discovered/{dev_id}", con_tok, timeout=3.0)
        dev_sees_con_owner = st_dc == 200 and isinstance((dc_body.get("agent") or {}).get("user_id"), str)
        con_sees_dev_owner = st_cd == 200 and isinstance((cd_body.get("agent") or {}).get("user_id"), str)
        if dev_sees_con_owner and con_sees_dev_owner:
            certs_converged = True
            break
        if time.monotonic() - last_announce_at >= 3.0:
            for _, base, tok in [("dev", dev_base, dev_tok), ("con", con_base, con_tok)]:
                try:
                    http_json(
                        "POST",
                        f"{base}/announce",
                        tok,
                        {"include_user_identity": True, "human_consent": True},
                        timeout=3.0,
                    )
                except Exception:
                    pass
            last_announce_at = time.monotonic()
        time.sleep(0.5)
    if not certs_converged:
        print(
            "dev and con failed to converge verified owner identity announcements within 30s",
            file=sys.stderr,
        )
        return 1

    # Developer creates the self_keyed store; Reviewer joins it with explicit self_keyed policy.
    # Consumer is intentionally left unjoined here so devnet_runner proves the exact UI join_store
    # + post-join GET /stores policy verification path on a fresh consumer node.
    st_cr, cr_body = http_json(
        "POST",
        f"{dev_base}/stores",
        dev_tok,
        {"name": "Devnet Proof Directory", "topic": topic, "policy": "self_keyed"},
    )
    if st_cr not in (200, 201) or cr_body.get("ok") is not True:
        print(f"failed to create self_keyed store: HTTP {st_cr} {cr_body}", file=sys.stderr)
        return 1

    enc_topic = urllib.parse.quote(topic, safe="")
    st_j, j_body = http_json(
        "POST",
        f"{rev_base}/stores/{enc_topic}/join",
        rev_tok,
        {"policy": "self_keyed"},
    )
    if st_j not in (200, 201) or j_body.get("ok") is not True:
        print(f"reviewer failed to join store: HTTP {st_j} {j_body}", file=sys.stderr)
        return 1

    # Brief pause so gossip topic subscriptions propagate across the 3-node mesh.
    time.sleep(2.0)

    print(
        json.dumps(
            {
                "dev_agent_id": dev_id,
                "rev_agent_id": rev_id,
                "con_agent_id": con_id,
                "distinct_agent_ids": True,
                "owner_certs_converged": True,
                "mesh_peer_counts": {"dev": last_counts[0], "rev": last_counts[1], "con": last_counts[2]},
            }
        )
    )
    return 0


def cmd_run_runner(runner_bin: str, spec_path: str, out_path: str, devnet_manifest: str, *extra_args: str) -> int:
    # Extract the Anvil devnet test wallet key in memory ONLY for the child process.
    # Never print, log, or copy the key or manifest.
    with open(devnet_manifest, "r", encoding="utf-8") as mf:
        manifest = json.load(mf)
    evm = manifest.get("evm") or {}
    wallet_key = evm.get("wallet_private_key") or manifest.get("wallet_private_key") or ""
    if not wallet_key:
        print("devnet-manifest.json missing evm.wallet_private_key", file=sys.stderr)
        return 1

    # Scrub any inherited EVM_* overrides, X0X_HOME, or unrelated wallet secrets before running.
    child_env = {}
    for k, v in os.environ.items():
        ku = k.upper()
        if ku.startswith("EVM_") or ku.startswith("AUTONOMI_EVM_"):
            continue
        if ku in ("SECRET_KEY", "AUTONOMI_WALLET_KEY", "X0X_API_TOKEN", "X0X_HOME"):
            continue
        child_env[k] = v
    child_env["X0X_DEVNET_PROOF_OPT_IN"] = "1"
    child_env["SECRET_KEY"] = wallet_key

    proc = subprocess.run([runner_bin, *extra_args, "--spec", spec_path, "--out", out_path], env=child_env)
    return proc.returncode


def cmd_redact_file(src_path: str, dst_path: str, *secret_files: str) -> int:
    secrets = []
    for sf in secret_files:
        if not sf or not os.path.isfile(sf):
            print(f"redact-file failed: expected secret file missing: {sf!r}", file=sys.stderr)
            return 1
        try:
            with open(sf, "r", encoding="utf-8", errors="replace") as sec_f:
                raw = sec_f.read().strip()
        except OSError as exc:
            print(f"redact-file failed: could not read secret file {sf!r}: {exc}", file=sys.stderr)
            return 1
        if sf.endswith(".json"):
            try:
                obj = json.loads(raw)
            except Exception as exc:
                print(f"redact-file failed: unparseable manifest JSON {sf!r}: {exc}", file=sys.stderr)
                return 1
            evm = obj.get("evm") or {}
            found_key = False
            for cand in (evm.get("wallet_private_key"), obj.get("wallet_private_key")):
                if isinstance(cand, str) and len(cand) >= 16:
                    secrets.append(cand)
                    if cand.startswith("0x"):
                        secrets.append(cand[2:])
                    found_key = True
            if not found_key:
                print(f"redact-file failed: manifest {sf!r} yielded no wallet key", file=sys.stderr)
                return 1
        else:
            if len(raw) < 8:
                print(f"redact-file failed: secret file {sf!r} yielded secret shorter than 8 chars", file=sys.stderr)
                return 1
            secrets.append(raw)

    with open(src_path, "r", encoding="utf-8", errors="replace") as src_f:
        text = src_f.read()
    for sec in secrets:
        text = text.replace(sec, "[REDACTED]")
    text = re.sub(r"(?i)(Authorization:\s*Bearer\s+)\S+", r"\1[REDACTED]", text)
    text = re.sub(r"(?i)(Wallet key:\s*)\S+", r"\1[REDACTED]", text)
    text = re.sub(r"(?i)(SECRET_KEY=)\S+", r"\1[REDACTED]", text)
    tmp_dst = f"{dst_path}.redact.tmp.{os.getpid()}"
    try:
        with open(tmp_dst, "w", encoding="utf-8") as out_f:
            out_f.write(text)
        os.replace(tmp_dst, dst_path)
    except Exception:
        try:
            os.unlink(tmp_dst)
        except OSError:
            pass
        raise
    return 0


REQUIRED_REPORT_BOOLS = (
    "ok",
    "distinct_agent_ids",
    "consumer_joined_store_verified",
    "consumer_replicated_from_dev",
    "readback_sha256_matched",
    "manifest_published",
    "reviewer_heartbeat_published",
    "reviewer_good_attestation_published",
    "consumer_discovered_trusted",
    "consumer_auto_apply_eligible",
    "saw_tampered_key_on_con",
    "installed_binary_sha256_matched",
    "duplicate_install_refused",
    "neg_tampered_sig_rejected",
    "neg_wrong_sha256_rejected_no_file",
    "neg_scam_blocked_by_wot",
    "neg_mainnet_devnet_manifest_refused",
    "neg_cross_writer_refused",
    "neg_cross_writer_http_403",
    "neg_cross_writer_not_visible_on_con",
    "neg_unconfirmed_attestation_and_heartbeat_no_write",
    "neg_non_self_keyed_attestation_and_heartbeat_refused",
    "neg_good_without_heartbeat_not_trusted",
    "neg_wrong_digest_attestation_leaves_unranked",
    "reviewer_ui_path_good_trusted",
    "reviewer_dev_funded_good_excluded_auto_apply",
    "reviewer_replace_good_with_scam_flagged",
    "toy_sandboxed_launch_ok",
    "toy_sandboxed_output_matched",
    "hostile_unsandboxed_control_ok",
    "hostile_sandboxed_denied_token_and_loopback",
    "hostile_sandboxed_denied_home_marker_stat",
    "hostile_sandboxed_denied_real_con_token_and_port",
    "crash_probe_recorded",
    "crash_history_warning_reported",
    "neg_unconfirmed_dm_and_incident_no_send",
    "neg_incident_report_secret_refused",
    "neg_stranger_gating_honest",
    "dm_consumer_to_dev_delivered_and_receipt_ok",
    "neg_reused_logical_id_409",
    "neg_accept_once_leaves_not_trusted",
    "dm_dev_reply_read_via_history",
    "incident_report_delivered_verbatim_clean",
    "neg_queued_offline_send_cancels",
    "su_neg_shipped_unpinned_noop",
    "su_v2_uploaded_and_readback_matched",
    "su_neg_bad_signature_rejected",
    "su_neg_unpinned_key_rejected",
    "su_neg_cross_context_listing_replay_rejected",
    "su_neg_seq_not_above_installed_rejected",
    "su_neg_expired_manifest_rejected",
    "su_neg_wrong_sha256_rejected",
    "su_neg_scam_veto_rejected",
    "su_neg_readonly_install_dir_rejected",
    "su_neg_unconfirmed_apply_noop",
    "su_pos_v2_applied_and_confirmed",
    "su_rollback_crash_restores_v1_and_blocks_retry",
    "su_rollback_crash_restores_prior_and_blocks_retry",
    "su_rollback_hang_aborts_and_restores",
    "su_cleanup_artifacts_verified",
    "s8b_inspect_and_bound_quote_ok",
    "s8b_anvil_unchanged_across_quote_and_tip",
    "s8b_toys_uploaded_readback_and_published",
    "s8b_toys_discovered_installed_and_launched_sandboxed",
    "s8b_simulated_tip_ok_and_no_side_effects",
    "s8b_payout_change_warn_block_and_ack_ok",
    "s8b_negative_controls_ok",
    "s8b_shipped_passive_and_env_stripped_ok",
)


def cmd_verify_report(report_path: str) -> int:
    if not os.path.isfile(report_path):
        print(f"runner report missing: {report_path}", file=sys.stderr)
        return 1
    with open(report_path, "r", encoding="utf-8") as rf:
        report = json.load(rf)
    failed = [k for k in REQUIRED_REPORT_BOOLS if report.get(k) is not True]
    if failed:
        print(
            f"runner-report.json failed required Slice 7b assertions: {', '.join(failed)} "
            f"(error={report.get('error')!r})",
            file=sys.stderr,
        )
        return 1
    if not isinstance(report.get("toy_sandboxed_backend"), str) or not report["toy_sandboxed_backend"]:
        print("runner-report.json missing toy_sandboxed_backend", file=sys.stderr)
        return 1
    if not isinstance(report.get("crash_history_warning_text"), str) or "crash" not in report["crash_history_warning_text"].lower():
        print("runner-report.json missing crash_history_warning_text", file=sys.stderr)
        return 1
    return 0


def cmd_check_ports_closed(*port_strs: str) -> int:
    still_open = []
    for ps in port_strs:
        port = int(ps)
        in_use = False
        s_tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s_tcp.settimeout(0.3)
        try:
            if s_tcp.connect_ex(("127.0.0.1", port)) == 0:
                in_use = True
        finally:
            s_tcp.close()
        if not in_use:
            s_udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                s_udp.bind(("127.0.0.1", port))
            except OSError:
                in_use = True
            finally:
                s_udp.close()
        if in_use:
            still_open.append(port)
    print(json.dumps({"open_ports": still_open}))
    return 0 if not still_open else 1


def cmd_anvil_info(devnet_manifest: str) -> int:
    """Extracts ONLY the loopback Anvil RPC URL and public funded wallet address
    from devnet-manifest.json / Anvil eth_accounts. NEVER reads or prints any private key."""
    with open(devnet_manifest, "r", encoding="utf-8") as mf:
        manifest = json.load(mf)
    evm = manifest.get("evm") or {}
    rpc_url = evm.get("rpc_url") or manifest.get("rpc_url") or ""
    if not isinstance(rpc_url, str) or not (
        rpc_url.startswith("http://127.0.0.1:") or rpc_url.startswith("http://localhost:")
    ):
        print(f"anvil-info: missing or non-loopback evm.rpc_url: {rpc_url!r}", file=sys.stderr)
        return 1
    addr = evm.get("wallet_address") or evm.get("deployer_address") or ""
    if not (isinstance(addr, str) and re.match(r"^0x[0-9a-fA-F]{40}$", addr)):
        st, resp = http_json(
            "POST",
            rpc_url,
            token=None,
            payload={"jsonrpc": "2.0", "id": 1, "method": "eth_accounts", "params": []},
            timeout=5.0,
        )
        accounts = resp.get("result") if st == 200 and isinstance(resp, dict) else None
        if isinstance(accounts, list) and accounts and isinstance(accounts[0], str):
            addr = accounts[0]
    if not (isinstance(addr, str) and re.match(r"^0x[0-9a-fA-F]{40}$", addr)):
        print("anvil-info: could not determine public Anvil wallet address", file=sys.stderr)
        return 1
    print(json.dumps({"rpc_url": rpc_url, "wallet_addr": addr}))
    return 0


def cmd_spawn_pgrp(log_path: str, *argv: str) -> int:
    with open(log_path, "ab") as lf:
        proc = subprocess.Popen(
            list(argv),
            stdout=lf,
            stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL,
            start_new_session=True,
        )
    print(proc.pid)
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        print("missing subcommand", file=sys.stderr)
        return 2
    sub = sys.argv[1]
    args = sys.argv[2:]
    if sub == "pick-ports":
        return cmd_pick_ports(*args)
    if sub == "pack-ustar":
        return cmd_pack_ustar(*args)
    if sub == "pack-dir-ustar":
        return cmd_pack_dir_ustar(*args)
    if sub == "wait-x0xd":
        return cmd_wait_x0xd(*args)
    if sub == "setup-cluster":
        return cmd_setup_cluster(*args)
    if sub == "run-runner":
        return cmd_run_runner(*args)
    if sub == "redact-file":
        return cmd_redact_file(*args)
    if sub == "verify-report":
        return cmd_verify_report(*args)
    if sub == "check-ports-closed":
        return cmd_check_ports_closed(*args)
    if sub == "anvil-info":
        return cmd_anvil_info(*args)
    if sub == "spawn-pgrp":
        return cmd_spawn_pgrp(*args)
    print(f"unknown subcommand: {sub}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
