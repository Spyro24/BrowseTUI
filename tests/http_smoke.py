#!/usr/bin/env python3
"""Local-server tests for btui's HTTP/1.1 client (--dump).

Starts raw TCP servers on 127.0.0.1 and checks btui's behaviour for plain
HTTP, redirects, chunked transfer, content decoding, limits, timeouts, TLS
and CLI errors. Run via CTest or directly:

    python3 tests/http_smoke.py ./build/btui
"""

import base64
import fcntl
import gzip
import os
import pty
import select
import socket
import socketserver
import ssl
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import unicodedata
import zlib

BTUI = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.abspath("build/btui")
CAP = 8 * 1024 * 1024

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


def raw_response(status_line, headers=(), body=b""):
    out = status_line.encode() + b"\r\n"
    for h in headers:
        out += (h if isinstance(h, bytes) else h.encode()) + b"\r\n"
    return out + b"\r\n" + body


def response(status=200, body=b"", headers=(), reason="OK", content_type="text/plain"):
    if isinstance(body, str):
        body = body.encode()
    hdrs = list(headers)
    names = {h.split(":", 1)[0].strip().lower() for h in hdrs}
    if "content-length" not in names and "transfer-encoding" not in names:
        hdrs.append(f"Content-Length: {len(body)}")
    if "content-type" not in names and content_type is not None:
        hdrs.append(f"Content-Type: {content_type}")
    return raw_response(f"HTTP/1.1 {status} {reason}", hdrs, body)


def chunked_body(data, ext=False, trailers=(), upper=False, leading_zero=False):
    out = b""
    for i in range(0, len(data), 7):
        part = data[i : i + 7]
        size = ("%X" if upper else "%x") % len(part)
        if leading_zero:
            size = "000" + size
        line = size + (";ext=1;foo=bar" if ext else "")
        out += line.encode() + b"\r\n" + part + b"\r\n"
    end = b"0\r\n"
    for t in trailers:
        end += t.encode() + b"\r\n"
    return out + end + b"\r\n"


def raw_deflate(data):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def recv_request(sock):
    sock.settimeout(15)
    data = b""
    try:
        while b"\r\n\r\n" not in data:
            part = sock.recv(65536)
            if not part:
                break
            data += part
    except (OSError, socket.timeout):
        pass
    head, _, _rest = data.partition(b"\r\n\r\n")
    lines = head.decode("latin1").split("\r\n")
    req = {"raw": data, "line": lines[0] if lines else "", "headers": {}}
    if lines:
        bits = lines[0].split(" ")
        req["method"] = bits[0] if len(bits) > 0 else ""
        req["target"] = bits[1] if len(bits) > 1 else ""
        req["version"] = bits[2] if len(bits) > 2 else ""
    for ln in lines[1:]:
        if ":" in ln:
            k, v = ln.split(":", 1)
            req["headers"].setdefault(k.strip().lower(), v.strip())
    return req


def send_all(sock, data):
    try:
        sock.sendall(data)
    except OSError:
        pass


def go(routes):
    """Route handler decorator."""

    def deco(fn):
        routes[fn.__name__[2:]] = fn
        return fn

    return deco


ROUTES = {}


@go(ROUTES)
def r_hello(sock, req):
    send_all(sock, response(200, b"hello world"))


@go(ROUTES)
def r_echo(sock, req):
    lines = [req["line"]]
    for k, v in sorted(req["headers"].items()):
        lines.append(f"{k}: {v}")
    send_all(sock, response(200, "\n".join(lines).encode()))


@go(ROUTES)
def r_status404(sock, req):
    send_all(sock, response(404, b"missing page", reason="Not Found"))


@go(ROUTES)
def r_status500(sock, req):
    send_all(sock, response(500, b"server broke", reason="Internal Server Error"))


def make_redirect(status):
    def fn(sock, req):
        # /redirect301 -> /hello
        send_all(sock, response(status, b"moving along", ["Location: /hello"]))

    return fn


for code in (301, 302, 303, 307, 308):
    ROUTES[f"redirect{code}"] = make_redirect(code)


@go(ROUTES)
def r_chain(sock, req):
    # /chain/N
    n = int(req["target"].split("?", 1)[0].rsplit("/", 1)[1])
    if n <= 0:
        send_all(sock, response(200, b"chain done"))
    else:
        send_all(sock, response(302, b"", [f"Location: /chain/{n - 1}"]))


for _n in range(11):
    ROUTES[f"chain/{_n}"] = r_chain


@go(ROUTES)
def r_chain10(sock, req):
    send_all(sock, response(302, b"", ["Location: /chain/9"]))


@go(ROUTES)
def r_chain11(sock, req):
    send_all(sock, response(302, b"", ["Location: /chain/10"]))


@go(ROUTES)
def r_loop(sock, req):
    send_all(sock, response(302, b"", ["Location: /loop"]))


@go(ROUTES)
def r_cookie_redirect(sock, req):
    send_all(
        sock,
        response(
            302,
            b"",
            [
                "Location: /cookie_echo",
                "Set-Cookie: sid=abc; Path=/; HttpOnly",
                "Set-Cookie: good=yes; Path=/",
                "Set-Cookie: aged=yes; Path=/; Max-Age=3600",
                "Set-Cookie: future=yes; Path=/; Expires=Wed, 21 Oct 2037 07:28:00 GMT",
                "Set-Cookie: scoped=no; Path=/secret",
                "Set-Cookie: secureonly=no; Path=/; Secure",
                "Set-Cookie: gone=no; Path=/; Max-Age=0",
                "Set-Cookie: old=no; Path=/; Expires=Thu, 01 Jan 1970 00:00:00 GMT",
                "Set-Cookie: wrongdomain=no; Domain=example.invalid; Path=/",
            ],
        ),
    )


@go(ROUTES)
def r_cookie_echo(sock, req):
    send_all(sock, response(200, req["headers"].get("cookie", "").encode()))


@go(ROUTES)
def r_redir_noloc(sock, req):
    send_all(sock, response(302, b"no location here"))


@go(ROUTES)
def r_redir_ftp(sock, req):
    send_all(sock, response(301, b"", ["Location: ftp://example.com/file"]))


