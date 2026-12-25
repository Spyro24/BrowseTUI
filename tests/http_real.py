#!/usr/bin/env python3
"""Real-network checks for btui's HTTP client (--dump).

Fetches a handful of public HTTPS sites over the real internet and requires
every one to come back as HTTP 2xx with sensible extracted text (--dump
prints visible text for HTML, the raw body for anything else). Needs network
access and working system trust store; not part of the default CTest run.

    python3 tests/http_real.py ./build/btui
"""

import os
import subprocess
import sys
import tempfile

BTUI = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.abspath("build/btui")

SITES = [
    ("https://example.com/", b"This domain is for use in documentation"),
    ("https://example.org/", b"This domain is for use in documentation"),
    ("https://www.iana.org/", None),
    ("https://www.gnu.org/", None),
    ("https://www.kernel.org/", None),
    ("https://www.debian.org/", None),
    ("https://www.python.org/", None),
    ("https://news.ycombinator.com/", None),
    ("https://www.rfc-editor.org/", None),
    ("https://en.wikipedia.org/wiki/HTTP", None),
    ("https://www.example.net/", b"This domain is for use in documentation"),
    ("https://httpbin.org/gzip", None),
    ("https://httpbingo.org/redirect/1", None),
]

passed = 0
failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
        print(f"ok   {name}")
    else:
        failed += 1
        print(f"FAIL {name}" + (f"  [{detail}]" if detail else ""))


def main():
    if not os.path.exists(BTUI):
        print(f"btui binary not found: {BTUI}")
        return 2
    for url, needle in SITES:
        with tempfile.TemporaryDirectory() as td:
            log_path = os.path.join(td, "btui.log")
            env = os.environ.copy()
            env["BTUI_LOG"] = log_path
            try:
                p = subprocess.run([BTUI, "--timeout", "20", "--dump", url], capture_output=True, timeout=40, env=env, cwd=td)
            except subprocess.TimeoutExpired:
                check(url, False, "subprocess timed out")
                continue
            err = p.stderr.decode("utf-8", "replace").strip()
            try:
                with open(log_path, "r", encoding="utf-8", errors="replace") as f:
                    log = f.read()
            except OSError:
                log = ""
            status_ok = [ln for ln in log.splitlines() if "dump " in ln and "-> HTTP 2" in ln]
            body_ok = p.returncode == 0 and len(p.stdout) >= 100
            needle_ok = needle is None or needle in p.stdout
            detail = f"code={p.returncode} bytes={len(p.stdout)} err={err!r} log={log.strip()[-160:]!r}"
            check(f"{url} -> HTTP 2xx with text", bool(status_ok) and body_ok and needle_ok, detail)
    print(f"\nRESULT: http_real {passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
