"""Cross-platform smoke test for the packaged Dead-Drop Arcade app (demo/offline mode)."""
import os
import subprocess
import sys
import time


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: smoke.py <binary> [out_dir]", file=sys.stderr)
        return 2
    binary = sys.argv[1]
    out_dir = sys.argv[2] if len(sys.argv) > 2 else "dist/pictures"
    os.makedirs(out_dir, exist_ok=True)
    if not os.path.isfile(binary):
        print(f"binary not found: {binary}", file=sys.stderr)
        return 1

    env = dict(os.environ)
    env["X0X_DEMO_MODE"] = "1"
    proc = subprocess.Popen(
        [binary],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    try:
        time.sleep(2.5)
        rc = proc.poll()
        if rc is not None:
            out, err = proc.communicate(timeout=2)
            print(f"dead_drop_arcade exited early with code {rc}", file=sys.stderr)
            if out:
                print(out.decode(errors="replace"), file=sys.stderr)
            if err:
                print(err.decode(errors="replace"), file=sys.stderr)
            return 1
        print("smoke ok: dead_drop_arcade stayed alive in offline demo mode")
        return 0
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)


if __name__ == "__main__":
    raise SystemExit(main())