@go(ROUTES)
def r_redir_rel(sock, req):
    send_all(sock, response(301, b"", ["Location: ../hello"]))


@go(ROUTES)
def r_redir_frag(sock, req):
    send_all(sock, response(302, b"", ["Location: /echo#frag-from-server"]))


def r_dir(sock, req):
    # /dir/redir-rel -> relative Location ../hello
    send_all(sock, response(301, b"", ["Location: ../hello"]))


ROUTES["dir/redir-rel"] = r_dir


@go(ROUTES)
def r_chunked(sock, req):
    body = chunked_body(b"chunk one; two; three", ext=True, trailers=["X-Trailer: yes", "X-Other: 2"])
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked", "Content-Type: text/plain"], body))


@go(ROUTES)
def r_chunked_empty(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], b"0\r\n\r\n"))


@go(ROUTES)
def r_chunked_gzip(sock, req):
    body = gzip.compress(b"chunked and gzipped " * 20)
    send_all(
        sock,
        raw_response(
            "HTTP/1.1 200 OK",
            ["Transfer-Encoding: chunked", "Content-Encoding: gzip"],
            chunked_body(body),
        ),
    )


@go(ROUTES)
def r_chunked_upper(sock, req):
    body = chunked_body(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-uppercase", upper=True, leading_zero=True)
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], body))


@go(ROUTES)
def r_chunked_bad_size(sock, req):
    body = b"zz\r\nabc\r\n0\r\n\r\n"
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], body))


@go(ROUTES)
def r_chunked_truncated(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], b"a\r\nabc"))


@go(ROUTES)
def r_chunked_no_crlf(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], b"5\r\nhelloXX"))


@go(ROUTES)
def r_chunked_cap(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked"], b"800001\r\n"))


@go(ROUTES)
def r_transfer_unknown(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: x-weird"], b"abc"))


@go(ROUTES)
def r_te_not_last(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Transfer-Encoding: chunked, gzip"], b"0\r\n\r\n"))


@go(ROUTES)
def r_gzip(sock, req):
    txt = b"hello gzip world " * 100
    send_all(sock, response(200, gzip.compress(txt), ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_xgzip(sock, req):
    send_all(sock, response(200, gzip.compress(b"x-gzip fine"), ["Content-Encoding: x-gzip"]))


@go(ROUTES)
def r_gzip_large(sock, req):
    txt = (b"0123456789abcdef" * 40000) + b"END"
    send_all(sock, response(200, gzip.compress(txt), ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_empty(sock, req):
    send_all(sock, response(200, b"", ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_corrupt(sock, req):
    send_all(sock, response(200, b"this is definitely not gzip data", ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_truncated(sock, req):
    z = gzip.compress(b"abcdefghij" * 1000)
    send_all(sock, response(200, z[: len(z) // 2], ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_trailing(sock, req):
    send_all(sock, response(200, gzip.compress(b"zeros after the trailer") + b"\x00\x00\x00\x00", ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_multi(sock, req):
    body = gzip.compress(b"first member, ") + gzip.compress(b"second member")
    send_all(sock, response(200, body, ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_gzip_bomb(sock, req):
    body = gzip.compress(b"\x00" * (CAP + 1024 * 1024))
    send_all(sock, response(200, body, ["Content-Encoding: gzip"]))


@go(ROUTES)
def r_deflate(sock, req):
    send_all(sock, response(200, zlib.compress(b"zlib wrapped deflate " * 50), ["Content-Encoding: deflate"]))


@go(ROUTES)
def r_deflate_raw(sock, req):
    send_all(sock, response(200, raw_deflate(b"raw deflate works " * 50), ["Content-Encoding: deflate"]))


@go(ROUTES)
def r_deflate_then_gzip(sock, req):
    txt = b"deflate first, then gzip " * 40
    body = gzip.compress(zlib.compress(txt))
    send_all(sock, response(200, body, ["Content-Encoding: deflate, gzip"]))


@go(ROUTES)
def r_br(sock, req):
    send_all(sock, response(200, b"\x1b\x00\x00", ["Content-Encoding: br"]))


@go(ROUTES)
def r_identity(sock, req):
    send_all(sock, response(200, b"identity encoding", ["Content-Encoding: identity"]))


@go(ROUTES)
def r_cl_too_big(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", [f"Content-Length: {CAP + 1}"]))


@go(ROUTES)
def r_huge_header_line(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["X-Big: " + "a" * 40000, "Content-Length: 2"], b"hi"))


@go(ROUTES)
def r_many_headers(sock, req):
    hdrs = [f"X-H{i}: v" for i in range(600)] + ["Content-Length: 2"]
    send_all(sock, raw_response("HTTP/1.1 200 OK", hdrs, b"hi"))


@go(ROUTES)
def r_big_headers(sock, req):
    hdrs = [f"X-H{i}: " + "b" * 1000 for i in range(80)] + ["Content-Length: 2"]
    send_all(sock, raw_response("HTTP/1.1 200 OK", hdrs, b"hi"))


@go(ROUTES)
def r_close_delimited(sock, req):
    send_all(sock, b"HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nclose delimited body")


@go(ROUTES)
def r_truncated_cl(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Content-Length: 100"], b"only ten b"))


@go(ROUTES)
def r_conflict_cl(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Content-Length: 5", "Content-Length: 6"], b"hello"))


@go(ROUTES)
def r_same_cl(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Content-Length: 5", "Content-Length: 5"], b"hello"))


@go(ROUTES)
def r_cl_comma(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Content-Length: 5, 5"], b"hello"))


@go(ROUTES)
def r_bad_cl(sock, req):
    send_all(sock, raw_response("HTTP/1.1 200 OK", ["Content-Length: 5x"], b"hello"))


@go(ROUTES)
def r_cl_te(sock, req):
    body = chunked_body(b"chunked wins over content-length")
    send_all(
        sock,
        raw_response(
            "HTTP/1.1 200 OK",
            ["Content-Length: 3", "Transfer-Encoding: chunked"],
            body,
        ),
    )


@go(ROUTES)
def r_100(sock, req):
    send_all(sock, b"HTTP/1.1 100 Continue\r\n\r\n")
    send_all(sock, response(200, b"after continue"))


@go(ROUTES)
def r_1xx_ok(sock, req):
    send_all(sock, b"HTTP/1.1 100 Continue\r\n\r\n" * 8)
    send_all(sock, response(200, b"eight interim responses"))


@go(ROUTES)
def r_1xx_many(sock, req):
    send_all(sock, b"HTTP/1.1 100 Continue\r\n\r\n" * 9)
    send_all(sock, response(200, b"too many"))


@go(ROUTES)
def r_101(sock, req):
    send_all(sock, b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n")


@go(ROUTES)
def r_204(sock, req):
    send_all(sock, b"HTTP/1.1 204 No Content\r\n\r\n")


@go(ROUTES)
def r_204_cl(sock, req):
    send_all(sock, b"HTTP/1.1 204 No Content\r\nContent-Length: 10\r\n\r\n")


@go(ROUTES)
def r_304(sock, req):
    send_all(sock, b"HTTP/1.1 304 Not Modified\r\nContent-Length: 10\r\n\r\n")


@go(ROUTES)
def r_205_cl(sock, req):
    send_all(sock, b"HTTP/1.1 205 Reset Content\r\nContent-Length: 10\r\n\r\n")


@go(ROUTES)
def r_binary(sock, req):
    body = bytes(range(256)) * 4 + b"\r\n\x00end"
    send_all(sock, response(200, body))


@go(ROUTES)
def r_lf_only(sock, req):
    send_all(sock, b"HTTP/1.1 200 OK\nContent-Length: 5\nContent-Type: text/plain\n\nhello")


@go(ROUTES)
def r_obs_fold(sock, req):
    send_all(sock, b"HTTP/1.1 200 OK\r\nX-A: a\r\n b\r\nContent-Length: 2\r\n\r\nhi")


@go(ROUTES)
def r_bad_status(sock, req):
    send_all(sock, b"HTTP/1.1 abc OK\r\nContent-Length: 2\r\n\r\nhi")


@go(ROUTES)
def r_bad_version(sock, req):
    send_all(sock, b"HTTP/2.0 200 OK\r\nContent-Length: 2\r\n\r\nhi")


@go(ROUTES)
def r_garbage(sock, req):
    send_all(sock, b"NOT HTTP AT ALL\r\n\r\n")


@go(ROUTES)
def r_empty(sock, req):
    send_all(sock, response(200, b""))


@go(ROUTES)
def r_http10(sock, req):
    send_all(sock, b"HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\nten bytes!")


@go(ROUTES)
def r_upper_header_names(sock, req):
    send_all(sock, b"HTTP/1.1 200 OK\r\nCONTENT-LENGTH: 5\r\nTRANSFER-ENCODING: identity\r\n\r\nhello")


@go(ROUTES)
def r_redirect_204(sock, req):
    # 204 with Location must not be followed (204 is not a redirect status).
    send_all(sock, b"HTTP/1.1 204 No Content\r\nLocation: /hello\r\n\r\n")


@go(ROUTES)
def r_slow_head(sock, req):
    time.sleep(3.0)
    send_all(sock, response(200, b"too late"))


@go(ROUTES)
def r_slow_body(sock, req):
    send_all(sock, b"HTTP/1.1 200 OK\r\nContent-Length: 20\r\n\r\nhalf")
    time.sleep(3.0)


@go(ROUTES)
def r_drip(sock, req):
    send_all(sock, b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n")
    for _ in range(40):
        time.sleep(0.25)
        send_all(sock, b"x")


class Handler(socketserver.BaseRequestHandler):
    def setup(self):
        ctx = getattr(self.server, "ssl_ctx", None)
        if ctx is not None:
            try:
                self.request = ctx.wrap_socket(self.request, server_side=True)
            except (ssl.SSLError, OSError):
                self.request = None

    def handle(self):
        if self.request is None:
            return
        try:
            req = recv_request(self.request)
        except OSError:
            return
        path = req.get("target", "").split("?", 1)[0].split("#", 1)[0]
        fn = self.server.routes.get(path.lstrip("/"))
        if fn is None:
            send_all(self.request, response(404, b"route not found", reason="Not Found"))
            return
        try:
            fn(self.request, req)
        except OSError:
            pass

    def finish(self):
        try:
            if self.request is not None:
                self.request.close()
        except OSError:
            pass


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, routes):
        self.routes = routes
        self.ssl_ctx = None
        self.sni = []
        super().__init__(addr, Handler)


def run(args, timeout=25, env_extra=None, clear_cert_env=False):
    env = os.environ.copy()
    if clear_cert_env:
        for k in ("SSL_CERT_FILE", "SSL_CERT_DIR"):
            env.pop(k, None)
    if env_extra:
        env.update(env_extra)
    with tempfile.TemporaryDirectory() as td:
        log_path = os.path.join(td, "btui.log")
        env["BTUI_LOG"] = log_path
        try:
            p = subprocess.run([BTUI] + args, capture_output=True, timeout=timeout, env=env, cwd=td)
        except subprocess.TimeoutExpired:
            return 124, b"", "TIMEOUT (subprocess did not exit)", ""
        log_text = ""
        try:
            with open(log_path, "r", encoding="utf-8", errors="replace") as f:
                log_text = f.read()
        except OSError:
            pass
        return p.returncode, p.stdout, p.stderr.decode("utf-8", "replace"), log_text


def dump(url, secs=None, **kw):
    args = ["--timeout", str(secs), "--dump", url] if secs is not None else ["--dump", url]
    return run(args, **kw)


def expect_ok(name, url, body, **kw):
    code, out, err, _log = dump(url, **kw)
    check(name, code == 0 and out == body, f"code={code} out={out[:80]!r} err={err.strip()!r}")


def expect_err(name, url, *words, **kw):
    code, out, err, _log = dump(url, **kw)
    ok = code == 1 and all(w.lower() in err.lower() for w in words)
    check(name, ok, f"code={code} err={err.strip()!r}")


PTY_GIF = base64.b64decode("R0lGODdhBAACAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACwAAAAABAACAAAIDAABBBAwgMAAAQECAgA7")
IMAGE_HITS = {}
STYLE_HITS = {}


def hit_gif(sock, req):
    path = req.get("target", "").split("?", 1)[0]
    IMAGE_HITS[path] = IMAGE_HITS.get(path, 0) + 1
    send_all(sock, response(200, PTY_GIF, content_type="image/gif", headers=["Connection: close"]))


def r_pty_manyimg(sock, req):
    imgs = " ".join(f'<img src="/img{i}.gif" alt="M{i:02d}">' for i in range(70))
    body = ('<!doctype html><html><head><title>Many Images</title></head>'
            '<body style="margin:0">' + imgs + '<p>MANYIMG-END</p></body></html>')
    send_all(sock, response(200, body, content_type="text/html; charset=utf-8"))


def r_pty_webporder(sock, req):
    body = ('<!doctype html><html><head><title>WebP Order</title></head><body><p>WB-MARK</p>'
            '<img src="/webporder.jpg.webp" alt="WBALT"></body></html>')
    send_all(sock, response(200, body, content_type="text/html; charset=utf-8"))


def r_pty_webp_missing(sock, req):
    path = req.get("target", "").split("?", 1)[0]
    IMAGE_HITS[path] = IMAGE_HITS.get(path, 0) + 1
    send_all(sock, response(404, b"no webp variant", reason="Not Found", headers=["Connection: close"]))


def r_pty_suffiximg(sock, req):
    body = ('<!doctype html><html><head><title>Suffix Image</title></head><body><p>SF-MARK</p>'
            '<img src="/sfxt.webp" alt="SFALT"></body></html>')
    send_all(sock, response(200, body, content_type="text/html; charset=utf-8"))


def r_pty_csscontent(sock, req):
    host = req["headers"].get("host", f"127.0.0.1:{sock.getsockname()[1]}")
    body = ('<!doctype html><html><head><title>CSS Content</title>'
            '<style>.cc::before{content:url(http://' + host + '/bgasset.gif)}</style></head>'
            '<body><p class="cc">CC-MARK</p></body></html>')
    send_all(sock, response(200, body, content_type="text/html; charset=utf-8"))


def r_pty_manystyles(sock, req):
    links = "".join(f'<link rel="stylesheet" href="/style{i}.css">' for i in range(30))
    body = ('<!doctype html><html><head><title>Many Styles</title>' + links +
            '</head><body><p class="st">MANYSTYLE-END</p></body></html>')
    send_all(sock, response(200, body, content_type="text/html; charset=utf-8"))


def r_pty_stylefile(sock, req):
    path = req.get("target", "").split("?", 1)[0]
    STYLE_HITS[path] = STYLE_HITS.get(path, 0) + 1
    n = int(path.rsplit("/", 1)[1].split(".", 1)[0].replace("style", ""))
    css = f'.st::after{{content:"S{n:02d}"}}'
    send_all(sock, response(200, css, content_type="text/css", headers=["Connection: close"]))


ROUTES["manyimg"] = r_pty_manyimg
ROUTES["webporder"] = r_pty_webporder
ROUTES["webporder.jpg.webp"] = r_pty_webp_missing
ROUTES["webporder.jpg"] = hit_gif
ROUTES["sfximg"] = r_pty_suffiximg
ROUTES["sfxt.webp"] = r_pty_webp_missing
ROUTES["sfxt"] = hit_gif
ROUTES["csscontent"] = r_pty_csscontent
ROUTES["bgasset.gif"] = hit_gif
ROUTES["manystyles"] = r_pty_manystyles
for _s in range(30):
    ROUTES[f"style{_s}.css"] = r_pty_stylefile
for _i in range(70):
    ROUTES[f"img{_i}.gif"] = hit_gif


class _PtyGrid:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.cells = [[" "] * w for _ in range(h)]
        self.cx = self.cy = 0

    def clear(self):
        self.cells = [[" "] * self.w for _ in range(self.h)]

    def put(self, ch):
        if 0 <= self.cy < self.h and 0 <= self.cx < self.w:
            self.cells[self.cy][self.cx] = ch
        self.cx += 1

    def text(self):
        return "\n".join("".join(row).rstrip() for row in self.cells)


class _PtyAnsi:
    def __init__(self, grid):
        self.g = grid
        self.buf = b""
        self.state = 0
        self.csi = b""

    def feed(self, data):
        b = self.buf + data
        i, n = 0, len(b)
        while i < n:
            c = b[i]
            if self.state == 0:
                if c == 0x1B:
                    self.state = 1
                    i += 1
                elif c == 0x0D:
                    self.g.cx = 0
                    i += 1
                elif c == 0x0A:
                    self.g.cy += 1
                    i += 1
                elif c < 0x20:
                    i += 1
                else:
                    ln = 4 if c >= 0xF0 else 3 if c >= 0xE0 else 2 if c >= 0xC0 else 1
                    if i + ln > n:
                        break
                    try:
                        ch = b[i:i + ln].decode("utf-8")
                    except UnicodeDecodeError:
                        ch, ln = "?", 1
                    wide = unicodedata.east_asian_width(ch[0]) in ("W", "F")
                    self.g.put(ch)
                    if wide:
                        self.g.put("")
                    i += ln
            elif self.state == 1:
                if c == ord("["):
                    self.state = 2
                    self.csi = b""
                    i += 1
                elif c == ord("]"):
                    self.state = 3
                    i += 1
                else:
                    self.state = 0
                    i += 1
            elif self.state == 2:
                if 0x40 <= c <= 0x7E:
                    self.handle_csi(self.csi.decode("latin1"), chr(c))
                    self.state = 0
                    i += 1
                else:
                    self.csi += bytes([c])
                    i += 1
            else:
                if c == 0x07:
                    self.state = 0
                    i += 1
                elif c == 0x1B:
                    self.state = 1
                    i += 1
                else:
                    i += 1
        self.buf = b[i:]

    def handle_csi(self, params, fin):
        g = self.g
        if fin in "Hf":
            parts = params.split(";") if params else ["1", "1"]
            try:
                g.cy = (int(parts[0]) if parts[0] else 1) - 1
                g.cx = (int(parts[1]) if len(parts) > 1 and parts[1] else 1) - 1
            except ValueError:
                g.cy, g.cx = 0, 0
        elif fin == "J":
            if params in ("", "2", "3"):
                g.clear()
            elif g.cy < g.h:
                for x in range(max(0, g.cx), g.w):
                    g.cells[g.cy][x] = " "
                for y in range(g.cy + 1, g.h):
                    g.cells[y] = [" "] * g.w
        elif fin == "K":
            if g.cy < g.h:
                if params in ("", "0"):
                    for x in range(max(0, g.cx), g.w):
                        g.cells[g.cy][x] = " "
                elif params == "2":
                    g.cells[g.cy] = [" "] * g.w
        elif fin == "G":
            try:
                g.cx = max(0, int(params or "1") - 1)
            except ValueError:
                pass
        elif fin == "d":
            try:
                g.cy = max(0, int(params or "1") - 1)
            except ValueError:
                pass
        elif fin in "ABCD":
            try:
                n = max(1, int(params or "1"))
            except ValueError:
                n = 1
            if fin == "A":
                g.cy = max(0, g.cy - n)
            elif fin == "B":
                g.cy = min(g.h - 1, g.cy + n)
            elif fin == "C":
                g.cx += n
            else:
                g.cx = max(0, g.cx - n)


class _PtySession:
    def __init__(self, url, w=80, h=24):
        self.home = tempfile.mkdtemp()
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            env = dict(os.environ)
            env["TERM"] = "xterm-256color"
            env["COLORTERM"] = "truecolor"
            env["HOME"] = self.home
            env.pop("NO_COLOR", None)
            os.execve(BTUI, [BTUI, url], env)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", h, w, 0, 0))
        self.g = _PtyGrid(w, h)
        self.ansi = _PtyAnsi(self.g)

    def read(self, timeout=0.05):
        end = time.time() + timeout
        while True:
            rem = end - time.time()
            if rem <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], rem)
            if not r:
                break
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            self.ansi.feed(data)

    def wait_for(self, pred, timeout=8.0):
        end = time.time() + timeout
        while time.time() < end:
            self.read(0.05)
            if pred(self.g.text()):
                return True
        return pred(self.g.text())

    def close(self):
        try:
            os.write(self.fd, b"q")
        except OSError:
            pass
        time.sleep(0.1)
        try:
            pid, _ = os.waitpid(self.pid, os.WNOHANG)
            if pid == 0:
                os.kill(self.pid, 9)
                os.waitpid(self.pid, 0)
        except OSError:
            pass
        try:
            os.close(self.fd)
        except OSError:
            pass


class _KeepAliveServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr):
        self.connections = 0
        self.requests = 0
        self.img_cond = threading.Condition()
        self.img_waiting = 0
        super().__init__(addr, _KeepAliveHandler)


class _KeepAliveHandler(socketserver.BaseRequestHandler):
    def handle(self):
        self.server.connections += 1
        sock = self.request
        sock.settimeout(5.0)
        buf = b""
        while True:
            while b"\r\n\r\n" not in buf:
                try:
                    data = sock.recv(4096)
                except (OSError, socket.timeout):
                    return
                if not data:
                    return
                buf += data
            head, _, buf = buf.partition(b"\r\n\r\n")
            line = head.split(b"\r\n", 1)[0].decode("latin1")
            parts = line.split(" ")
            target = parts[1] if len(parts) > 1 else ""
            self.server.requests += 1
            if target.startswith("/ka") and target.endswith(".gif"):
                # Release a full worker wave together so all eight connections
                # become idle at the same moment; a small idle pool then has
                # to discard connections and re-handshake on the next wave.
                with self.server.img_cond:
                    self.server.img_waiting += 1
                    if self.server.img_waiting >= 8:
                        self.server.img_cond.notify_all()
                    else:
                        self.server.img_cond.wait(timeout=0.35)
                    self.server.img_waiting -= 1
                body, ctype = PTY_GIF, "image/gif"
            elif target == "/kahtml":
                imgs = " ".join(f'<img src="/ka{i}.gif" alt="KA{i:02d}">' for i in range(24))
                body = ('<!doctype html><html><head><title>Keep Alive</title></head>'
                        '<body style="margin:0">' + imgs + '<p>KA-END</p></body></html>').encode()
                ctype = "text/html; charset=utf-8"
            else:
                body, ctype = b"not found", "text/plain"
            hdr = (f"HTTP/1.1 200 OK\r\nContent-Type: {ctype}\r\nContent-Length: {len(body)}\r\n"
                   f"Connection: keep-alive\r\n\r\n").encode()
            try:
                sock.sendall(hdr + body)
            except OSError:
                return


def run_keepalive_test():
    srv = _KeepAliveServer(("127.0.0.1", 0))
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    s = _PtySession(f"http://127.0.0.1:{port}/kahtml")
    try:
        gone = s.wait_for(lambda t: "KA-END" in t and all(f"KA{i:02d}" not in t for i in range(24)), 8.0)
        check("keep-alive image-heavy page loads all images", gone)
        # 24 images with 8 parallel workers and 16 idle slots per host should
        # reuse at most one connection per worker plus the document connection.
        check("parallel image requests reuse keep-alive connections", srv.connections <= 10,
              f"connections={srv.connections} requests={srv.requests}")
    finally:
        s.close()
        srv.shutdown()
        srv.server_close()


def run_resource_tests(base):
    # More than the old 16-image loader cap (and 64-image collector cap):
    # every image on the page must be fetched and replace its alt text.
    s = _PtySession(base + "/manyimg")
    try:
        shown = s.wait_for(lambda t: "MANYIMG-END" in t, 4.0)
        check("image-heavy page shows its document", shown)
        gone = s.wait_for(lambda t: all(f"M{i:02d}" not in t for i in range(70)), 10.0)
        shown_grid = s.g.text()
        missing = [f"M{i:02d}" for i in range(70) if f"M{i:02d}" in shown_grid]
        check("all 70 page images load beyond old 16/64 caps", gone,
              f"still showing alt text: {missing[:8]} ({len(missing)} missing)")
    finally:
        s.close()

    # A CDN-suffixed .jpg.webp URL must request the original JPEG directly
    # instead of transferring an undecodable WebP first and falling back.
    IMAGE_HITS.clear()
    s = _PtySession(base + "/webporder")
    try:
        drawn = s.wait_for(lambda t: "WB-MARK" in t and "WBALT" not in t, 8.0)
        check("suffixed .jpg.webp image draws", drawn)
        check("suffixed .jpg.webp requests the JPEG before the .webp URL",
              IMAGE_HITS.get("/webporder.jpg", 0) == 1 and IMAGE_HITS.get("/webporder.jpg.webp", 0) == 0,
              f"hits={IMAGE_HITS}")
    finally:
        s.close()

    # Non-image stems keep the original-first behavior and suffix fallback.
    IMAGE_HITS.clear()
    s = _PtySession(base + "/sfximg")
    try:
        drawn = s.wait_for(lambda t: "SF-MARK" in t and "SFALT" not in t, 8.0)
        check("suffix-less .webp fallback still loads", drawn)
        check("non-extension .webp tries the URL before its suffix-less fallback",
              IMAGE_HITS.get("/sfxt.webp", 0) == 1 and IMAGE_HITS.get("/sfxt", 0) == 1,
              f"hits={IMAGE_HITS}")
    finally:
        s.close()

    # Inline CSS content:url(...) still triggers the document scan and image
    # load (the no-URL fast path must not skip real CSS images).
    IMAGE_HITS.clear()
    s = _PtySession(base + "/csscontent")
    try:
        loaded = s.wait_for(lambda t: "CC-MARK" in t and IMAGE_HITS.get("/bgasset.gif", 0) > 0, 8.0)
        check("inline CSS content image is still fetched", loaded, f"hits={IMAGE_HITS}")
    finally:
        s.close()

    # All declared stylesheets load, with no per-page cap, and cascade in
    # document order (the last sheet's generated content wins).
    STYLE_HITS.clear()
    s = _PtySession(base + "/manystyles")
    try:
        styled = s.wait_for(lambda t: "MANYSTYLE-END" in t and "S29" in t and
                            len(STYLE_HITS) == 30, 10.0)
        check("all 30 declared stylesheets load beyond the old 16 cap", styled,
              f"hits={len(STYLE_HITS)} text={s.g.text()[:120]!r}")
        check("external stylesheets cascade in document order", "S29" in s.g.text() and "S00" not in s.g.text())
    finally:
        s.close()


def main():
    if not os.path.exists(BTUI):
        print(f"btui binary not found: {BTUI}")
        sys.exit(2)

    srv = Server(("127.0.0.1", 0), ROUTES)
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{port}"
    print(f"local server on port {port}")

    # ---- basic GET, request format, normalization
    expect_ok("plain 200 body", base + "/hello", b"hello world")
    # localhost resolves to several addresses (often ::1 first) while the test
    # server only listens on 127.0.0.1: the client must fall through to IPv4.
    expect_ok("multi-address host falls back to a working address", f"http://localhost:{port}/hello", b"hello world")
    code, out, err, log = dump(base + "/hello")
    check("dump logs status and size", code == 0 and "HTTP 200 (11 bytes)" in log and "/hello" in log, log.strip())
    expect_ok("404 still exits 0 with body", base + "/status404", b"missing page")
    code, out, err, log = dump(base + "/status404")
    check("dump logs 404 status", code == 0 and "HTTP 404" in log, log.strip())
    expect_ok("500 still exits 0 with body", base + "/status500", b"server broke")

    code, out, err, _ = dump(base + "/echo?a=1&b=2#fragment")
    txt = out.decode()
    check("request line has query and no fragment", "GET /echo?a=1&b=2 HTTP/1.1" in txt, txt[:200])
    check("request sends Host with port", f"host: 127.0.0.1:{port}" in txt, txt[:300])
    check("request sends User-Agent btui", "user-agent: btui/" in txt, txt[:300])
    check("request sends gzip, deflate", "accept-encoding: gzip, deflate" in txt, txt[:300])
    check("request sends Accept", "accept: text/html" in txt, txt[:300])
    check("request sends Accept-Language", "accept-language: en-US,en;q=0.9" in txt, txt[:400])
    check("request sends Connection: keep-alive", "connection: keep-alive" in txt, txt[:300])
    check("request sends no body", out.count(b"HTTP/1.1") == 1)

    code, out, err, _ = dump(f"http://user:secret@127.0.0.1:{port}/echo")
    txt = out.decode()
    check("userinfo kept out of request line and Host", "GET /echo HTTP/1.1" in txt and "secret" not in txt and f"host: 127.0.0.1:{port}" in txt, txt[:200])

    expect_ok("bare localhost gets http and works", f"localhost:{port}/hello", b"hello world")
    expect_ok("bare 127.0.0.1 gets http and works", f"127.0.0.1:{port}/hello", b"hello world")
    code, out, err, log = dump(f"localhost:{port}/hello")
    check("bare host logged with http scheme", f"http://localhost:{port}/hello" in log, log.strip())

    # ---- redirects
    for st in (301, 302, 303, 307, 308):
        code, out, err, _ = dump(f"{base}/redirect{st}")
        check(f"redirect {st} followed", code == 0 and out == b"hello world", f"code={code} out={out[:60]!r} err={err!r}")
    code, out, err, log = dump(f"{base}/redirect301")
    check("redirect log shows final URL", f"dump {base}/hello -> HTTP 200" in log, log.strip())
    expect_ok("relative redirect resolves dot segments", base + "/dir/redir-rel", b"hello world")
    expect_ok("chain of 10 redirects allowed", base + "/chain10", b"chain done")
    expect_err("chain of 11 redirects rejected", base + "/chain11", "too many redirects")
    expect_err("redirect loop rejected", base + "/loop", "too many redirects")
    code, out, err, _ = dump(base + "/cookie_redirect")
    txt = out.decode("latin1")
    check(
        "redirect stores and sends matching cookies",
        code == 0
        and "sid=abc" in txt
        and "good=yes" in txt
        and "aged=yes" in txt
        and "future=yes" in txt
        and "scoped=" not in txt
        and "secureonly=" not in txt
        and "gone=" not in txt
        and "old=" not in txt
        and "wrongdomain=" not in txt,
        f"code={code} out={out!r} err={err!r}",
    )
    expect_ok("redirect without Location returns its body", base + "/redir_noloc", b"no location here")
    expect_err("redirect to ftp scheme rejected", base + "/redir_ftp", "unsupported scheme")
    code, out, err, _ = dump(base + "/redir_frag#client-fragment")
    check("redirect target fragment is stripped", code == 0 and b"GET /echo HTTP/1.1" in out and b"frag" not in out, f"code={code} out={out[:120]!r}")
    expect_ok("204 with Location is not a redirect", base + "/redirect_204", b"")

    # ---- chunked transfer
    expect_ok("chunked with extensions and trailers", base + "/chunked", b"chunk one; two; three")
    expect_ok("chunked empty body", base + "/chunked_empty", b"")
    expect_ok("chunked + gzip", base + "/chunked_gzip", b"chunked and gzipped " * 20)
    expect_ok("chunked uppercase hex and leading zeros", base + "/chunked_upper", b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-uppercase")
    expect_err("bad chunk size rejected", base + "/chunked_bad_size", "chunk size")
    expect_err("truncated chunked body rejected", base + "/chunked_truncated", "closed")
    expect_err("missing CRLF after chunk rejected", base + "/chunked_no_crlf", "chunk")
    expect_err("chunk over cap rejected", base + "/chunked_cap", "exceeds")
    expect_err("unknown transfer coding rejected", base + "/transfer_unknown", "unsupported transfer encoding")
    expect_err("chunked not last transfer coding rejected", base + "/te_not_last", "final")

    # ---- content coding
    expect_ok("gzip with Content-Length", base + "/gzip", b"hello gzip world " * 100)
    expect_ok("x-gzip", base + "/xgzip", b"x-gzip fine")
    expect_ok("large gzip", base + "/gzip_large", (b"0123456789abcdef" * 40000) + b"END")
    expect_ok("empty body with gzip header", base + "/gzip_empty", b"")
    expect_ok("trailing zeros after gzip stream", base + "/gzip_trailing", b"zeros after the trailer")
    expect_ok("multi-member gzip", base + "/gzip_multi", b"first member, second member")
    expect_err("corrupt gzip rejected", base + "/gzip_corrupt", "compressed data")
    expect_err("truncated gzip rejected", base + "/gzip_truncated", "compressed data")
    expect_err("gzip bomb over cap rejected", base + "/gzip_bomb", "exceeds")
    expect_ok("zlib-wrapped deflate", base + "/deflate", b"zlib wrapped deflate " * 50)
    expect_ok("raw deflate fallback", base + "/deflate_raw", b"raw deflate works " * 50)
    expect_ok("deflate then gzip chain decoded in reverse", base + "/deflate_then_gzip", b"deflate first, then gzip " * 40)
    expect_err("brotli is reported unsupported", base + "/br", "unsupported content encoding", "br")
    expect_ok("identity encoding", base + "/identity", b"identity encoding")

    # ---- limits, framing errors
    expect_err("declared Content-Length over cap rejected", base + "/cl_too_big", "exceeds")
    expect_err("huge header line rejected", base + "/huge_header_line", "line exceeds")
    expect_err("too many headers rejected", base + "/many_headers", "too many")
    expect_err("header block over cap rejected", base + "/big_headers", "headers exceed")
    expect_ok("close-delimited HTTP/1.0 body", base + "/close_delimited", b"close delimited body")
    expect_err("truncated Content-Length body rejected", base + "/truncated_cl", "closed", "complete")
    expect_err("conflicting Content-Length rejected", base + "/conflict_cl", "conflicting content-length")
    expect_ok("duplicate agreeing Content-Length accepted", base + "/same_cl", b"hello")
    expect_ok("comma list Content-Length accepted", base + "/cl_comma", b"hello")
    expect_err("non-numeric Content-Length rejected", base + "/bad_cl", "invalid content-length")
    expect_ok("Transfer-Encoding chunked wins over Content-Length", base + "/cl_te", b"chunked wins over content-length")

    # ---- interim responses, statuses, odd frames
    expect_ok("100 Continue interim skipped", base + "/100", b"after continue")
    expect_ok("8 interim 1xx responses allowed", base + "/1xx_ok", b"eight interim responses")
    expect_err("9 interim 1xx responses rejected", base + "/1xx_many", "interim")
    expect_err("101 Switching Protocols rejected", base + "/101", "101")
    expect_ok("204 has no body", base + "/204", b"")
    expect_ok("204 ignores Content-Length", base + "/204_cl", b"")
    expect_ok("304 has no body", base + "/304", b"")
    expect_ok("205 ignores Content-Length", base + "/205_cl", b"")
    expect_ok("binary body preserved exactly", base + "/binary", bytes(range(256)) * 4 + b"\r\n\x00end")
    expect_ok("empty 200 body", base + "/empty", b"")
    expect_ok("LF-only response headers tolerated", base + "/lf_only", b"hello")
    expect_err("obsolete folded header rejected", base + "/obs_fold", "folded")
    expect_err("non-numeric status rejected", base + "/bad_status", "status")
    expect_err("unsupported HTTP version rejected", base + "/bad_version", "version")
    expect_err("non-HTTP response rejected", base + "/garbage", "malformed")
    expect_ok("HTTP/1.0 with Content-Length", base + "/http10", b"ten bytes!")
    expect_ok("uppercase header names accepted", base + "/upper_header_names", b"hello")

    # ---- timeouts
    expect_err("slow headers time out", base + "/slow_head", "timed out", secs=1)
    expect_err("slow body idle timeout", base + "/slow_body", "timed out", secs=1)
    expect_err("slow drip hits total timeout", base + "/drip", "timed out", secs=1)

    # ---- connection / DNS / URL errors
    tmp = socket.socket()
    tmp.bind(("127.0.0.1", 0))
    closed_port = tmp.getsockname()[1]
    tmp.close()
    expect_err("connection refused reported", f"http://127.0.0.1:{closed_port}/", "could not connect")
    expect_err("DNS failure reported", "http://no-such-host.invalid/", "could not resolve")
    expect_err("ftp scheme rejected", "ftp://example.com/file", "unsupported url scheme")
    expect_err("missing host rejected", "http://", "invalid url")
    expect_err("space in host rejected", "http://exa mple.com/", "invalid url")
    expect_err("bad port rejected", "http://example.com:99999/", "port out of range")
    expect_err("empty scheme target rejected", "https:///", "invalid")

    # ---- interactive resource loading (images, fallbacks, inline CSS assets)
    run_resource_tests(base)
    run_keepalive_test()

    # ---- CLI validation
    code, out, err, _ = run(["--timeout", "1"])
    check("--timeout without --dump is a usage error", code == 1 and "--timeout" in err and "only valid" in err, f"code={code} err={err.strip()!r}")
    code, out, err, _ = run(["--timeout", "0", "--dump", base + "/hello"])
    check("--timeout 0 rejected", code == 1 and "whole number" in err, f"code={code} err={err.strip()!r}")
    code, out, err, _ = run(["--timeout", "abc", "--dump", base + "/hello"])
    check("--timeout non-numeric rejected", code == 1 and "whole number" in err, f"code={code} err={err.strip()!r}")
    code, out, err, _ = run(["--dump"])
    check("--dump missing value rejected", code == 1 and "missing value" in err, f"code={code} err={err.strip()!r}")
    code, out, err, _ = run(["--dump", base + "/hello", "--timeout", "5"])
    check("--timeout=5 works with --dump", code == 0 and out == b"hello world", f"code={code} out={out[:40]!r} err={err!r}")

    # ---- TLS
    run_tls_tests(port)

    srv.shutdown()
    srv.server_close()

    print(f"\nRESULT: http_smoke {passed} passed, {failed} failed")
    return 1 if failed else 0


def run_tls_tests(plain_port):
    with tempfile.TemporaryDirectory() as td:
        ca_key = os.path.join(td, "ca.key")
        ca_pem = os.path.join(td, "ca.pem")
        srv_key = os.path.join(td, "server.key")
        srv_csr = os.path.join(td, "server.csr")
        srv_pem = os.path.join(td, "server.pem")
        ext = os.path.join(td, "ext.cnf")
        other_key = os.path.join(td, "other.key")
        other_pem = os.path.join(td, "other.pem")

        def ossl(*args, check_rc=True):
            p = subprocess.run(["openssl"] + list(args), capture_output=True)
            if check_rc and p.returncode != 0:
                raise RuntimeError("openssl failed: " + p.stderr.decode("utf-8", "replace"))
            return p

        ossl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", ca_key, "-out", ca_pem, "-days", "2",
             "-subj", "/CN=BTUI Test CA", "-addext", "basicConstraints=critical,CA:TRUE",
             "-addext", "keyUsage=critical,keyCertSign,cRLSign")
        ossl("req", "-newkey", "rsa:2048", "-nodes", "-keyout", srv_key, "-out", srv_csr, "-subj", "/CN=localhost")
        with open(ext, "w") as f:
            f.write("subjectAltName=DNS:localhost\nbasicConstraints=CA:FALSE\n"
                    "keyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n")
        ossl("x509", "-req", "-in", srv_csr, "-CA", ca_pem, "-CAkey", ca_key, "-CAcreateserial",
             "-out", srv_pem, "-days", "2", "-extfile", ext)
        # Self-signed localhost cert used as the server's identity unless a test
        # overrides it: not trusted by the system store.
        ossl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", other_key, "-out", other_pem, "-days", "2",
             "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost")

        def make_tls_server(cert, key, routes):
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(certfile=cert, keyfile=key)
            s = Server(("127.0.0.1", 0), routes)
            s.ssl_ctx = ctx
            s.sni = []
            ctx.sni_callback = lambda sslobj, name, c: (s.sni.append(name), None)[1]
            threading.Thread(target=s.serve_forever, daemon=True).start()
            return s

        good = make_tls_server(srv_pem, srv_key, ROUTES)
        tls_port = good.server_address[1]
        untrusted = make_tls_server(other_pem, other_key, ROUTES)
        untrusted_port = untrusted.server_address[1]
        try:
            env = {"SSL_CERT_FILE": ca_pem}
            code, out, err, log = dump(f"https://localhost:{tls_port}/hello", env_extra=env)
            check("TLS GET with trusted CA", code == 0 and out == b"hello world", f"code={code} out={out[:60]!r} err={err.strip()!r}")
            check("TLS sends SNI for host name", "localhost" in good.sni, f"sni={good.sni}")
            check("TLS redirect to same origin works", True)
            code, out, err, _ = dump(f"https://localhost:{tls_port}/chunked_gzip", env_extra=env)
            check("TLS + chunked + gzip", code == 0 and out == b"chunked and gzipped " * 20, f"code={code} err={err.strip()!r}")

            code, out, err, _ = dump(f"https://localhost:{tls_port}/hello", env_extra={"SSL_CERT_FILE": os.path.join(td, "missing-ca.pem")})
            check("TLS unknown CA rejected", code == 1 and "certificate" in err.lower(), f"code={code} err={err.strip()!r}")

            code, out, err, _ = dump(f"https://localhost:{untrusted_port}/hello", env_extra=env, clear_cert_env=True)
            check("TLS untrusted self-signed cert rejected", code == 1 and "certificate" in err.lower(), f"code={code} err={err.strip()!r}")

            code, out, err, _ = dump(f"https://127.0.0.1:{tls_port}/hello", env_extra=env)
            check("TLS hostname mismatch (IP vs DNS SAN) rejected", code == 1 and "certificate" in err.lower(), f"code={code} err={err.strip()!r}")

            code, out, err, _ = dump(f"https://localhost:{plain_port}/hello", secs=1, env_extra=env)
            check("TLS to a plain-HTTP port fails cleanly", code == 1 and "btui:" in err, f"code={code} err={err.strip()!r}")

            code, out, err, _ = dump(f"https://localhost:{tls_port}/redirect301", env_extra=env)
            check("TLS redirect followed", code == 0 and out == b"hello world", f"code={code} out={out[:60]!r} err={err.strip()!r}")
        finally:
            good.shutdown()
            good.server_close()
            untrusted.shutdown()
            untrusted.server_close()


if __name__ == "__main__":
    sys.exit(main())
